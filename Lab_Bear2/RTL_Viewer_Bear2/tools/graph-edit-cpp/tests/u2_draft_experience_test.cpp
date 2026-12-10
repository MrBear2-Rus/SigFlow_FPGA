// U5.7: the draft experience.  Continuous editing, atomic undo/redo of a composite,
// unresolved diagnostics kept visible, a save-page selection that commits a subset, a
// layout that moves on its own, and re-synthesis that keeps positions by identity.
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "graph_edit/engine.h"
#include "graph_edit/project.h"
#include "graph_edit/u2_incremental.h"
#include "graph_edit/u2_session.h"
#include "u2_test_support.h"

namespace fs = std::filesystem;
using sigflow::graph_edit::GraphEditEngine;
using sigflow::graph_edit::Json;
using sigflow::graph_edit::SessionHandle;
using sigflow::graph_edit::SessionRequest;
using u2_test::Check;

namespace {

bool Write(const fs::path& path, const std::string& text) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output << text;
    return static_cast<bool>(output);
}

const char* kDesign = R"verilog(module leaf(input a, input b, output y);
  assign y = a & b;
endmodule

module top(input a, input b, output y0, output y1);
  leaf u0 (.a(a), .b(b), .y(y0));
  leaf u1 (.a(a), .b(b), .y(y1));
endmodule
)verilog";

const char* kConfig = R"json({
  "schema": "sigflow.sgraph-project/1",
  "files": ["rtl/design.v"],
  "top": "top",
  "language": "verilog-2005",
  "device": "generic",
  "libraries": ["builtin:yosys"],
  "primitives": ["builtin:generic"],
  "includes": [],
  "defines": [],
  "params": {},
  "synth": {"id": "hier-proc-optclean"}
})json";

std::string Field(const sigflow::graph_edit::OperationResult& result,
                  const char* key) {
    const Json ir = result.payload.value("ir", Json::object());
    return ir.value(key, std::string{});
}

int Sequence(const sigflow::graph_edit::OperationResult& result) {
    const Json ir = result.payload.value("ir", Json::object());
    return ir.value("sequence", -1);
}

// A layout node of the first definition that has one.
bool FirstLayoutNode(const Json& state, std::string* definition, std::string* node) {
    // The stored shape is `layout.defs[<definition id>].nodes{<node id>: {...}}`.
    const Json layout = state.value("layout", Json::object());
    const Json defs = layout.value("defs", Json::object());
    for (const auto& item : defs.items()) {
        if (!item.value().is_object()) continue;
        const Json nodes = item.value().value("nodes", Json::object());
        if (nodes.empty()) continue;
        *definition = item.key();
        *node = nodes.begin().key();
        return true;
    }
    return false;
}

}  // namespace

