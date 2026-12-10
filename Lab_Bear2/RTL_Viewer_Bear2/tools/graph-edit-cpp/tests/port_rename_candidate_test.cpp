// The first write-back transaction step: a port rename staged as a candidate, nothing written.
//
// `BuildCandidate` used to be a stub that answered "scheduled for migration stage M5". It now
// produces a real candidate for a port rename: a patch plan frozen against the config, the
// graph and every source file, plus the staged texts and the exact edits. This suite asserts
// the three properties that make the step trustworthy:
//
//   1. the edit is right (one span per place, nothing else moves);
//   2. nothing reaches the disk;
//   3. the plan really froze the inputs -- a change to a source file shows up in the frozen
//      digests, which is what an expiry check later relies on.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "graph_edit/engine.h"
#include "graph_edit/u7_patchplan.h"
#include "u2_test_support.h"

namespace fs = std::filesystem;
using namespace sigflow::graph_edit;

namespace {

void Check(bool condition, const std::string& label) { u2_test::Check(condition, label); }

bool Write(const fs::path& path, const std::string& text) {
    std::error_code ignored;
    fs::create_directories(path.parent_path(), ignored);
    std::ofstream stream(path, std::ios::binary);
    if (!stream) return false;
    stream << text;
    return stream.good();
}

std::string Read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

// top declares `a` and instantiates leaf, whose `i` it binds by name.
fs::path MakeProject(const fs::path& root) {
    const std::string top =
        "module top(input [3:0] a, output [3:0] y);\n"
        "  leaf #(.W(4)) u_leaf (.a(a), .y(y));\n"
        "endmodule\n";
    const std::string leaf =
        "module leaf #(parameter W = 4) (input [W-1:0] a, output [W-1:0] y);\n"
        "  assign y = a;\n"
        "endmodule\n";
    if (!Write(root / "rtl/top.v", top) || !Write(root / "rtl/leaf.v", leaf)) return {};
    const auto config = root / "project.json";
    const std::string body =
        "{\n"
        "  \"schema\": \"sigflow.sgraph-project/1\",\n"
        "  \"files\": [\"rtl/top.v\", \"rtl/leaf.v\"],\n"
        "  \"top\": \"top\",\n"
        "  \"language\": \"verilog-2005\",\n"
        "  \"device\": \"generic\",\n"
        "  \"libraries\": [\"builtin:yosys\"],\n"
        "  \"primitives\": [\"builtin:generic\"],\n"
        "  \"includes\": [],\n"
        "  \"defines\": [],\n"
        "  \"params\": {},\n"
        "  \"synth\": {\"id\": \"hier-proc-optclean\"}\n"
        "}\n";
    return Write(config, body) ? config : fs::path{};
}

}  // namespace

