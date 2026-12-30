// Commit: the step that actually changes the project, and the guards around it.
//
// The properties that matter are all negative -- what must NOT happen:
//   * a candidate that was never verified must not be written;
//   * a candidate planned against older bytes must not be written;
//   * a write that does not elaborate back to the same graph must be undone, not left behind.
// Plus the one positive property the whole feature rests on: after the commit, opening the
// project again reports the renamed port, because the source is what the graph is derived from.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "graph_edit/engine.h"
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

fs::path MakeProject(const fs::path& root) {
    const std::string top =
        "module top(input [3:0] a, output [3:0] y);\n"
        "  leaf #(.W(4)) u_leaf (.a(a), .y(y));\n"
        "endmodule\n";
    const std::string leaf =
        "module leaf #(parameter W = 4) (input [W-1:0] a, output [W-1:0] y);\n"
        "  assign y = a;\n"
        "endmodule\n";
    const std::string pad = "module pad(input [7:0] p);\nendmodule\n";
    if (!Write(root / "rtl/top.v", top) || !Write(root / "rtl/leaf.v", leaf) ||
        !Write(root / "rtl/pad.v", pad))
        return {};
    const auto config = root / "project.json";
    const std::string body =
        "{\n"
        "  \"schema\": \"sigflow.sgraph-project/1\",\n"
        "  \"files\": [\"rtl/top.v\", \"rtl/leaf.v\", \"rtl/pad.v\"],\n"
        "  \"top\": \"top\", \"language\": \"verilog-2005\", \"device\": \"generic\",\n"
        "  \"libraries\": [\"builtin:yosys\"], \"primitives\": [\"builtin:generic\"],\n"
        "  \"includes\": [], \"defines\": [], \"params\": {},\n"
        "  \"synth\": {\"id\": \"hier-proc-optclean\"}\n"
        "}\n";
    return Write(config, body) ? config : fs::path{};
}

// The port names a freshly opened session reports for one module.
bool HasPort(GraphEditEngine& engine, const SessionHandle& handle, const std::string& module,
             const std::string& name) {
    const auto state = engine.State(handle, /*include_projection=*/true);
    const auto graph = state.payload.find("graph");
    if (graph == state.payload.end() || !graph->is_object()) return false;
    for (const auto& definition : graph->value("defs", nlohmann::json::array())) {
        if (!definition.is_object()) continue;
        const std::string def_name = definition.value("name", std::string{});
        const bool matches = def_name == module || def_name.find(module) != std::string::npos;
        if (!matches) continue;
        for (const auto& id : definition.value("ports", nlohmann::json::array())) {
            for (const auto& entry : graph->value("ports", nlohmann::json::array())) {
                if (!entry.is_object() || entry.value("id", std::string{}) != id) continue;
                if (entry.value("name", std::string{}) == name) return true;
            }
        }
    }
    return false;
}

// The width the reopened graph reports for one port, or -1.
int PortWidth(GraphEditEngine& engine, const SessionHandle& handle, const std::string& module,
              const std::string& name) {
    const auto state = engine.State(handle, /*include_projection=*/true);
    const auto graph = state.payload.find("graph");
    if (graph == state.payload.end() || !graph->is_object()) return -1;
    for (const auto& definition : graph->value("defs", nlohmann::json::array())) {
        if (!definition.is_object()) continue;
        const std::string def_name = definition.value("name", std::string{});
        if (def_name != module && def_name.find(module) == std::string::npos) continue;
        for (const auto& id : definition.value("ports", nlohmann::json::array())) {
            for (const auto& entry : graph->value("ports", nlohmann::json::array())) {
                if (!entry.is_object() || entry.value("id", std::string{}) != id) continue;
                if (entry.value("name", std::string{}) == name) return entry.value("width", -1);
            }
        }
    }
    return -1;
}