int main() {
    std::cout.setf(std::ios::unitbuf);
    const fs::path root = fs::temp_directory_path() / "sigflow-u2-draft-experience";
    std::error_code ec;
    fs::remove_all(root, ec);
    Check(Write(root / "rtl/design.v", kDesign) && Write(root / "design.json", kConfig),
          "u5.7/draft: the project is written");

    GraphEditEngine engine;
    SessionRequest request;
    request.project_config_path = (root / "design.json").string();
    request.work_directory = (root / "session").string();
    const auto created = engine.CreateSession(request);
    Check(created.ok, "u5.7/draft: the session is created");
    if (!created.ok) return u2_test::Summary("u2_draft_experience_test");
    const auto handle = created.payload.get<SessionHandle>();
    const auto opened = engine.Open(handle);
    Check(opened.ok, "u5.7/draft: the session opens, " + opened.error.message);
    if (!opened.ok) return u2_test::Summary("u2_draft_experience_test");

    auto state = engine.State(handle);
    const std::string semantic0 = Field(state, "semantic_digest");
    const std::string layout0 = Field(state, "layout_digest");
    const int sequence0 = Sequence(state);
    std::string definition;
    std::string node;
    Check(FirstLayoutNode(state.payload, &definition, &node),
          "u5.7/draft: the layout has a node to move");

    // ---- 1. continuous editing: three edits in a row, each on the current token ----
    std::string semantic_after_edits;
    {
        auto move1 = engine.MoveNode(handle, definition, node, 10.0, 10.0, state.revision);
        Check(move1.ok, "u5.7/draft: edit 1 (layout) succeeds, " + move1.error.message);
        auto after1 = engine.State(handle);
        auto move2 = engine.MoveNode(handle, definition, node, 20.0, 20.0,
                                     after1.revision);
        Check(move2.ok, "u5.7/draft: edit 2 (layout) succeeds on the new revision, " +
                            move2.error.message);
        auto after2 = engine.State(handle);
        // A semantic edit on top of two layout edits: the reference is re-issued against
        // the current revision, which is what "continuous editing" means here.
        // The instance ids live in the graph document, not at the top of the state.
        std::string instance_id;
        const Json graph = after2.payload.value("graph", Json::object());
        for (const auto& instance : graph.value("instances", Json::array())) {
            if (!instance.is_object()) continue;
            const std::string id = instance.value("id", "");
            if (!id.empty()) {
                instance_id = id;
                break;
            }
        }
        const auto reference =
            engine.ReferenceInstance(handle, instance_id, after2.revision);
        Check(reference.ok, "u5.7/draft: the object can be referenced after two edits");
        if (reference.ok) {
            Json edit = {{"kind", "delete_instance"},
                         {"args", {{"instance", instance_id}}},
                         {"object_ref",
                          reference.payload.at("object_ref")}};
            const auto deleted = engine.Apply(handle, edit, after2.revision);
            Check(deleted.ok, "u5.7/draft: edit 3 (semantic) succeeds, " +
                                  deleted.error.message);
            if (deleted.ok) {
                const auto after3 = engine.State(handle);
                semantic_after_edits = Field(after3, "semantic_digest");
                Check(semantic_after_edits != semantic0,
                      "u5.7/draft: the semantic digest moved after the semantic edit");
                Check(Sequence(after3) == sequence0 + 3,
                      "u5.7/draft: three edits advanced the sequence by three (" +
                          std::to_string(Sequence(after3) - sequence0) + ")");
                // The layout digest also moved: the edits are recorded separately.
                Check(Field(after3, "layout_digest") != layout0,
                      "u5.7/draft: the layout digest moved with the layout edits");
            }
        }
    }

    // ---- 2. undo/redo step back and forward one operation at a time --------------
    {
        auto current = engine.State(handle);
        const int before_undo = Sequence(current);
        const auto undone = engine.Undo(handle, current.revision);
        Check(undone.ok, "u5.7/draft: undo succeeds, " + undone.error.message);
        if (undone.ok) {
            const auto after = engine.State(handle);
            Check(Sequence(after) == before_undo + 1,
                  "u5.7/draft: undo publishes a new revision rather than rewinding the "
                  "sequence");
            Check(Field(after, "semantic_digest") == semantic0,
                  "u5.7/draft: undoing the semantic edit restores the semantic digest");
            const auto redone = engine.Redo(handle, after.revision);
            Check(redone.ok, "u5.7/draft: redo succeeds, " + redone.error.message);
            if (redone.ok) {
                const auto again = engine.State(handle);
                Check(Field(again, "semantic_digest") == semantic_after_edits,
                      "u5.7/draft: redo restores the edited semantic digest");
            }
        }
    }

    // Re-elaboration of a modified draft is not a behavioral-equivalence proof.
    {
        const auto current = engine.State(handle);
        const auto candidate = engine.BuildCandidate(handle, {{"kind", "draft_emit"}}, current.revision);
        Check(candidate.ok, "draft verification: candidate built, " + candidate.error.message);
        if (candidate.ok) {
            const auto refused = engine.Commit(handle, Json::object(), candidate.revision);
            Check(!refused.ok, "draft verification: unverified candidate is refused");
            std::ifstream source(root / "rtl/design.v", std::ios::binary);
            const std::string unchanged((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
            Check(unchanged == kDesign, "draft verification: refused commit leaves source unchanged");
            const auto verified = engine.VerifyWriteback(handle, candidate.revision);
            Check(verified.ok, "draft verification: candidate elaborated, " + verified.error.message);
            if (verified.ok) {
                const Json v = verified.payload.value("verification", Json::object());
                Check(v.value("elaboration_ok", false), "draft verification: elaboration reported");
                Check(!v.value("equivalent", true), "draft verification: no equivalence claim");
                Check(v.value("behavioral_assurance", "") == "unverified", "draft verification: assurance unknown");
                Check(v.value("verification_kind", "") == "elaboration_only", "draft verification: scope is explicit");
                const std::string external_edit = std::string(kDesign) + "\n// external edit\n";
                Check(Write(root / "rtl/design.v", external_edit), "draft verification: external edit prepared");
                const auto stale_commit = engine.Commit(handle, Json::object(), verified.revision);
                Check(!stale_commit.ok, "draft verification: changed source is refused");
                std::ifstream changed_source(root / "rtl/design.v", std::ios::binary);
                const std::string retained((std::istreambuf_iterator<char>(changed_source)), std::istreambuf_iterator<char>());
                Check(retained == external_edit, "draft verification: refusal preserves external edit");
                changed_source.close();
                Check(Write(root / "rtl/design.v", kDesign), "draft verification: test fixture restored");
            }
        }
    }

    // ---- 3. diagnostics stay visible, and an unresolved one is reported ----------
    {
        const auto current = engine.State(handle);
        const Json issues = current.payload.value("issues", Json::array());
        Check(issues.is_array(),
              "u5.7/draft: the state carries an issues list of size " +
                  std::to_string(issues.size()));
        int errors = 0;
        for (const auto& issue : issues) {
            if (!issue.is_object()) continue;
            if (issue.value("severity", "") == "error") ++errors;
        }
        Check(errors == 0,
              "u5.7/draft: a clean draft reports no error-severity issue (" +
                  std::to_string(errors) + ")");
    }

    // ---- 4. the save page commits a selection, and a stale token is refused ------
    {
        auto current = engine.State(handle);
        Json selection = {{"mode", "all"}};
        const auto committed = engine.Commit(handle, selection, current.revision);
        Check(committed.ok,
              "u5.7/draft: the verified candidate can be committed, " +
                  committed.error.message);
        if (committed.ok) {
            const Json receipt = engine.State(handle).payload.value("last_commit", Json::object());
            Check(!receipt.value("equivalent", true), "draft receipt: no equivalence claim");
            Check(receipt.value("behavioral_assurance", "") == "unverified",
                  "draft receipt: behavior remains unverified");
            Check(receipt.value("verification_kind", "") == "elaboration_only",
                  "draft receipt: check scope preserved");
            const fs::path stored_path = root / "session/cpp-engine/session.json";
            std::ifstream input(stored_path, std::ios::binary);
            Json stored = Json::parse(input, nullptr, false);
            Check(stored.is_object(), "legacy receipt: stored session is readable");
            if (stored.is_object()) {
                stored["last_commit"].erase("verification_kind");
                stored["last_commit"].erase("behavioral_assurance");
                stored["last_commit"]["equivalent"] = true;
                input.close();
                Check(Write(stored_path, stored.dump(2)), "legacy receipt: fixture written");
                const auto reopened = engine.Open(handle);
                Check(reopened.ok, "legacy receipt: session reopened, " + reopened.error.message);
                if (reopened.ok) {
                    const Json view = engine.State(handle).payload.value("last_commit", Json::object());
                    Check(!view.value("equivalent", true), "legacy receipt: no promoted equivalence");
                    Check(view.value("legacy_equivalent", false), "legacy receipt: original value retained");
                    Check(view.value("behavioral_assurance", "") == "legacy_unverified",
                          "legacy receipt: assurance is unverified");
                    std::ifstream preserved_input(stored_path, std::ios::binary);
                    const Json preserved = Json::parse(preserved_input, nullptr, false);
                    Check(preserved.is_object() && preserved.value("last_commit", Json::object()).value("equivalent", false),
                          "legacy receipt: underlying historical value preserved");
                }
            }
        }
        // A commit with an old token must not apply.
        auto stale = current.revision;
        stale.draft_revision = stale.draft_revision + 50;
        const auto refused = engine.Commit(handle, selection, stale);
        Check(!refused.ok, "u5.7/draft: a commit with a stale token is refused");
    }

    // ---- 5. re-synthesis keeps positions by identity ---------------------------
    {
        using sigflow::graph_edit::ClassifyIncremental;
        Json record = {{"snapshot_id", "s1"},
                       {"config_sha", "c1"},
                       {"synth_id", "default"},
                       {"top", "top"},
                       {"passes", Json::array({"proc"})},
                       {"files", {{"rtl/design.v", "h1"}}},
                       {"definitions", {{"top", "d1"}, {"leaf", "d2"}}},
                       {"reachable", Json::array({"top", "leaf"})},
                       {"layout_revision", "l1"}};
        Json layout_only = record;
        layout_only["layout_revision"] = "l2";
        const Json first = ClassifyIncremental(record, layout_only);
        Check(first.value("decision", "") == "layout_only" &&
                  first["reuse"].value("layout", false),
              "u5.7/draft: a layout-only change reuses the layout " +
                  first.dump().substr(0, 180));
        Json unreachable = record;
        unreachable["definitions"]["spare"] = "d3";
        record["definitions"]["spare"] = "d0";
        const Json second = ClassifyIncremental(record, unreachable);
        Check(second.value("decision", "") == "source_local" &&
                  second["reuse"].value("layout", false),
              "u5.7/draft: a change outside the hierarchy still reuses the layout " +
                  second.dump().substr(0, 180));
        Json reachable = record;
        reachable["definitions"]["top"] = "d9";
        const Json third = ClassifyIncremental(record, reachable);
        Check(third.value("decision", "") == "full",
              "u5.7/draft: a change inside the hierarchy keeps no reuse " +
                  third.dump().substr(0, 180));
    }

    engine.CloseSession(handle);
    return u2_test::Summary("u2_draft_experience_test");
}