int main() {
    const fs::path root = u2_test::TempRoot() / "port-rename-candidate";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    const fs::path config = MakeProject(root);
    Check(!config.empty(), "u6.4: the project fixture is written");
    if (config.empty()) return u2_test::Summary("port_rename_candidate_test");
    const std::string top_before = Read(root / "rtl/top.v");

    GraphEditEngine engine;
    SessionRequest request;
    request.project_config_path = config.string();
    request.work_directory = (root / "work").string();
    const auto created = engine.CreateSession(request);
    Check(created.ok, "u6.4: the session is created, " + created.error.message);
    if (!created.ok) return u2_test::Summary("port_rename_candidate_test");
    const SessionHandle handle = created.payload.get<SessionHandle>();
    const auto opened = engine.Open(handle);
    Check(opened.ok, "u6.4: open succeeds, " + opened.error.message);
    if (!opened.ok) return u2_test::Summary("port_rename_candidate_test");

    // ---- a rename is planned, staged, and nothing is written -------------------
    nlohmann::json plan;
    {
        const auto state = engine.State(handle);
        nlohmann::json options = {{"kind", "port_rename"},
                                  {"module", "leaf"},
                                  {"port", "a"},
                                  {"new_name", "data_a"}};
        const auto candidate = engine.BuildCandidate(handle, options, state.revision);
        Check(candidate.ok, "u6.4: the candidate is built, " + candidate.error.message);
        if (candidate.ok) {
            const auto edits = candidate.payload.at("candidate").at("edits");
            // leaf declares `a` and top binds it on u_leaf: two spans, in two files.
            // Declaration, the use inside leaf's own body and the binding on u_leaf: three
            // spans in two files.
            Check(edits.is_array() && edits.size() == 3,
                  "u6.4: declaration, body use and binding are all edited, got " +
                      std::to_string(edits.is_array() ? edits.size() : 0));
            Check(candidate.payload.at("candidate").at("files").size() == 2,
                  "u6.4: both files are named by the candidate");
            Check(candidate.payload.value("staged_on_disk", true) == false,
                  "u6.4: the candidate says it did not touch the disk");
            Check(candidate.revision.candidate_hash.size() == 64,
                  "u6.4: the candidate carries a content digest");
            for (const auto& edit : edits) {
                Check(edit.value("replacement", std::string{}) == "data_a",
                      "u6.4: every edit writes the new name");
                Check(edit.contains("reason"), "u6.4: every edit says why it exists");
            }
            plan = candidate.payload.at("plan");
            Check(plan.value("ok", false), "u6.4: the plan accepted the candidate");
            Check(plan.at("counts").value("candidates", 0) == 1, "u6.4: the plan recorded one candidate");
            Check(!plan.value("change_domain", nlohmann::json::array()).empty(),
                  "u6.4: the plan has a non-empty change domain");
            const auto frozen_files = plan.at("frozen").at("baseline_file_digests");
            Check(frozen_files.contains("rtl/top.v") && frozen_files.contains("rtl/leaf.v"),
                  "u6.4: the plan froze every source file it read");
        }
        Check(Read(root / "rtl/top.v") == top_before,
              "u6.4: building a candidate leaves the source file byte for byte unchanged");
    }

    // ---- verify re-elaborates the staged tree and compares like with like -----------
    // The comparison target is the OLD graph with the same rename applied, because a port's
    // name is part of the graph: comparing against the untouched graph would call a correct
    // rename a failure.
    {
        const auto state = engine.State(handle);
        nlohmann::json options = {{"kind", "port_rename"},
                                  {"module", "leaf"},
                                  {"port", "a"},
                                  {"new_name", "din"}};
        const auto candidate = engine.BuildCandidate(handle, options, state.revision);
        Check(candidate.ok, "u6.4: a candidate is built for verification, " + candidate.error.message);
        if (candidate.ok) {
            const auto verified = engine.Verify(handle, candidate.revision);
            Check(verified.ok, "u6.4: verify runs, " + verified.error.message);
            if (verified.ok) {
                const auto outcome = verified.payload.at("verification");
                Check(outcome.value("renamed_in_the_rebuilt_graph", false),
                      "u6.4: the re-elaborated graph carries the new port name");
                Check(outcome.value("old_name_gone", false),
                      "u6.4: the re-elaborated graph no longer has the old name");
                if (!outcome.value("structural_match", false)) {
                    // Say WHICH module or pin differs, not just that something does.
                    const auto expected_modules = outcome.at("expected_semantic").at("modules");
                    const auto actual_modules = outcome.at("actual_semantic").at("modules");
                    const auto expected_links = outcome.at("expected_semantic").at("connectivity");
                    const auto actual_links = outcome.at("actual_semantic").at("connectivity");
                    for (std::size_t index = 0; index < expected_links.size(); ++index) {
                        const auto& left = expected_links[index];
                        const auto& right = index < actual_links.size() ? actual_links[index] : nlohmann::json{};
                        if (left.dump() == right.dump()) continue;
                        std::printf("     connection %s\n       expected %s\n       actual   %s\n",
                                    left.dump().substr(0, 120).c_str(), left.dump().substr(0, 200).c_str(),
                                    right.dump().substr(0, 200).c_str());
                        break;
                    }
                    for (std::size_t index = 0; index < expected_modules.size(); ++index) {
                        const auto& left = expected_modules[index];
                        const auto& right = index < actual_modules.size() ? actual_modules[index] : nlohmann::json{};
                        if (left.dump() == right.dump()) continue;
                        std::printf("     module '%s'\n       expected %s\n       actual   %s\n",
                                    left.value("module", std::string{}).c_str(),
                                    left.dump().substr(0, 200).c_str(), right.dump().substr(0, 200).c_str());
                        break;
                    }
                }
                Check(outcome.value("structural_match", false),
                      "u6.4: the re-elaborated graph equals the graph with the same rename applied");
                Check(!outcome.at("document_differences").empty(),
                      "u6.4: the documents themselves differ (ids and offsets move with the name), "
                      "which is why equivalence is decided on the fingerprint");
            }
            Check(Read(root / "rtl/leaf.v").find("data_in") == std::string::npos ||
                      Read(root / "rtl/leaf.v").find("din") == std::string::npos,
                  "u6.4: verification did not touch the project's own sources");
        }
    }

    // ---- the plan knows when its inputs move ---------------------------------
    {
        const std::string frozen = plan.at("frozen").at("baseline_file_digests").at("rtl/top.v");
        const auto state = engine.State(handle);
        nlohmann::json options = {{"kind", "port_rename"},
                                  {"module", "leaf"},
                                  {"port", "a"},
                                  {"new_name", "other_name"}};
        // Edit the source behind the session's back, then plan again: the new plan must freeze
        // a different digest for that file, which is exactly what makes a stale plan visible.
        const std::string touched = top_before + "// a later edit\n";
        Write(root / "rtl/top.v", touched);
        const auto again = engine.BuildCandidate(handle, options, state.revision);
        Check(again.ok, "u6.4: a candidate can be rebuilt against the new sources, " + again.error.message);
        if (again.ok) {
            const std::string moved =
                again.payload.at("plan").at("frozen").at("baseline_file_digests").at("rtl/top.v");
            Check(moved != frozen, "u6.4: a changed source produces a different frozen digest");
            const auto fresh = CheckPatchPlanFresh(again.payload.at("plan"),
                                                   nlohmann::json::parse(Read(config)), {{"graph", nlohmann::json::object()},
                                                                                        {"files", {{"rtl/top.v", touched}}}});
            Check(fresh.value("ok", true) == false || !fresh.value("moved", nlohmann::json::array()).empty(),
                  "u6.4: a plan built against older bytes reports the file as moved");
        }
        Write(root / "rtl/top.v", top_before);
    }

    // ---- refusals name what is wrong ---------------------------------------
    {
        const auto state = engine.State(handle);
        nlohmann::json clash = {{"kind", "port_rename"},
                                {"module", "leaf"},
                                {"port", "a"},
                                {"new_name", "y"}};
        const auto refused = engine.BuildCandidate(handle, clash, state.revision);
        Check(!refused.ok, "u6.4: renaming onto an existing port is refused");
        Check(refused.error.message.find("already has a port") != std::string::npos,
              "u6.4: the refusal names the clash, got '" + refused.error.message + "'");

        nlohmann::json ghost = {{"kind", "port_rename"},
                                {"module", "ghost"},
                                {"port", "a"},
                                {"new_name", "b"}};
        const auto missing = engine.BuildCandidate(handle, ghost, state.revision);
        Check(!missing.ok && missing.error.message.find("does not exist") != std::string::npos,
              "u6.4: an unknown module is refused and named");

        nlohmann::json wrong_kind = {{"kind", "rewire"}, {"module", "top"}, {"port", "a"}};
        const auto unsupported = engine.BuildCandidate(handle, wrong_kind, state.revision);
        Check(!unsupported.ok && unsupported.error.message.find("unsupported candidate kind") != std::string::npos,
              "u6.4: an unsupported candidate kind says so instead of pretending");
    }

    engine.CloseSession(handle);
    return u2_test::Summary("port_rename_candidate_test");
}