// The direction the graph reports for one port, or an empty string.
std::string DirectionOf(GraphEditEngine& engine, const SessionHandle& handle,
                        const std::string& module, const std::string& name) {
    const auto state = engine.State(handle, /*include_projection=*/true);
    const auto graph = state.payload.find("graph");
    if (graph == state.payload.end() || !graph->is_object()) return {};
    for (const auto& definition : graph->value("defs", nlohmann::json::array())) {
        if (!definition.is_object()) continue;
        const std::string def_name = definition.value("name", std::string{});
        if (def_name != module && def_name.find(module) == std::string::npos) continue;
        for (const auto& id : definition.value("ports", nlohmann::json::array())) {
            for (const auto& entry : graph->value("ports", nlohmann::json::array())) {
                if (!entry.is_object() || entry.value("id", std::string{}) != id) continue;
                if (entry.value("name", std::string{}) == name) return entry.value("direction", "");
            }
        }
    }
    return {};
}

}  // namespace

int main() {
    const fs::path root = u2_test::TempRoot() / "port-commit";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    const fs::path config = MakeProject(root);
    Check(!config.empty(), "u6.5: the project fixture is written");
    if (config.empty()) return u2_test::Summary("port_commit_test");

    GraphEditEngine engine;
    SessionRequest request;
    request.project_config_path = config.string();
    request.work_directory = (root / "work").string();
    const auto created = engine.CreateSession(request);
    Check(created.ok, "u6.5: the session is created, " + created.error.message);
    if (!created.ok) return u2_test::Summary("port_commit_test");
    const SessionHandle handle = created.payload.get<SessionHandle>();
    const auto opened = engine.Open(handle);
    Check(opened.ok, "u6.5: open succeeds, " + opened.error.message);
    if (!opened.ok) return u2_test::Summary("port_commit_test");

    const std::string leaf_before = Read(root / "rtl/leaf.v");
    const nlohmann::json rename = {{"kind", "port_rename"},
                                   {"module", "leaf"},
                                   {"port", "a"},
                                   {"new_name", "din"}};

    // ---- a commit without verification is refused -----------------------------
    {
        const auto state = engine.State(handle);
        const auto candidate = engine.BuildCandidate(handle, rename, state.revision);
        Check(candidate.ok, "u6.5: the candidate is built, " + candidate.error.message);
        if (candidate.ok) {
            const auto committed = engine.Commit(handle, nlohmann::json::object(), candidate.revision);
            Check(!committed.ok, "u6.5: committing an unverified candidate is refused");
            Check(committed.error.message.find("verify") != std::string::npos,
                  "u6.5: the refusal says to verify first, got '" + committed.error.message + "'");
            Check(Read(root / "rtl/leaf.v") == leaf_before,
                  "u6.5: the refused commit left the source untouched");
        }
    }

    // ---- a candidate whose inputs moved is refused at commit ------------------
    {
        const auto state = engine.State(handle);
        const auto candidate = engine.BuildCandidate(handle, rename, state.revision);
        Check(candidate.ok, "u6.5: a candidate is built for the staleness case, " + candidate.error.message);
        if (candidate.ok) {
            const auto verified = engine.Verify(handle, candidate.revision);
            Check(verified.ok && verified.payload.at("verification").value("structural_match", false),
                  "u6.5: it verifies before the file moves");
            // Edit the source behind the session's back.
            Write(root / "rtl/leaf.v", leaf_before + "// a later edit\n");
            const auto committed = engine.Commit(handle, nlohmann::json::object(), candidate.revision);
            Check(!committed.ok, "u6.5: committing against changed sources is refused");
            Check(committed.error.message.find("expired") != std::string::npos &&
                      committed.error.message.find("rtl/leaf.v") != std::string::npos,
                  "u6.5: the refusal says the candidate expired and names the file, got '" +
                      committed.error.message + "'");
            Write(root / "rtl/leaf.v", leaf_before);
        }
    }

    // ---- a verified commit lands, backs up, and the graph follows the source --
    {
        const auto state = engine.State(handle);
        const auto candidate = engine.BuildCandidate(handle, rename, state.revision);
        Check(candidate.ok, "u6.5: a fresh candidate is built, " + candidate.error.message);
        if (candidate.ok) {
            const auto verified = engine.Verify(handle, candidate.revision);
            Check(verified.ok, "u6.5: it verifies, " + verified.error.message);
            Check(verified.payload.at("verification").value("structural_match", false),
                  "u6.5: the verification reports a structural match");
            Check(!verified.payload.at("verification").value("equivalent", true),
                  "structural verification must not claim behavioral equivalence");
            const auto committed = engine.Commit(handle, nlohmann::json::object(), verified.revision);
            Check(committed.ok, "u6.5: the commit lands, " + committed.error.message);
            if (committed.ok) {
                Check(committed.payload.value("verified_after_write", false),
                      "u6.5: the commit verified the project after writing");
                const std::string leaf_after = Read(root / "rtl/leaf.v");
                Check(leaf_after.find("din") != std::string::npos,
                      "u6.5: the declaration now says din");
                Check(leaf_after.find("assign y = din") != std::string::npos,
                      "u6.5: the body use was renamed too");
                const std::string top_after = Read(root / "rtl/top.v");
                Check(top_after.find(".din(a)") != std::string::npos,
                      "u6.5: the binding in top.v says din");
                const fs::path backup = fs::path(committed.payload.value("backup_directory", std::string{})) / "rtl/leaf.v";
                Check(fs::exists(backup) && Read(backup) == leaf_before,
                      "u6.5: the original file was backed up byte for byte");
            }
        }
    }

    // ---- a width edit goes the same way, and the reopen shows the new width ---
    {
        // The rename commit above made the session's graph stale. A plan computed now would
        // compare the new sources with the old design, so it must be refused -- and the refusal
        // must say what to do about it.
        {
            const auto stale_state = engine.State(handle);
            nlohmann::json stale_options = {{"kind", "port_width"},
                                            {"module", "pad"}, {"port", "p"}, {"width", 8}};
            const auto refused = engine.BuildCandidate(handle, stale_options, stale_state.revision);
            Check(!refused.ok, "u6.5: planning while the session is stale is refused");
            Check(refused.error.message.find("reopen") != std::string::npos,
                  "u6.5: the refusal says to reopen, got '" + refused.error.message + "'");
        }
        // A reopen is what brings the session back in step with the sources.
        const auto refreshed = engine.Open(handle);
        Check(refreshed.ok, "u6.5: the session reopens before the width edit, " + refreshed.error.message);
        const auto state = engine.State(handle);
        nlohmann::json options = {{"kind", "port_width"},
                                  {"module", "pad"},
                                  {"port", "p"},
                                  {"width", 16}};
        const auto candidate = engine.BuildCandidate(handle, options, state.revision);
        Check(candidate.ok, "u6.5: a width candidate is built, " + candidate.error.message);
        if (candidate.ok) {
            const auto verified = engine.VerifyWriteback(handle, candidate.revision);
            Check(verified.ok, "u6.5: the width verifies, " + verified.error.message);
            if (verified.ok) {
                if (!verified.payload.at("verification").value("structural_match", false)) {
                    const auto outcome = verified.payload.at("verification");
                    std::printf("     width diff: %s\n",
                                outcome.at("semantic_differences").dump().substr(0, 200).c_str());
                    for (const auto& part : {"expected_semantic", "actual_semantic"}) {
                        for (const auto& module : outcome.at(part).at("modules"))
                            std::printf("     %s %s\n", part, module.dump().substr(0, 220).c_str());
                    }
                }
                Check(verified.payload.at("verification").value("structural_match", false),
                      "u6.5: the re-elaborated graph matches the predicted width");
                Check(!verified.payload.at("verification").value("equivalent", true),
                  "structural verification must not claim behavioral equivalence");
            const auto committed = engine.Commit(handle, nlohmann::json::object(), verified.revision);
                Check(committed.ok, "u6.5: the width commit lands, " + committed.error.message);
                if (committed.ok) {
                    Check(Read(root / "rtl/pad.v") == "module pad(input [15:0] p);\nendmodule\n",
                          "u6.5: pad.v declares a 16 bit port");
                    const auto reopened = engine.Open(handle);
                    Check(reopened.ok, "u6.5: the session reopens after the width change");
                    if (reopened.ok)
                        Check(PortWidth(engine, handle, "pad", "p") == 16,
                              "u6.5: the reopened graph reports pad.p as 16 bits");
                }
            }
        }
    }

    // ---- a direction edit, and Reload instead of a close/open -----------------
    {
        const auto state = engine.State(handle);
        nlohmann::json options = {{"kind", "port_direction"},
                                  {"module", "pad"}, {"port", "p"}, {"direction", "output"}};
        const auto candidate = engine.BuildCandidate(handle, options, state.revision);
        Check(candidate.ok, "u6.5: a direction candidate is built, " + candidate.error.message);
        if (candidate.ok) {
            const auto verified = engine.VerifyWriteback(handle, candidate.revision);
            Check(verified.ok && verified.payload.at("verification").value("structural_match", false),
                  "u6.5: the direction passes the structural comparison");
            if (verified.ok) {
                Check(!verified.payload.at("verification").value("equivalent", true),
                  "structural verification must not claim behavioral equivalence");
            const auto committed = engine.Commit(handle, nlohmann::json::object(), verified.revision);
                Check(committed.ok, "u6.5: the direction commit lands, " + committed.error.message);
                if (committed.ok) {
                    // The width block above already widened this port to 16 bits, so the file
                    // must now carry both edits.
                    Check(Read(root / "rtl/pad.v") == "module pad(output [15:0] p);\nendmodule\n",
                          "u6.5: pad.v carries the flipped direction and the widened range, got '" +
                              Read(root / "rtl/pad.v") + "'");
                    // Reload is the panel's refresh: it must bring the graph in step without a
                    // close/open, and clear the stale flag.
                    const auto reloaded = engine.Reload(handle);
                    Check(reloaded.ok, "u6.5: reload succeeds, " + reloaded.error.message);
                    const auto after = engine.State(handle, /*include_projection=*/true);
                    Check(!after.payload.value("graph_stale", true),
                          "u6.5: reload clears the stale flag");
                    Check(DirectionOf(engine, handle, "pad", "p") == "output",
                          "u6.5: the reloaded graph reports pad.p as an output");
                }
            }
        }
    }

    // ---- a committed edit can be taken back through its backups --------------
    // A port edit is a write to the sources, so draft-level undo does not cover it. The way back is
    // the backup the commit took, and it must refuse when the file has been edited since -- the
    // whole point is to never discard someone else's work silently.
    {
        // A reload first: the direction commit above left the session stale, and a stale session
        // refuses to plan (by design). Asserting the reload keeps this block from being skipped
        // silently -- which is exactly what happened the first time I wrote it.
        const auto refreshed_before = engine.Reload(handle);
        Check(refreshed_before.ok, "u6.5: the session reloads before the revert case, " +
                                       refreshed_before.error.message);
        const std::string before = Read(root / "rtl/leaf.v");
        const auto state = engine.State(handle);
        nlohmann::json options = {{"kind", "port_rename"},
                                  {"module", "leaf"}, {"port", "din"}, {"new_name", "din2"}};
        const auto candidate = engine.BuildCandidate(handle, options, state.revision);
        Check(candidate.ok, "u6.5: the candidate before a revert is built, " + candidate.error.message);
        if (candidate.ok) {
            const auto verified = engine.VerifyWriteback(handle, candidate.revision);
            Check(verified.ok, "u6.5: the candidate before a revert verifies, " + verified.error.message);
            if (verified.ok) {
                Check(!verified.payload.at("verification").value("equivalent", true),
                  "structural verification must not claim behavioral equivalence");
            const auto committed = engine.Commit(handle, nlohmann::json::object(), verified.revision);
                Check(committed.ok, "u6.5: the commit before a revert lands, " + committed.error.message);
                if (committed.ok) {
                    Check(Read(root / "rtl/leaf.v") != before, "u6.5: the file really changed");
                    const auto reverted = engine.RevertLastCommit(handle);
                    Check(reverted.ok, "u6.5: the commit is reverted, " + reverted.error.message);
                    Check(Read(root / "rtl/leaf.v") == before,
                          "u6.5: the file is byte for byte what it was before the commit");
                    const auto again = engine.RevertLastCommit(handle);
                    Check(!again.ok, "u6.5: a second revert finds nothing to take back");
                }
            }
        }
        // and the guard: an edit made after the commit must stop the revert
        const auto refreshed = engine.Reload(handle);
        Check(refreshed.ok, "u6.5: the session reloads after the revert, " + refreshed.error.message);
        const auto state3 = engine.State(handle);
        const auto candidate2 = engine.BuildCandidate(handle, options, state3.revision);
        Check(candidate2.ok, "u6.5: a candidate after the revert is built, " + candidate2.error.message);
        if (candidate2.ok) {
            const auto verified2 = engine.VerifyWriteback(handle, candidate2.revision);
            Check(verified2.ok, "u6.5: the second candidate verifies, " + verified2.error.message);
            if (verified2.ok) {
                const auto committed2 = engine.Commit(handle, nlohmann::json::object(), verified2.revision);
                Check(committed2.ok, "u6.5: the second commit lands, " + committed2.error.message);
                if (committed2.ok) {
                    Write(root / "rtl/leaf.v", Read(root / "rtl/leaf.v") + "// touched by hand\n");
                    const auto blocked = engine.RevertLastCommit(handle);
                    Check(!blocked.ok, "u6.5: revising after the commit blocks the revert");
                    Check(blocked.error.message.find("changed after the commit") != std::string::npos,
                          "u6.5: the refusal says why, got '" + blocked.error.message + "'");
                    // Undo the hand edit, then the revert is allowed again ? and it must be,
                    // because the file is now exactly what the commit wrote.
                    std::string with_comment = Read(root / "rtl/leaf.v");
                    const std::string marker = "// touched by hand\n";
                    if (with_comment.size() > marker.size())
                        with_comment.erase(with_comment.size() - marker.size());
                    Write(root / "rtl/leaf.v", with_comment);
                    const auto allowed = engine.RevertLastCommit(handle);
                    Check(allowed.ok, "u6.5: with the hand edit undone the revert succeeds, " +
                                          allowed.error.message);
                    Check(Read(root / "rtl/leaf.v").find("din2") == std::string::npos,
                          "u6.5: the second commit was taken back too");
                }
            }
        }
    }

    // ---- the panel's own apply path, as one call ---------------------------
    // `ApplyPortIntent` is what the dialog runs when someone presses Apply. Testing it here means
    // the clicked path is covered by the same suite as everything else, instead of living only in
    // a wx callback nobody could reach.
    {
        const auto reloaded = engine.Reload(handle);
        Check(reloaded.ok, "u6.5: the session reloads before the apply case, " + reloaded.error.message);
        const std::string before = Read(root / "rtl/leaf.v");
        nlohmann::json steps;
        // a good intent: plan, verify, commit, reload, all four recorded
        nlohmann::json options = {{"kind", "port_rename"},
                                  {"module", "leaf"}, {"port", "din"}, {"new_name", "data_bus"}};
        const auto applied = engine.ApplyPortIntent(handle, options, &steps);
        Check(applied.ok, "u6.5: the panel's apply intent lands, " + applied.error.message);
        Check(steps.is_array() && steps.size() == 5,
              "u6.5: the apply ran exactly its five steps, got " +
                  std::to_string(steps.is_array() ? steps.size() : 0));
        if (steps.is_array() && steps.size() == 5) {
            Check(steps[0].value("step", std::string{}) == "state" &&
                      steps[1].value("step", std::string{}) == "candidate" &&
                      steps[2].value("step", std::string{}) == "verify" &&
                      steps[3].value("step", std::string{}) == "commit" &&
                      steps[4].value("step", std::string{}) == "reload",
                  "u6.5: the steps run in the documented order");
            bool all_ok = true;
            for (const auto& step : steps) all_ok = all_ok && step.value("ok", false);
            Check(all_ok, "u6.5: every step of a good intent succeeded");
        }
        Check(Read(root / "rtl/leaf.v").find("data_bus") != std::string::npos,
              "u6.5: the apply wrote the source");
        // a bad intent: refused at the planning step, nothing written
        const std::string after_good = Read(root / "rtl/leaf.v");
        nlohmann::json bad_steps;
        const auto refused = engine.ApplyPortIntent(
            handle, {{"kind", "port_width"}, {"module", "leaf"}, {"port", "data_bus"}, {"width", 3}},
            &bad_steps);
        Check(!refused.ok, "u6.5: a bad intent is refused");
        Check(Read(root / "rtl/leaf.v") == after_good, "u6.5: a refused intent writes nothing");
        Check(bad_steps.is_array() && !bad_steps.empty() &&
                  !bad_steps[bad_steps.size() - 1].value("ok", true),
              "u6.5: the refused step is recorded as a failure");
        // put the name back through the same call, both so the later assertions see the original
        // design and so the apply path is exercised a second time (this time undoing itself)
        const auto restored = engine.ApplyPortIntent(
            handle, {{"kind", "port_rename"},
                     {"module", "leaf"}, {"port", "data_bus"}, {"new_name", "din"}},
            nullptr);
        Check(restored.ok, "u6.5: the apply path can put the name back, " + restored.error.message);
        Check(Read(root / "rtl/leaf.v") == before,
              "u6.5: two applies left the file byte for byte as it started");
    }

    // ---- reopening the SAME session reports the renamed port -----------------
    // This is the property the panel depends on: after a commit, the session must be able to
    // re-elaborate from the sources it just wrote. It failed before because the stored draft was
    // replayed against a different graph version; the draft is now dropped when the version
    // moves, and this assertion is what holds that.
    {
        const auto reopened = engine.Open(handle);
        Check(reopened.ok, "u6.5: the session reopens after the commit, " + reopened.error.message);
        if (reopened.ok) {
            Check(HasPort(engine, handle, "leaf", "din"),
                  "u6.5: the reopened session declares din");
            Check(!HasPort(engine, handle, "leaf", "a"),
                  "u6.5: the reopened session no longer declares a");
        }
    }

    // Signed arithmetic can change values even when module connectivity is unchanged.
    // For a=4'b1000, unsigned >>> 1 gives 0100; signed >>> 1 gives 1100.
    {
        const auto signed_root = root / "signed-case";
        const auto signed_config = MakeProject(signed_root);
        Write(signed_root / "rtl/leaf.v",
              "module leaf #(parameter W = 4) (input [W-1:0] a, output [W-1:0] y);\n"
              "  assign y = a >>> 1;\nendmodule\n");
        GraphEditEngine signed_engine;
        SessionRequest signed_request;
        signed_request.project_config_path = signed_config.string();
        signed_request.work_directory = (signed_root / "work").string();
        const auto made = signed_engine.CreateSession(signed_request);
        Check(made.ok, "signed arithmetic: session created");
        if (made.ok) {
            const auto signed_handle = made.payload.get<SessionHandle>();
            const auto opened_signed = signed_engine.Open(signed_handle);
            Check(opened_signed.ok, "signed arithmetic: project opened");
            if (opened_signed.ok) {
                const auto candidate = signed_engine.BuildCandidate(signed_handle,
                    {{"kind", "port_signed"}, {"module", "leaf"}, {"port", "a"}, {"signed", true}},
                    opened_signed.revision);
                Check(candidate.ok, "signed arithmetic: candidate built");
                if (candidate.ok) {
                    const auto checked = signed_engine.VerifyWriteback(signed_handle, candidate.revision);
                    Check(checked.ok, "signed arithmetic: structural check executed");
                    if (checked.ok) {
                        const auto& v = checked.payload.at("verification");
                        Check(!v.value("equivalent", true) &&
                                  v.value("behavioral_assurance", "") == "unverified",
                              "signed arithmetic: structural result cannot prove equivalent behavior");
                    }
                }
            }
            signed_engine.CloseSession(signed_handle);
        }
    }

    engine.CloseSession(handle);
    return u2_test::Summary("port_commit_test");
}
