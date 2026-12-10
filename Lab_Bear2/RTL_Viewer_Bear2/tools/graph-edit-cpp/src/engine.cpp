#include <cstdio>
#include "graph_edit/engine.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <optional>
#include <set>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <chrono>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "graph_edit/draft.h"
#include "graph_edit/frontend.h"
#include "graph_edit/graph.h"
#include "graph_edit/identity.h"
#include "graph_edit/layout.h"
#include "graph_edit/project.h"
#include "graph_edit/session_store.h"
#include "graph_edit/transaction.h"
#include "graph_edit/u2_library.h"
#include "graph_edit/u2_port_edit.h"
#include "graph_edit/u2_session.h"
#include "graph_edit/u7_patchplan.h"
#include "source_map.h"

namespace sigflow::graph_edit {



struct GraphEditEngine::Impl {
    struct SessionRuntime {
        SessionHandle handle;
        // Cross-process single writer: the lease is acquired when the session is
        // created or opened and released when the runtime is destroyed (Close).
        WriterLease writer_lease;
        std::uint64_t open_epoch = 0;
        bool opened = false;
        ProjectSnapshot snapshot;
        std::string netlist_json;
        nlohmann::json base_graph = nlohmann::json::object();
        // The frozen netlist, parsed once: every publish of this session borrows it
        // instead of parsing the same text again.
        nlohmann::json netlist_document = nlohmann::json::object();
        // The derived relation arrays of the last publish. An edit that leaves the graph's
        // connectivity alone (a port width, a direction, a name) reuses them instead of
        // rebuilding twenty thousand edge objects.
        u2::RelationCache relation_cache;
        // The source and elaborated layers of the last publish, reusable because both are
        // functions of the snapshot and the configuration alone (about 120 ms on a real
        // design). The component library digest travels with them.
        u2::ReusableLayers reusable_layers;
        // The graph's blocks as the last publish left them: an edit usually moves one array,
        // and a block whose value did not move is neither dumped nor hashed again.
        u2::GraphBlockCache graph_blocks;
        // The graph projection of the payload. Building it walks every connection, and
        // a viewer asks for the state far more often than it changes the graph, so the
        // projection of the current graph is kept and only rebuilt when it moves.
        // Mutable because remembering it is not a state change of the session.
        mutable nlohmann::json graph_view_cache;
        mutable std::string graph_view_key;
        DraftModel draft;
        nlohmann::json layout = nlohmann::json::object();
        std::filesystem::path artifact_directory;
        nlohmann::json replay_conflicts = nlohmann::json::array();
        nlohmann::json frontend_artifacts = nlohmann::json::object();
        nlohmann::json last_commit = nlohmann::json::object();
        // The write-back candidate: a patch plan frozen against the inputs it was computed
        // from, plus the staged file texts. Nothing on disk changes until a commit.
        nlohmann::json candidate_plan = nlohmann::json::object();
        nlohmann::json last_verification = nlohmann::json::object();
        nlohmann::json candidate = nlohmann::json::object();
        bool restored_from_store = false;
        bool graph_stale = false;

        // The frozen frontend artifacts the layered IR is derived from, and the
        // digest that identifies this configuration. The layered IR itself is
        // not held here: it lives in the immutable revision named by
        // ir_revision_id, and that revision is the single authority.
        nlohmann::json source_ir = nlohmann::json::object();
        nlohmann::json semantic_ir = nlohmann::json::object();
        std::string config_digest;
        std::string ir_revision_id;
        std::uint64_t ir_sequence = 0;
        // Schema of the revision named by ir_revision_id. Together with the
        // sequence it lets the next publish skip re-parsing the parent revision.
        std::string ir_schema;
        // Behavioural model of the frozen artifacts, reused by every publish in
        // this session; the cache checks the snapshot and the configuration before it
        // reuses anything. Mutable because filling it is not a state change: the value
        // is a pure function of the frozen artifacts.
        mutable u2::BehaviorCache behavior_cache;
        std::string ir_semantic_digest;
        std::string ir_layout_digest;

        // The locked component library this session is bound to. The authored
        // file is the source, the digest is the identity and the store under
        // <work>/cpp-engine/component-library is an immutable mirror.
        std::string component_library_id;
        std::string component_library_version;
        std::string component_library_digest;
        std::size_t component_instance_count = 0;
        nlohmann::json component_object_bindings = nlohmann::json::object();
        std::size_t component_fragment_count = 0;
    };
    mutable std::mutex mutex;
    std::unordered_map<std::string, SessionRuntime> sessions;
    LogSink log_sink;
};

namespace {
OperationResult Failure(ErrorCode code, std::string message,
                        std::string operation_id = {}) {
    OperationResult result;
    result.operation_id = std::move(operation_id);
    result.error.code = code;
    result.error.message = std::move(message);
    return result;
}

void RequireSchema(const nlohmann::json& json, const char* expected) {
    if (!json.is_object() || json.value("schema", std::string{}) != expected)
        throw std::invalid_argument(std::string("expected schema ") + expected);
}

OperationResult Success(std::string operation_id, nlohmann::json payload = nlohmann::json::object()) {
    OperationResult result;
    result.ok = true;
    result.operation_id = std::move(operation_id);
    result.payload = std::move(payload);
    return result;
}

const nlohmann::json* FindObject(const nlohmann::json& graph, const std::string& table,
                                const std::string& id) {
    if (!graph.contains(table) || !graph.at(table).is_array()) return nullptr;
    for (const auto& item : graph.at(table))
        if (item.value("id", "") == id) return &item;
    return nullptr;
}

bool WriteArtifact(const std::filesystem::path& path, const std::string& contents,
                   std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) { if (error) *error = "cannot create engine work directory: " + ec.message(); return false; }
    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) { if (error) *error = "cannot write engine artifact: " + temporary.string(); return false; }
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.flush();
        if (!output) { if (error) *error = "failed writing engine artifact: " + temporary.string(); return false; }
    }
#if defined(_WIN32)
    if (!::MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        ec = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
#else
    std::filesystem::rename(temporary, path, ec);
#endif
    if (ec) { if (error) *error = "cannot publish engine artifact: " + ec.message(); return false; }
    return true;
}

 nlohmann::json SessionState(const auto& session, bool include_projection = false) {
    // The graph and its projection are carried at the top level of this payload,
    // so the draft summary must not copy them a second time.
    const auto draft = DraftState(session.draft, false);
    const auto& graph = session.draft.graph;
    // The key is the graph's own version plus the draft revision: either changes on
    // every mutation (an operation, an undo, a redo, a discard, a restore), so a hit
    // means the graph has not moved since the projection was built.
    const std::string view_key = graph.value("version", std::string{}) + "#" +
                                 std::to_string(session.draft.revision);
    if (include_projection &&
        (session.graph_view_key != view_key || session.graph_view_cache.is_null())) {
        session.graph_view_cache = GraphView(graph);
        session.graph_view_key = view_key;
    }
    nlohmann::json definitions = nlohmann::json::array();
    for (const auto& def : graph.value("defs", nlohmann::json::array())) {
        nlohmann::json ports = nlohmann::json::array(), instances = nlohmann::json::array();
        for (const auto& id : def.value("ports", nlohmann::json::array()))
            if (const auto* port = FindObject(graph, "ports", id.template get<std::string>())) ports.push_back(port->value("name", ""));
        for (const auto& id : def.value("instances", nlohmann::json::array()))
            if (const auto* inst = FindObject(graph, "instances", id.template get<std::string>())) instances.push_back(inst->value("name", ""));
        definitions.push_back({{"id", def.value("id", "")}, {"name", def.value("name", "")},
                               {"file", def.value("file", "")}, {"ports", ports}, {"instances", instances}});
    }
    // Older receipts lack the verification scope; retain their original value for
    // audit but never promote it to a present-day equivalence guarantee.
    nlohmann::json commit_view = session.last_commit;
    if (commit_view.is_object() && commit_view.contains("equivalent") &&
        !commit_view.contains("verification_kind")) {
        commit_view["legacy_equivalent"] = commit_view["equivalent"];
        commit_view["equivalent"] = false;
        commit_view["behavioral_assurance"] = "legacy_unverified";
    }
    nlohmann::json state = {{"schema", "sigflow.sgraph-session/1"}, {"ok", true},
        {"config_path", session.handle.project_config_path}, {"work", session.handle.work_directory},
        {"snapshot", session.snapshot.Summary()}, {"graph_version", session.base_graph.value("version", "")},
        {"graph_stale", session.graph_stale},
        {"top", graph.value("top", "")}, {"definitions", definitions},
        {"revision", draft.value("revision", 0)}, {"draft_id", draft.value("draft_id", "")},
        {"ops", draft.value("ops", nlohmann::json::array())},
        {"redo", draft.value("redo", nlohmann::json::array())},
        {"issues", draft.value("issues", nlohmann::json::array())},
        {"can_submit", draft.value("can_submit", false)},
        {"submit_blockers", draft.value("submit_blockers", nlohmann::json::array())},
        {"replay_conflicts", session.replay_conflicts}, {"last_commit", commit_view},
        {"frontend_artifacts", session.frontend_artifacts},
        {"ir", {{"revision_id", session.ir_revision_id},
                // Diagnostics: did this publish reuse the derived relation arrays?
                {"relation_reused", session.relation_cache.reused},
                {"sequence", session.ir_sequence},
                {"config_digest", session.config_digest},
                {"semantic_digest", session.ir_semantic_digest},
                {"layout_digest", session.ir_layout_digest},
                {"published", !session.ir_revision_id.empty()},
                {"directory", u2::SessionRevisionDirectory(session.handle.work_directory)}}},
        {"component_library", {{"id", session.component_library_id},
                               {"version", session.component_library_version},
                               {"digest", session.component_library_digest},
                               {"locked", !session.component_library_digest.empty()},
                               {"instances", session.component_instance_count},
                               {"fragments", session.component_fragment_count},
                               // Reverse index: which library instances point at a
                               // design object, so the reference is navigable in both
                               // directions instead of only library -> graph.
                               {"object_bindings", session.component_object_bindings}}},
        {"graph", graph},
        {"graph_view", include_projection ? session.graph_view_cache : nlohmann::json::object()},
        {"layout", session.layout},
        {"draft", draft},
        {"protocol", {{"apply", {{"kind", "connect|disconnect|delete_instance|add_instance|add_module|delete_module|add_port|delete_port|set_port|set_param|replace_operator|rewire_use_site|split_definition|split_shared_branch|composite"},
                                   {"base_revision", draft.value("revision", 0)}}}}}};
    // The payload says whether it carries the projection, so a consumer never has to
    // guess why the field is empty.
    state["projection_included"] = include_projection;
    if (!include_projection) state["graph_view"] = nlohmann::json::object();
    return state;
}

template <typename Session>
bool RevisionMatches(const Session& session, const RevisionToken& expected) {
    const auto current_revision = session.opened ? session.draft.revision : 0;
    return (expected.snapshot_id.empty() || (session.opened && expected.snapshot_id == session.snapshot.id)) &&
           expected.draft_revision == current_revision;
}

template <typename Session>
bool HandleMatches(const Session& session, const SessionHandle& handle) {
    return session.handle.id == handle.id && session.handle.api_version == handle.api_version &&
           session.handle.project_config_path == handle.project_config_path &&
           session.handle.work_directory == handle.work_directory;
}

OperationResult Refused(const std::string& operation, const std::string& message,
                        ErrorCode code = ErrorCode::invalid_request) {
    return Failure(code, message, operation);
}

ErrorCode ParseErrorCode(const std::string& value) {
    for (const auto code : {ErrorCode::none, ErrorCode::invalid_request,
                            ErrorCode::incompatible_api, ErrorCode::stale_revision,
                            ErrorCode::conflict, ErrorCode::unsupported,
                            ErrorCode::not_implemented, ErrorCode::io_error,
                            ErrorCode::internal_error}) {
        if (value == ToString(code)) return code;
    }
    throw std::invalid_argument("unknown graph-edit error code: " + value);
}

// ------------------------------------------------------------------ persistence
// Drafts survive a reopen: the stored session keeps the ordered EditIntents and
// the mutating API replays them on top of the freshly frozen baseline, exactly
// like sg_session replays `draft.json`. A changed baseline, a stale config or a
// failing replay never silently keeps a wrong draft: it is recorded in
// `replay_conflicts` and the draft is rebuilt from the frozen graph.
template <typename Session>
StoredSession CaptureSession(const Session& session) {
    StoredSession stored;
    stored.config_path = session.handle.project_config_path;
    stored.snapshot_id = session.snapshot.id;
    stored.base_version = session.base_graph.value("version", "");
    stored.draft_id = DraftId(session.draft);
    stored.ir_revision_id = session.ir_revision_id;
    stored.component_library_id = session.component_library_id;
    stored.component_library_version = session.component_library_version;
    stored.component_library_digest = session.component_library_digest;
    stored.revision = session.draft.revision;
    stored.op_seq = session.draft.op_seq;
    stored.ops = session.draft.ops;
    stored.redo = session.draft.redo;
    stored.conflicts = session.replay_conflicts;
    stored.last_commit = session.last_commit;
    stored.layout = session.layout;
    return stored;
}

template <typename Session>
bool PersistSession(const Session& session, std::string* error) {
    return SaveStoredSession(session.handle.work_directory, CaptureSession(session), error);
}

// Publishes the layered IR for `draft` + `layout` and returns the revision the
// session must point at. This is the only place the U2 layers are written.
struct LayeredPublish {
    bool ok = false;
    bool parent_dropped = false;
    std::string error;
    u2::SessionIrState state;
    // The parsed netlist, when this publish had to parse it: the caller keeps it so no
    // later publish in the session parses the same text again.
    nlohmann::json netlist_document;
};

// Snapshot artifacts are the evidence of what was frozen and what the frontend made of
// it. A reopen freezes the same inputs and runs the same frontend, so writing them again
// would deposit a second identical copy of the same tens of megabytes. Every generation
// records the snapshot digest it was written for, so an existing generation for exactly
// this snapshot is that evidence; reuse it and write nothing.
//
// Only complete generations are considered: the staging directory is renamed into place
// after every file is written, so a directory under snapshots/ has no partial content.
std::optional<std::filesystem::path> FindReusableGeneration(
    const std::filesystem::path& engine_work, const std::string& snapshot_id,
    const std::vector<std::string>& required_files) {
    const auto root = engine_work / "snapshots";
    std::error_code status_error;
    if (!std::filesystem::is_directory(root, status_error)) return std::nullopt;
    for (const auto& entry : std::filesystem::directory_iterator(root, status_error)) {
        if (status_error) break;
        if (!entry.is_directory()) continue;
        const auto recorded = entry.path() / "snapshot" / "SNAPSHOT.json";
        if (!std::filesystem::is_regular_file(recorded, status_error)) continue;
        std::ifstream stream(recorded, std::ios::binary);
        if (!stream) continue;
        const std::string text((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
        if (text.empty()) continue;
        try {
            if (nlohmann::json::parse(text).value("id", std::string{}) != snapshot_id) continue;
        } catch (const std::exception&) {
            continue;  // an unreadable record is not evidence of anything
        }
        bool complete = true;
        for (const auto& name : required_files) {
            if (!std::filesystem::is_regular_file(entry.path() / name, status_error)) {
                complete = false;
                break;
            }
        }
        if (complete) return entry.path();
    }
    return std::nullopt;
}



// Reads the graph a generation recorded and verifies it against the hash stored beside
// it. Rebuilding the graph from the netlist costs about 0.75 s on a real design and
// produces exactly this document; reading it back is cheaper, and the recorded hash is
// what makes the shortcut safe.
bool LoadRecordedGraph(const std::filesystem::path& engine_work, const std::string& snapshot_id,
                       nlohmann::json* graph) {
    if (graph == nullptr) return false;
    const auto reusable = FindReusableGeneration(
        engine_work, snapshot_id,
        {"snapshot/source-ir.json", "snapshot/semantic-ir.json", "netlist.json", "graph.json",
         "layout.json"});
    if (!reusable) return false;
    std::string summary_text;
    {
        std::ifstream stream(*reusable / "snapshot" / "SNAPSHOT.json", std::ios::binary);
        if (!stream) return false;
        summary_text = std::string((std::istreambuf_iterator<char>(stream)),
                                   std::istreambuf_iterator<char>());
    }
    std::string expected;
    try {
        const nlohmann::json summary = nlohmann::json::parse(summary_text);
        const auto record = summary.find("graph_artifact");
        if (record == summary.end() || !record->is_object()) return false;
        expected = record->value("sha256", std::string{});
    } catch (const std::exception&) {
        return false;
    }
    if (expected.empty()) return false;
    std::string text;
    {
        std::ifstream stream(*reusable / "graph.json", std::ios::binary);
        if (!stream) return false;
        text = std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    }
    if (text.empty() || sigflow::sync::Sha256Hex(text) != expected) return false;
    try {
        *graph = nlohmann::json::parse(text);
    } catch (const std::exception&) {
        return false;
    }
    return graph->is_object();
}

// Reads the frontend artifacts a generation recorded, and verifies each one against
// the hash stored beside it. A reopen freezes the same inputs and would run the same
// frontend again (about 0.8 s on a real design); the recorded output is the same
// evidence, so it is read instead — but only when it still matches its record, which
// is what keeps a hand-edited artifact from reaching a revision.
bool LoadRecordedFrontend(const std::filesystem::path& engine_work,
                          const std::string& snapshot_id, FrontendArtifacts* frontend) {
    if (frontend == nullptr) return false;
    const auto reusable = FindReusableGeneration(
        engine_work, snapshot_id,
        {"snapshot/source-ir.json", "snapshot/semantic-ir.json", "netlist.json", "graph.json",
         "layout.json"});
    if (!reusable) return false;
    const auto read_text = [](const std::filesystem::path& path, std::string* text) {
        std::ifstream stream(path, std::ios::binary);
        if (!stream) return false;
        *text = std::string((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());
        return true;
    };
    std::string summary_text;
    if (!read_text(*reusable / "snapshot" / "SNAPSHOT.json", &summary_text) || summary_text.empty())
        return false;
    nlohmann::json artifacts = nlohmann::json::object();
    nlohmann::json diagnostics = nlohmann::json::array();
    try {
        const nlohmann::json summary = nlohmann::json::parse(summary_text);
        artifacts = summary.value("frontend_artifacts", nlohmann::json::object());
        diagnostics = artifacts.value("diagnostics", nlohmann::json::array());
    } catch (const std::exception&) {
        return false;
    }
    const auto recorded_hash = [&](const char* key) {
        if (!artifacts.is_object()) return std::string{};
        const auto entry = artifacts.find(key);
        if (entry == artifacts.end() || !entry->is_object()) return std::string{};
        return entry->value("sha256", std::string{});
    };
    const auto verified_json = [&](const char* key, const std::filesystem::path& path,
                                   nlohmann::json* value) {
        const std::string expected = recorded_hash(key);
        if (expected.empty()) return false;  // nothing to verify against: recompute
        std::string text;
        if (!read_text(path, &text) || text.empty()) return false;
        if (sigflow::sync::Sha256Hex(text) != expected) return false;
        try {
            *value = nlohmann::json::parse(text);
        } catch (const std::exception&) {
            return false;
        }
        return true;
    };
    FrontendArtifacts loaded;
    if (!verified_json("source_ir", *reusable / "snapshot" / "source-ir.json", &loaded.source_ir))
        return false;
    if (!verified_json("semantic_ir", *reusable / "snapshot" / "semantic-ir.json",
                       &loaded.semantic_ir))
        return false;
    // The netlist is kept as text: the publish stores it verbatim and the graph build
    // parses it once, so reading it back is cheaper than producing it again.
    const std::string netlist_hash = recorded_hash("netlist");
    if (netlist_hash.empty()) return false;
    std::string netlist_text;
    if (!read_text(*reusable / "netlist.json", &netlist_text) || netlist_text.empty())
        return false;
    if (sigflow::sync::Sha256Hex(netlist_text) != netlist_hash) return false;
    loaded.netlist_json = std::move(netlist_text);
    loaded.diagnostics = std::move(diagnostics);
    loaded.ok = true;
    *frontend = std::move(loaded);
    return true;
}

LayeredPublish PublishLayeredIr(const std::string& work_directory, const std::string& snapshot_id,
                                const std::string& config_digest, const std::string& language,
                                const nlohmann::json& source_ir,
                                const nlohmann::json& semantic_ir,
                                const std::string& netlist_text, const DraftModel& draft,
                                const nlohmann::json& layout,
                                const std::string& current_revision_id, const std::string& op,
                                const std::string& library_digest,
                                const nlohmann::json& migration = nlohmann::json(nullptr),
                                const u2::ParentRevisionSummary* known_parent = nullptr,
                                u2::BehaviorCache* behavior_cache = nullptr,
                                const nlohmann::json* netlist_ref = nullptr,
                                u2::RelationCache* relation_cache = nullptr,
                                u2::ReusableLayers* reuse = nullptr,
                                u2::GraphBlockCache* block_cache = nullptr,
                                u2::LayeredIrBundle* built_bundle = nullptr) {
    LayeredPublish published;
    u2::SessionIrInput input;
    input.work_directory = work_directory;
    input.snapshot_id = snapshot_id;
    input.config_digest = config_digest;
    input.language = language;
    // Borrowed, not copied: the caller owns all four documents for the length of this
    // call (the engine passes what its session already holds).
    input.block_cache = block_cache;
    input.source_ir_ref = &source_ir;
    input.semantic_ir_ref = &semantic_ir;
    if (netlist_ref != nullptr) {
        input.netlist_ref = netlist_ref;
    } else if (!netlist_text.empty()) {
        try {
            input.netlist = nlohmann::json::parse(netlist_text);
        } catch (const std::exception& exception) {
            published.error =
                std::string("the frozen netlist is not valid JSON: ") + exception.what();
            return published;
        }
    }
    // By reference: the draft already owns this document and the bundle builder only
    // reads it, so a copy here would be pure overhead on the largest value in the
    // revision.
    input.graph_ref = &draft.graph;
    input.layout_ref = &layout;
    input.operations = draft.ops;
    input.layout = layout;
    // The behaviour model only depends on the frozen artifacts, so a session that
    // publishes repeatedly keeps it and skips the AST walk on every edit.
    input.behavior_cache = behavior_cache;
    if (known_parent) {
        // The caller just loaded and validated that exact revision, so the store
        // reuses its sequence and schema instead of reading it again.
        input.parent_known = true;
        input.parent_sequence = known_parent->sequence;
        input.parent_schema = known_parent->schema;
    }
    if (!library_digest.empty()) {
        u2::ComponentLibrary library;
        std::vector<u2::ComponentInstance> instances;
        std::string library_error;
        if (!u2::LoadStoredComponentLibrary(work_directory, library_digest, &library, &library_error) ||
            !u2::LoadLibraryInstances(work_directory, &instances, nullptr, &library_error)) {
            published.error = "cannot load locked component binding: " + library_error;
            return published;
        }
        input.authored_library = {{"id", library.library_id}, {"version", library.library_version},
                                  {"digest", library.digest}};
        for (const auto& instance : instances) {
            if (!u2::ValidateComponentInstance(instance, library.locked, &library_error)) {
                published.error = "invalid locked component instance: " + library_error;
                return published;
            }
            input.authored_instances.push_back(u2::InstanceToJson(instance));
        }
    }

    std::string parent = current_revision_id;
    if (!parent.empty() && !u2::SessionRevisionExists(work_directory, parent)) {
        // The revision the session pointed at is gone. Starting a new chain is
        // recorded rather than hidden, and the caller stores the conflict.
        published.parent_dropped = true;
        parent.clear();
    }
    input.migration = migration;
    if (published.parent_dropped && input.migration.is_null()) {
        input.migration = {{"kind", "rebuild"},
                           {"reason", "the parent revision was missing from the store"}};
    }
    std::string error;
    input.relation_cache = relation_cache;
    // The bundle is handed back so the caller can keep the two layers it may reuse; moving
    // two envelopes out of it is free, whereas reading them back would cost two blob loads.
    // The guard for carrying the two layers forward: they were published by this session,
    // and the component library digest is the same as when they were built. The snapshot and
    // configuration cannot have changed -- a session is bound to one of each.
    if (reuse != nullptr && reuse->known && reuse->library_digest == library_digest) {
        input.reusable_source = &reuse->source;
        input.reusable_elaborated = &reuse->elaborated;
    }
    u2::LayeredIrBundle built;
    if (!u2::PublishSessionState(input, parent, op, &published.state, &error, built_bundle)) {
        published.error = error;
        return published;
    }
    // Keep the two layers this publish built, moved out of the bundle: the next publish may
    // hand them back instead of assembling 17 MB again.
    if (reuse != nullptr && built_bundle != nullptr &&
        built_bundle->layers.size() == u2::AllLayers().size()) {
        if (u2::LayerEnvelope* source = built_bundle->Find(u2::IrLayer::source))
            reuse->source = std::move(*source);
        if (u2::LayerEnvelope* elaborated = built_bundle->Find(u2::IrLayer::elaborated))
            reuse->elaborated = std::move(*elaborated);
        reuse->known = true;
        reuse->library_digest = library_digest;
    }
    // When this call had to parse the netlist, the parsed document goes back to the
    // caller: a session keeps it and hands it over on every later publish.
    if (netlist_ref == nullptr && !input.netlist.is_null() && input.netlist.is_object()) {
        published.netlist_document = std::move(input.netlist);
    }
    published.ok = true;
    return published;
}

// Reads the project configuration and every source file it names. The paths inside the
// configuration are relative to the configuration itself, which is how the frontend reads
// them too; the keys are kept exactly as written because that is what the graph records in
// `def.file`.
std::filesystem::path ResolveProjectRoot(const std::filesystem::path& cfgFsPath,
                                         const nlohmann::json& parsed) {
    std::filesystem::path root = cfgFsPath.parent_path();
    if (parsed.is_object() && parsed.contains("root") && parsed["root"].is_string()) {
        const std::string rootStr = parsed["root"].get<std::string>();
        if (!rootStr.empty()) {
            std::filesystem::path configuredRoot;
            try {
                configuredRoot = std::filesystem::u8path(rootStr);
            } catch (...) {
                configuredRoot = std::filesystem::path(rootStr);
            }
            root = configuredRoot.is_absolute() ? configuredRoot : (root / configuredRoot);
        }
    }
    return root;
}

bool LoadProjectSources(const std::string& config_path, nlohmann::json* config,
                       nlohmann::json* files, std::string* error) {
    if (config_path.empty()) {
        if (error) *error = "the session has no project configuration";
        return false;
    }
    std::filesystem::path cfgFsPath;
    try {
        cfgFsPath = std::filesystem::u8path(config_path);
    } catch (...) {
        cfgFsPath = std::filesystem::path(config_path);
    }
    std::ifstream stream(cfgFsPath, std::ios::binary);
    if (!stream) {
        stream.open(config_path, std::ios::binary);
    }
    if (!stream) {
        if (error) *error = "cannot read the project configuration at " + config_path;
        return false;
    }
    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(stream);
    } catch (const std::exception& exception) {
        if (error) *error = std::string("the project configuration is not valid JSON: ") + exception.what();
        return false;
    }
    std::filesystem::path root = cfgFsPath.parent_path();
    if (parsed.contains("root") && parsed["root"].is_string()) {
        const std::string rootStr = parsed["root"].get<std::string>();
        if (!rootStr.empty()) {
            std::filesystem::path configuredRoot;
            try {
                configuredRoot = std::filesystem::u8path(rootStr);
            } catch (...) {
                configuredRoot = std::filesystem::path(rootStr);
            }
            root = configuredRoot.is_absolute() ? configuredRoot : (root / configuredRoot);
        }
    }
    nlohmann::json loaded = nlohmann::json::object();
    for (const auto& item : parsed.value("files", nlohmann::json::array())) {
        if (!item.is_string()) continue;
        const std::string relative = item.get<std::string>();
        std::filesystem::path relPath;
        try {
            relPath = std::filesystem::u8path(relative);
        } catch (...) {
            relPath = std::filesystem::path(relative);
        }
        std::ifstream source(root / relPath, std::ios::binary);
        if (!source) {
            source.open(root / relative, std::ios::binary);
        }
        if (!source) {
            if (error) *error = "cannot read the source file '" + relative + "' next to " + config_path;
            return false;
        }
        std::string text((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
        loaded[relative] = std::move(text);
    }
    *config = std::move(parsed);
    *files = std::move(loaded);
    return true;
}

template <typename Session>
LayeredPublish PublishRuntime(Session& session, const DraftModel& draft,
                              const nlohmann::json& layout, const std::string& op) {
    // The session's own state names the parent revision, its sequence and its
    // schema, so an edit publish does not have to load the parent document again.
    const u2::ParentRevisionSummary parent{session.ir_revision_id, session.ir_schema,
                                           session.ir_sequence};
    u2::LayeredIrBundle built;
    LayeredPublish published =
        PublishLayeredIr(session.handle.work_directory, session.snapshot.id,
                            session.config_digest, session.snapshot.language, session.source_ir,
                            session.semantic_ir, session.netlist_json, draft, layout,
                            session.ir_revision_id, op, session.component_library_digest,
                            nlohmann::json(nullptr),
                            session.ir_revision_id.empty() ? nullptr : &parent,
                            &session.behavior_cache,
                            &session.netlist_document,
                            // An edit reuses the derived relation arrays when the graph's
                            // connectivity did not move.
                            &session.relation_cache, &session.reusable_layers,
                            &session.graph_blocks, &built);
    return published;
}
template <typename Session>
bool PersistNext(const Session& session, const DraftModel& draft,
                 const nlohmann::json& layout, const u2::SessionIrState& ir,
                 std::string* error) {
    auto stored = CaptureSession(session);
    stored.draft_id = DraftId(draft);
    stored.revision = draft.revision;
    stored.op_seq = draft.op_seq;
    stored.ops = draft.ops;
    stored.redo = draft.redo;
    stored.layout = layout;
    stored.ir_revision_id = ir.revision_id;
    return SaveStoredSession(session.handle.work_directory, stored, error);
}

// Publishes the layered IR, then persists the session, then swaps the runtime
// state. A failure at any step leaves the runtime exactly as it was: the IR
// revision that may already have been written is immutable and simply not
// referenced, which is harmless, whereas a half-applied draft would not be.
template <typename Session>
bool CommitDraft(Session* session, DraftModel next_draft, nlohmann::json next_layout,
                 const std::string& op, std::string* error) {
    const LayeredPublish published = PublishRuntime(*session, next_draft, next_layout, op);
    if (!published.ok) {
        if (error) *error = "cannot publish the layered IR revision: " + published.error;
        return false;
    }
    // Adopt the published state first: the stored session is captured *from the
    // session*, so the draft has to be the one that was just published. A caller that
    // staged the edit by moving the draft out (all of them do) would otherwise persist a
    // moved-from draft.
    session->draft = std::move(next_draft);
    session->layout = std::move(next_layout);
    if (!PersistNext(*session, session->draft, session->layout, published.state, error)) return false;
    session->ir_revision_id = published.state.revision_id;
    session->ir_sequence = published.state.sequence;
    session->ir_schema = published.state.schema;
    session->ir_semantic_digest = published.state.semantic_digest;
    session->ir_layout_digest = published.state.layout_digest;
    if (published.parent_dropped) {
        session->replay_conflicts.push_back(
            {{"kind", "ir-parent"},
             {"reason", "the previous IR revision was missing; a new chain was started"}});
    }
    WriteArtifact(session->artifact_directory / "layout.json", session->layout.dump(1), nullptr);
    return true;
}

template <typename Session>
bool RestoreDraft(Session* session, const StoredSession& stored,
                  nlohmann::json* conflicts) {
    *conflicts = nlohmann::json::array();
    if (stored.base_version != session->base_graph.value("version", "")) {
        conflicts->push_back({{"kind", "baseline"},
                              {"reason", "the frozen baseline changed since the draft was stored"},
                              {"stored", stored.base_version},
                              {"current", session->base_graph.value("version", "")}});
        if (stored.ops.empty()) return true;
        return false;
    }
    DraftModel restored;
    InitDraft(&restored, session->base_graph);
    size_t index = 0;
    for (const auto& operation : stored.ops) {
        const auto intent = operation.value("intent", nlohmann::json::object());
        std::string error;
        if (!ApplyIntent(&restored, intent, &error)) {
            conflicts->push_back({{"kind", "replay"},
                                  {"reason", error},
                                  {"step", index},
                                  {"intent", intent}});
            return false;
        }
        ++index;
    }
    restored.revision = stored.revision;
    restored.op_seq = stored.op_seq;
    for (const auto& operation : stored.redo) restored.redo.push_back(operation);
    session->draft = std::move(restored);
    return true;
}

}  // namespace

GraphEditEngine::GraphEditEngine() : impl_(std::make_unique<Impl>()) {}
GraphEditEngine::GraphEditEngine(LogSink log_sink) : GraphEditEngine() {
    impl_->log_sink = std::move(log_sink);
}
GraphEditEngine::~GraphEditEngine() = default;
GraphEditEngine::GraphEditEngine(GraphEditEngine&&) noexcept = default;
GraphEditEngine& GraphEditEngine::operator=(GraphEditEngine&&) noexcept = default;

void GraphEditEngine::SetLogSink(LogSink log_sink) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->log_sink = std::move(log_sink);
}

OperationResult GraphEditEngine::CreateSession(const SessionRequest& request) {
    if (request.api_version != kApiVersion)
        return Failure(ErrorCode::incompatible_api, "unsupported graph-edit API version",
                       "create-session");
    if (request.schema != kRequestSchema || request.project_config_path.empty() ||
        request.work_directory.empty())
        return Failure(ErrorCode::invalid_request,
                       "session request needs the supported schema, project config and work directory",
                       "create-session");
    SessionHandle handle;
    handle.project_config_path = request.project_config_path;
    handle.work_directory = request.work_directory;
    {
        static std::atomic_uint64_t next_session_id{1};
        std::lock_guard<std::mutex> lock(impl_->mutex);
        // One work directory has exactly one live writer: two sessions sharing a
        // directory would race on session.json and on the IR revision chain.
        for (const auto& entry : impl_->sessions) {
            if (entry.second.handle.work_directory == request.work_directory) {
                return Failure(ErrorCode::conflict,
                               "another live session already owns this work directory",
                               "create-session");
            }
        }
        handle.id = "cpp-sgraph-session-" +
                    std::to_string(next_session_id.fetch_add(1, std::memory_order_relaxed));
        Impl::SessionRuntime runtime;
        runtime.handle = handle;
        impl_->sessions.emplace(handle.id, std::move(runtime));
    }
    LogSink logger;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        logger = impl_->log_sink;
    }
    if (logger) logger(LogLevel::info, "created graph-edit session");
    OperationResult result;
    result.ok = true;
    result.operation_id = "create-session";
    result.payload = handle;
    return result;
}

OperationResult GraphEditEngine::CloseSession(const SessionHandle& session) {
    LogSink logger;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->sessions.find(session.id);
        if (found == impl_->sessions.end() ||
            found->second.handle.api_version != session.api_version ||
            found->second.handle.project_config_path != session.project_config_path ||
            found->second.handle.work_directory != session.work_directory)
            return Failure(ErrorCode::invalid_request, "unknown or already closed session",
                           "close-session");
        impl_->sessions.erase(found);
        logger = impl_->log_sink;
    }
    if (logger) logger(LogLevel::info, "closed graph-edit session");
    OperationResult result;
    result.ok = true;
    result.operation_id = "close-session";
    result.payload = {{"session_id", session.id}, {"closed", true}};
    return result;
}

OperationResult GraphEditEngine::Open(const SessionHandle& handle, CancellationToken* cancel) {
    return OpenWithTimeout(handle, std::chrono::milliseconds{0}, cancel);
}

OperationResult GraphEditEngine::OpenWithTimeout(const SessionHandle& handle,
                                                 std::chrono::milliseconds timeout,
                                                 CancellationToken* cancel) {
    try {
        return OpenImpl(handle, cancel, timeout);
    } catch (const std::exception& exception) {
        // The API boundary must never let an exception escape: a thrown JSON or
        // filesystem error is a structured failure, not a crash in the caller.
        return Failure(ErrorCode::internal_error,
                       std::string("open failed: ") + exception.what(), "open");
    }
}

OperationResult GraphEditEngine::OpenImpl(const SessionHandle& handle, CancellationToken* cancel,
                                          std::chrono::milliseconds timeout) {
    const auto open_started = std::chrono::steady_clock::now();
    std::uint64_t epoch = 0;
    bool previous_revision_available = false;
    bool previous_graph_stale = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->sessions.find(handle.id);
        if (found == impl_->sessions.end()) return Refused("open", "unknown graph-edit session");
        if (!HandleMatches(found->second, handle))
            return Refused("open", "session handle does not match its owner");
        // Cross-process single writer. Every mutation path (apply, undo, redo,
        // discard, move) runs only on an open session, so owning the lease here
        // covers the whole lifecycle; Close destroys the runtime and releases it.
        std::string lease_error;
        if (!found->second.writer_lease.IsHeld() &&
            !found->second.writer_lease.Acquire(handle.work_directory, &lease_error)) {
            return Refused("open", lease_error, ErrorCode::conflict);
        }
        epoch = ++found->second.open_epoch;
        previous_revision_available = found->second.opened;
        previous_graph_stale = found->second.graph_stale;
    }
    auto cancelled_result = [&] {
        auto failure = Failure(ErrorCode::conflict, "open was cancelled", "open");
        failure.error.details["diagnostics"] = nlohmann::json::array({
            {{"code", "CANCELLED"}, {"severity", "error"}, {"stage", "frontend"},
             {"file", ""}, {"start", 0}, {"end", 0}, {"line", 0}, {"column", 0},
             {"message", "open was cancelled; no partial revision was published"}}});
        failure.error.details["previous_revision_preserved"] = previous_revision_available;
        failure.error.details["source_buffer_preserved"] = true;
        failure.error.details["graph_stale"] = previous_graph_stale;
        return failure;
    };
    auto timeout_result = [&] {
        auto failure = Failure(ErrorCode::conflict,
            "open timeout expired before frontend completion; no partial revision was published", "open");
        failure.error.details["diagnostics"] = nlohmann::json::array({
            {{"code", "TIMEOUT"}, {"severity", "error"}, {"stage", "snapshot"},
             {"file", ""}, {"start", 0}, {"end", 0}, {"line", 0}, {"column", 0},
             {"message", "open timeout expired while freezing the project snapshot"}}});
        failure.error.details["previous_revision_preserved"] = previous_revision_available;
        failure.error.details["source_buffer_preserved"] = true;
        failure.error.details["graph_stale"] = previous_revision_available;
        if (previous_revision_available) {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            const auto found = impl_->sessions.find(handle.id);
            if (found != impl_->sessions.end() && found->second.open_epoch == epoch)
                found->second.graph_stale = true;
        }
        return failure;
    };
    if (cancel && cancel->IsCancelled()) return cancelled_result();
    ProjectSnapshot snapshot;
    std::string error;
    if (!FreezeProject(handle.project_config_path, &snapshot, &error)) {
        const auto lower = [&] {
            std::string value = error;
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return value;
        }();
        const std::string diagnostic_code = lower.find("include") != std::string::npos
            ? "RTL_INCLUDE_NOT_FOUND" : lower.find("source") != std::string::npos
            ? "PROJECT_SOURCE_NOT_FOUND" : "PROJECT_FREEZE_ERROR";
        auto failure = Failure(ErrorCode::invalid_request, error, "open");
        failure.error.details["diagnostics"] = nlohmann::json::array({
            {{"code", diagnostic_code}, {"severity", "error"},
             {"stage", "snapshot"}, {"file", ""}, {"start", 0}, {"end", 0},
             {"line", 0}, {"column", 0}, {"message", error}}});
        failure.error.details["previous_revision_preserved"] = previous_revision_available;
        failure.error.details["graph_stale"] = previous_revision_available;
        failure.error.details["source_buffer_preserved"] = true;
        if (previous_revision_available) {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            const auto found = impl_->sessions.find(handle.id);
            if (found != impl_->sessions.end() && found->second.open_epoch == epoch)
                found->second.graph_stale = true;
        }
        return failure;
    }
    if (cancel && cancel->IsCancelled()) return cancelled_result();
    auto frontend_timeout = timeout;
    if (timeout.count() > 0) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - open_started);
        if (elapsed >= timeout) return timeout_result();
        frontend_timeout = timeout - elapsed;
        if (frontend_timeout.count() == 0) frontend_timeout = std::chrono::milliseconds(1);
    }
    auto is_cancelled = [cancel] { return cancel && cancel->IsCancelled(); };
    const std::filesystem::path work(handle.work_directory);
    if (work.empty()) return Refused("open", "session work directory is empty");
    const auto engine_work = work / "cpp-engine";
    // A reopened project froze the same inputs last time, so the frontend artifacts of
    // that generation are the same evidence. Reading and verifying them (~60 ms) is
    // much cheaper than running the frontend again (~800 ms), and anything that does
    // not verify falls back to running it.
    FrontendArtifacts frontend;
    const bool recorded_frontend = LoadRecordedFrontend(engine_work, snapshot.id, &frontend);
    if (!recorded_frontend) frontend = BuildFrontendArtifacts(snapshot, is_cancelled, frontend_timeout);
    if (!frontend.ok) {
        ErrorCode code = ErrorCode::invalid_request;
        const auto diagnostic_code = frontend.diagnostics.empty()
            ? std::string{} : frontend.diagnostics.front().value("code", std::string{});
        if (diagnostic_code == "CANCELLED") code = ErrorCode::conflict;
        else if (diagnostic_code == "TIMEOUT") code = ErrorCode::conflict;
        else if (diagnostic_code.rfind("UNSUPPORTED_", 0) == 0 ||
                 diagnostic_code == "RTL_FRONTEND_ERROR") code = ErrorCode::unsupported;
        auto failure = Failure(code,
            frontend.error.empty() ? "C++ RTL frontend failed" : frontend.error, "open");
        failure.error.details["diagnostics"] = frontend.diagnostics;
        failure.error.details["snapshot_id"] = snapshot.id;
        failure.error.details["previous_revision_preserved"] = previous_revision_available;
        failure.error.details["graph_stale"] = previous_revision_available;
        failure.error.details["source_buffer_preserved"] = true;
        if (previous_revision_available && diagnostic_code != "CANCELLED") {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            const auto found = impl_->sessions.find(handle.id);
            if (found != impl_->sessions.end() && found->second.open_epoch == epoch)
                found->second.graph_stale = true;
        }
        return failure;
    }
    if (cancel && cancel->IsCancelled()) return cancelled_result();
    nlohmann::json graph;
    // Same reasoning as the frontend artifacts: a generation for this exact snapshot
    // already holds the graph that the netlist produces, with its hash recorded.
    const bool recorded_graph =
        recorded_frontend && LoadRecordedGraph(engine_work, snapshot.id, &graph);
    if (!recorded_graph && !BuildGraph(snapshot, frontend.netlist_json, &graph, &error))
        return Refused("open", error, ErrorCode::internal_error);
    // Computed on first use: a reopen restores the draft's layout from the session
    // document and would throw this one away, so it is only built when the artifacts
    // are written or when there is no stored layout to start from.
    nlohmann::json layout;
    const auto ensure_layout = [&]() -> const nlohmann::json& {
        if (layout.is_null()) layout = ComputeLayout(graph);
        return layout;
    };

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto generation = snapshot.id + "-" + std::to_string(nonce);
    const auto staging = engine_work / "staging" / generation;
    std::filesystem::path artifact_directory = engine_work / "snapshots" / generation;
    nlohmann::json snapshot_summary = snapshot.Summary();
    // The configuration digest covers what was frozen (ordering, contents,
    // includes, macros, libraries, tools) and nothing else, so a reference is
    // bound to the configuration it was issued under.
    const std::string config_digest = u2::JsonDigest(snapshot_summary);
    std::string source_ir_hash;
    std::string semantic_ir_hash;
    const auto reusable = FindReusableGeneration(
        engine_work, snapshot.id,
        {"snapshot/source-ir.json", "snapshot/semantic-ir.json", "netlist.json", "graph.json",
         "layout.json"});
    if (reusable) {
        // The record must describe its own artifacts: the session publishes those two
        // hashes, so a generation that cannot name them is not reusable.
        std::ifstream stream(*reusable / "snapshot" / "SNAPSHOT.json", std::ios::binary);
        if (stream) {
            const std::string text((std::istreambuf_iterator<char>(stream)),
                                   std::istreambuf_iterator<char>());
            try {
                const auto artifacts =
                    nlohmann::json::parse(text).value("frontend_artifacts", nlohmann::json::object());
                source_ir_hash =
                    artifacts.value("source_ir", nlohmann::json::object()).value("sha256", std::string{});
                semantic_ir_hash =
                    artifacts.value("semantic_ir", nlohmann::json::object()).value("sha256", std::string{});
            } catch (const std::exception&) {
                source_ir_hash.clear();
                semantic_ir_hash.clear();
            }
        }
        if (!source_ir_hash.empty() && !semantic_ir_hash.empty()) {
            artifact_directory = *reusable;
        }
    }
    if (artifact_directory == engine_work / "snapshots" / generation) {
        std::error_code fs_error;
        std::filesystem::create_directories(staging, fs_error);
        if (fs_error) return Refused("open", "cannot create C++ engine staging directory: " + fs_error.message(), ErrorCode::io_error);
        const auto snapshot_dir = staging / "snapshot";
        std::filesystem::create_directories(snapshot_dir / "files", fs_error);
        if (fs_error) return Refused("open", "cannot create snapshot directory: " + fs_error.message(), ErrorCode::io_error);
        for (const auto& file : snapshot.files) {
            if (!WriteArtifact(snapshot_dir / "files" / std::filesystem::path(file.path), file.contents, &error))
                return Refused("open", error, ErrorCode::io_error);
        }
        for (const auto& file : snapshot.includes) {
            if (!WriteArtifact(snapshot_dir / "includes" / std::filesystem::path(file.path), file.contents, &error))
                return Refused("open", error, ErrorCode::io_error);
        }
        const auto source_ir_text = frontend.source_ir.dump(2);
        const auto semantic_ir_text = frontend.semantic_ir.dump(2);
        source_ir_hash = sigflow::sync::Sha256Hex(source_ir_text);
        semantic_ir_hash = sigflow::sync::Sha256Hex(semantic_ir_text);
        // The netlist is recorded with its hash too, so a later open can read it back
        // and verify it instead of running the frontend again.
        const auto netlist_hash = sigflow::sync::Sha256Hex(frontend.netlist_json);
        // The graph is written compactly: it is a document for tools, not a human, and
        // the indented form tripled its size and the cost of reading it back.
        const auto graph_text = graph.dump();
        const auto graph_hash = sigflow::sync::Sha256Hex(graph_text);
        snapshot_summary["graph_artifact"] = {
            {"schema", "sigflow.graph-view/1"}, {"path", "graph.json"}, {"sha256", graph_hash}};
        snapshot_summary["frontend_artifacts"] = {
            {"source_ir", {{"schema", "sigflow.source-ir/1"},
                            {"path", "snapshot/source-ir.json"}, {"sha256", source_ir_hash}}},
            {"semantic_ir", {{"schema", "sigflow.semantic-ir/1"},
                              {"path", "snapshot/semantic-ir.json"}, {"sha256", semantic_ir_hash}}},
            {"netlist", {{"schema", "sigflow.yosys-json/1"},
                          {"path", "netlist.json"}, {"sha256", netlist_hash}}},
            {"diagnostics", frontend.diagnostics}};
        if (!WriteArtifact(snapshot_dir / "SNAPSHOT.json", snapshot_summary.dump(2), &error) ||
            !WriteArtifact(snapshot_dir / "source-ir.json", source_ir_text, &error) ||
            !WriteArtifact(snapshot_dir / "semantic-ir.json", semantic_ir_text, &error) ||
            !WriteArtifact(staging / "netlist.json", frontend.netlist_json, &error) ||
            !WriteArtifact(staging / "graph.json", graph_text, &error) ||
            !WriteArtifact(staging / "layout.json", ensure_layout().dump(1), &error))
            return Refused("open", error, ErrorCode::io_error);
        std::filesystem::create_directories(artifact_directory.parent_path(), fs_error);
        if (fs_error) return Refused("open", "cannot create C++ snapshot artifact directory: " + fs_error.message(), ErrorCode::io_error);
        std::filesystem::rename(staging, artifact_directory, fs_error);
        if (fs_error) return Refused("open", "cannot publish C++ snapshot artifacts: " + fs_error.message(), ErrorCode::io_error);
    }

    // ---- prepare the next state without touching the runtime ---------------
    DraftModel next_draft;
    InitDraft(&next_draft, graph);
    nlohmann::json next_conflicts = nlohmann::json::array();
    nlohmann::json next_layout = nullptr;
    nlohmann::json next_last_commit = nlohmann::json::object();
    bool restored_from_store = false;
    std::string parent_revision;
    // Filled when the parent revision is loaded below: the publish then reuses
    // its sequence and schema instead of parsing the same document again.
    u2::ParentRevisionSummary parent_summary;
    bool parent_summary_known = false;
    // The parent's own record of itself, kept for the publish decision: a reopen that would
    // publish the layers the parent already holds records no new revision.
    u2::IrRevision parent_document;
    bool parent_document_known = false;
    // A fresh session has no reusable behaviour model yet; this publish fills it, and
    // every later publish in the session reuses it.
    u2::BehaviorCache behavior_cache;
    // Same for the derived relation arrays: the open publish fills this, and the
    // first edit of the session can already reuse them.
    u2::RelationCache relation_cache;
    nlohmann::json recovery = nullptr;
    std::string library_id;
    std::string library_version;
    std::string library_digest;
    std::size_t library_instance_count = 0;
    std::size_t library_fragment_count = 0;
    {
        StoredSession stored;
        bool present = false;
        std::string store_error;
        if (!LoadStoredSession(handle.work_directory, &stored, &present, &store_error)) {
            next_conflicts.push_back({{"kind", "store"}, {"reason", store_error}});
        } else if (present && stored.config_path == handle.project_config_path &&
                   stored.base_version != graph.value("version", std::string{})) {
            // The stored draft was written against a different elaboration of the sources -- a
            // commit changed them, or the project moved underneath. Replaying its operations on
            // the new graph would edit a design they were never planned against, so the draft is
            // dropped and the graph is published from what the sources say now.
            next_conflicts.push_back(
                {{"kind", "store"},
                 {"reason", "the stored draft was written against graph version '" +
                                stored.base_version + "', the sources now elaborate to '" +
                                graph.value("version", std::string{}) + "'"}});
            // The draft is dropped, but a commit is not a draft: it is a fact about the working
            // tree, and forgetting it here would silently take away the ability to revert it.
            next_last_commit = stored.last_commit;
        } else if (present && stored.config_path == handle.project_config_path) {
            parent_revision = stored.ir_revision_id;
            struct RestoreTarget {
                nlohmann::json base_graph;
                DraftModel draft;
            };
            RestoreTarget target;
            target.base_graph = graph;
            nlohmann::json conflicts = nlohmann::json::array();
            if (RestoreDraft(&target, stored, &conflicts)) {
                next_draft = std::move(target.draft);
                restored_from_store = !stored.ops.empty();
                next_conflicts = std::move(conflicts);
        // The stored draft may already carry the state the parent revision published.
        // When it does (no operations recorded), that revision's own view_layout layer
        // describes exactly this graph, so it is carried forward instead of recomputed:
        // the layer is byte-identical by construction, and reading it costs a fraction
        // of computing it.
        bool carried = false;
        if (stored.ops.empty() && stored.ir_revision_id.size() == 64) {
            nlohmann::json recorded;
            std::string layer_error;
            if (u2::LoadSessionRevisionLayer(handle.work_directory, stored.ir_revision_id,
                                             u2::IrLayer::view_layout, &recorded, &layer_error) &&
                recorded.is_object() && recorded.contains("layout") &&
                recorded.at("layout").is_object() &&
                recorded.at("layout").value("graph_version", std::string{}) ==
                    next_draft.graph.value("version", std::string{})) {
                next_layout = recorded.at("layout");
                carried = true;
            }
        }
        if (!carried) {
            next_layout = ComputeLayout(next_draft.graph,
                                        stored.layout.is_object() ? stored.layout
                                                                   : nlohmann::json::object());
        }
                next_last_commit = stored.last_commit;
            } else {
                next_conflicts = std::move(conflicts);
            }
        }
        // Nothing restored a layout (no stored session): the base graph's own layout
        // is the draft's starting point.
        if (next_layout.is_null()) next_layout = ensure_layout();
        // The revision the session points at must still describe this snapshot
        // and configuration. Otherwise it is not a parent, it is a conflict, and
        // the session starts a new chain instead of pretending to continue one.
        if (!parent_revision.empty()) {
            u2::IrRevision stored_revision;
            std::string ir_error;
            // A missing revision can be restored from its immutable, separately
            // stored backup while this session owns the writer lease. Existing
            // revisions, including damaged ones, are never replaced here.
            if (!u2::SessionRevisionExists(handle.work_directory, parent_revision)) {
                u2::FileBlobSink revisions(u2::SessionRevisionDirectory(handle.work_directory));
                std::string restore_error;
                if (revisions.RestoreMissing(parent_revision, &restore_error)) {
                    next_conflicts.push_back({{"kind", "ir-revision-restored"},
                                              {"reason", "missing revision restored from backup"},
                                              {"revision", parent_revision}});
                }
            }
        // Only the identity of the parent is needed here (schema, sequence, snapshot,
        // configuration), so the manifest is enough: the layer blobs of a real design are
        // 40 MB and verifying them costs about two seconds on every open.
        if (!u2::LoadSessionRevisionSummary(handle.work_directory, parent_revision,
                                           &stored_revision, &ir_error)) {
                next_conflicts.push_back({{"kind", "ir-revision"}, {"reason", ir_error}});
                recovery = {{"kind", "rebuild"},
                            {"reason", "the stored IR revision could not be loaded"},
                            {"detail", ir_error},
                            {"damaged_revision", parent_revision}};
                parent_revision.clear();
            } else if (stored_revision.snapshot_id != snapshot.id ||
                       stored_revision.config_digest != config_digest) {
                next_conflicts.push_back(
                    {{"kind", "ir-revision"},
                     {"reason", "the stored revision belongs to another snapshot or configuration"}});
                recovery = {{"kind", "rebuild"},
                            {"reason", "the stored IR revision belongs to another snapshot"},
                            {"previous_revision", parent_revision}};
                parent_revision.clear();
            } else {
                // This exact revision was just loaded and validated, so the
                // publish can continue its chain without reading it again.
                parent_summary = {parent_revision, stored_revision.schema,
                                  stored_revision.sequence};
                parent_summary_known = true;
                parent_document = std::move(stored_revision);
                parent_document_known = true;
            }
        }

        // ---- component library ------------------------------------------------
        // The authored library file next to the project config is the source of
        // truth, its content digest is the library identity, and the store under
        // the work directory is an immutable mirror. A session that was locked to
        // a library must still match it, otherwise the open is refused instead of
        // silently relocking to different content.
        const std::string library_path = u2::ComponentLibraryPathFor(handle.project_config_path);
        std::error_code library_ec;
        const bool library_present = std::filesystem::exists(library_path, library_ec);
        if (library_present) {
            u2::ComponentLibrary library;
            std::string library_error;
            if (!u2::LoadComponentLibraryFile(library_path, &library, &library_error)) {
                return Refused("open", "the project component library is invalid: " + library_error,
                               ErrorCode::invalid_request);
            }
            if (present && !stored.component_library_digest.empty()) {
                std::string drift_error;
                if (!u2::ValidateLibraryLock(library, stored.component_library_version,
                                             stored.component_library_digest, &drift_error)) {
                    return Refused("open",
                                   "the project component library no longer matches the locked "
                                   "version: " + drift_error,
                                   ErrorCode::conflict);
                }
            }
            if (!u2::StoreComponentLibrary(handle.work_directory, library, &library_error)) {
                return Refused("open", "cannot store the component library: " + library_error,
                               ErrorCode::io_error);
            }
            std::vector<u2::ComponentInstance> instances;
            bool instances_present = false;
            if (!u2::LoadLibraryInstances(handle.work_directory, &instances, &instances_present,
                                          &library_error)) {
                return Refused("open", "the persisted component instances are invalid: " +
                                           library_error,
                               ErrorCode::io_error);
            }
            for (const auto& instance : instances) {
                std::string instance_error;
                if (!u2::ValidateComponentInstance(instance, library.locked, &instance_error)) {
                    return Refused("open",
                                   "a persisted component instance no longer matches the locked "
                                   "library: " + instance_error,
                                   ErrorCode::conflict);
                }
            }
            // A library instance may stand for a design object. That reference is
            // resolved against the current design, so an instance cannot point at
            // an object that is not there any more.
            std::set<std::string> design_objects;
            for (const char* table : {"ports", "nets", "instances", "cells"}) {
                for (const auto& entry : graph.value(table, nlohmann::json::array())) {
                    if (!entry.is_object()) continue;
                    const std::string id = entry.value("id", std::string{});
                    if (!id.empty()) design_objects.insert(id);
                }
            }
            for (const auto& instance : instances) {
                if (instance.object_id.empty()) continue;
                if (design_objects.count(instance.object_id) == 0) {
                    return Refused("open",
                                   "a persisted component instance names design object '" +
                                       instance.object_id +
                                       "', which is not part of the current design",
                                   ErrorCode::conflict);
                }
            }
            // Session fragments are revalidated against the locked library, so a
            // hand-edited collection cannot outlive a library change.
            std::vector<u2::ComponentFragment> fragments;
            bool fragments_present = false;
            if (!u2::LoadLibraryFragments(handle.work_directory, &fragments, &fragments_present,
                                          &library_error)) {
                return Refused("open", "the session component fragments are invalid: " +
                                           library_error,
                               ErrorCode::io_error);
            }
            for (const auto& fragment : fragments) {
                std::string fragment_error;
                if (!u2::ValidateFragmentProvenance(fragment, library.locked, &fragment_error)) {
                    return Refused("open",
                                   "a session component fragment no longer matches the locked "
                                   "library: " + fragment_error,
                                   ErrorCode::conflict);
                }
            }
            library_fragment_count = fragments.size();
            library_id = library.library_id;
            library_version = library.library_version;
            library_digest = library.digest;
            library_instance_count = instances.size();
        } else if (present && !stored.component_library_digest.empty()) {
            return Refused("open",
                           "the session was locked to a component library that the project no "
                           "longer provides",
                           ErrorCode::conflict);
        }
    }


    // A reopen that would publish exactly the layers the parent already holds records no
    // new revision: the six layers are content addressed, so "the same layers" means "the
    // same blobs", and the store has them. Publishing anyway meant rebuilding the whole
    // bundle and re-encoding 41.8 MB only to name bytes that were already there -- 1.7 s of
    // a 2.4 s reopen. The conditions are exactly the ones under which nothing can differ:
    // the parent describes this snapshot and configuration, the restored draft carries no
    // operations, and no recovery or migration is in play.
    const bool reuse_parent_revision =
        parent_document_known && parent_revision.size() == 64 && !restored_from_store &&
        recovery.is_null() && parent_document.snapshot_id == snapshot.id &&
        parent_document.config_digest == config_digest;
    LayeredPublish published;
    if (reuse_parent_revision) {
        published.ok = true;
        published.state.revision_id = parent_document.revision_id;
        published.state.sequence = parent_document.sequence;
        published.state.schema = parent_document.schema;
        published.state.semantic_digest = parent_document.semantic_digest;
        published.state.layout_digest = parent_document.layout_digest;
    } else
    published =
        PublishLayeredIr(handle.work_directory, snapshot.id, config_digest, snapshot.language,
                         frontend.source_ir, frontend.semantic_ir, frontend.netlist_json,
                         next_draft, next_layout, parent_revision, "open", library_digest, recovery,
                         parent_summary_known && parent_revision == parent_summary.revision_id
                             ? &parent_summary
                             : nullptr,
                         &behavior_cache, nullptr, &relation_cache);
    if (!published.ok) {
        return Refused("open", "cannot publish the layered IR revision: " + published.error,
                       ErrorCode::io_error);
    }
    if (published.parent_dropped) {
        next_conflicts.push_back(
            {{"kind", "ir-parent"},
             {"reason", "the previous IR revision was missing; a new chain was started"}});
    }

    nlohmann::json state_payload;
    // When no draft was restored -- no store, or a store written against another graph version --
    // the draft starts from the graph the sources just elaborated to. Without this the session
    // would publish a revision while its own draft still held an empty (or older) graph, and every
    // later edit would be planned against the wrong design.
    if (next_draft.graph.is_null() || !next_draft.graph.is_object() || next_draft.graph.empty())
        InitDraft(&next_draft, graph);

    RevisionToken published_revision;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->sessions.find(handle.id);
        if (found == impl_->sessions.end()) return Refused("open", "session closed while project was opening", ErrorCode::conflict);
        if (found->second.open_epoch != epoch || (cancel && cancel->IsCancelled()))
            return Refused("open", "open result became stale before publication", ErrorCode::stale_revision);
        // ---- authoritative commit ------------------------------------------
        // The session document is the single pointer to everything the runtime
        // is about to publish: the frozen snapshot, the draft inputs and the IR
        // revision. It is written before any runtime field changes, so a failure
        // here leaves the published state byte for byte as it was and the open
        // reports an error instead of publishing a state nobody persisted.
        StoredSession next_session;
        next_session.config_path = handle.project_config_path;
        next_session.snapshot_id = snapshot.id;
        next_session.base_version = graph.value("version", "");
        next_session.draft_id = DraftId(next_draft);
        next_session.ir_revision_id = published.state.revision_id;
        next_session.revision = next_draft.revision;
        next_session.op_seq = next_draft.op_seq;
        next_session.ops = next_draft.ops;
        next_session.redo = next_draft.redo;
        next_session.conflicts = next_conflicts;
        next_session.last_commit = next_last_commit;
        next_session.layout = next_layout;
        next_session.component_library_id = library_id;
        next_session.component_library_version = library_version;
        next_session.component_library_digest = library_digest;
        std::string persist_error;
        if (!SaveStoredSession(handle.work_directory, next_session, &persist_error)) {
            // A corrupt previous document also lands here: SaveStoredSession
            // refuses to overwrite it, so it is reported rather than rebuilt.
            return Refused("open", "cannot publish the session document: " + persist_error,
                           ErrorCode::io_error);
        }

        // ---- adopt the committed state -------------------------------------
        found->second.snapshot = std::move(snapshot);
        found->second.netlist_json = std::move(frontend.netlist_json);
        found->second.netlist_document = std::move(published.netlist_document);
        found->second.base_graph = std::move(graph);
        found->second.draft = std::move(next_draft);
        found->second.layout = std::move(next_layout);
        found->second.last_commit = std::move(next_last_commit);
        found->second.restored_from_store = restored_from_store;
        found->second.replay_conflicts = std::move(next_conflicts);
        found->second.source_ir = std::move(frontend.source_ir);
        found->second.semantic_ir = std::move(frontend.semantic_ir);
        found->second.config_digest = config_digest;
        found->second.ir_revision_id = published.state.revision_id;
        found->second.ir_sequence = published.state.sequence;
        found->second.ir_schema = published.state.schema;
        found->second.ir_semantic_digest = published.state.semantic_digest;
        found->second.ir_layout_digest = published.state.layout_digest;
        // The publish above built the behavioural model of these artifacts; keep it so
        // the first edit of the session does not rebuild it from the AST.
        found->second.behavior_cache = std::move(behavior_cache);
        found->second.relation_cache = std::move(relation_cache);
        found->second.component_library_id = library_id;
        found->second.component_library_version = library_version;
        found->second.component_library_digest = library_digest;
        found->second.component_instance_count = library_instance_count;
        found->second.component_fragment_count = library_fragment_count;
        {
            std::vector<u2::ComponentInstance> bound;
            std::string bindings_error;
            if (u2::LoadLibraryInstances(handle.work_directory, &bound, nullptr, &bindings_error)) {
                const auto bindings = u2::ObjectInstanceBindings(bound);
                nlohmann::json index = nlohmann::json::object();
                for (const auto& entry : bindings) index[entry.first] = entry.second;
                found->second.component_object_bindings = std::move(index);
            }
        }
        found->second.artifact_directory = artifact_directory;
        found->second.frontend_artifacts = {
            {"source_ir_schema", "sigflow.source-ir/1"},
            {"source_ir_sha256", source_ir_hash},
            {"source_ir_path", (artifact_directory / "snapshot" / "source-ir.json").generic_string()},
            {"semantic_ir_schema", "sigflow.semantic-ir/1"},
            {"semantic_ir_sha256", semantic_ir_hash},
            {"semantic_ir_path", (artifact_directory / "snapshot" / "semantic-ir.json").generic_string()},
            {"diagnostic_count", frontend.diagnostics.size()}};
        found->second.opened = true;
        found->second.graph_stale = false;
        {
            std::error_code vec;
            const std::filesystem::path versions_root = std::filesystem::path(handle.work_directory) / "versions";
            bool has_versions = false;
            if (std::filesystem::exists(versions_root, vec)) {
                for (const auto& entry : std::filesystem::directory_iterator(versions_root, vec)) {
                    if (entry.is_directory()) { has_versions = true; break; }
                }
            }
            if (!has_versions) {
                const auto& snapRef = found->second.snapshot;
                const std::string ver_id = "v0_" + snapRef.id.substr(0, 8);
                const std::filesystem::path ver_dir = versions_root / ver_id;
                std::filesystem::create_directories(ver_dir / "files", vec);
                nlohmann::json fnames = nlohmann::json::array();
                nlohmann::json digests = nlohmann::json::object();
                for (const auto& sf : snapRef.files) {
                    fnames.push_back(sf.path);
                    digests[sf.path] = sf.sha256;
                    const std::filesystem::path dst = ver_dir / "files" / sf.path;
                    std::filesystem::create_directories(dst.parent_path(), vec);
                    std::ofstream vout(dst, std::ios::binary | std::ios::trunc);
                    if (vout) vout << sf.contents;
                }
                std::ofstream mout(ver_dir / "manifest.json", std::ios::binary | std::ios::trunc);
                if (mout) {
                    mout << nlohmann::json({{"id", ver_id}, {"seq", 0}, {"kind", "baseline"},
                                            {"files", fnames}, {"digests", digests},
                                            {"draft_revision", 0}}).dump(2);
                }
            }
        }
        // CURRENT.json is a derived cache for external tools and is never a
        // pointer the engine trusts; it is written after the commit and a failure
        // is recorded rather than reported as a broken publication.
        const nlohmann::json current = {{"schema", "sigflow.sgraph-cpp-current/1"},
            {"snapshot_id", found->second.snapshot.id},
            {"graph_version", found->second.base_graph.value("version", "")},
            // The directory the artifacts actually live in, which is a reused one when
            // this open found the same snapshot already on disk.
            {"generation", artifact_directory.filename().string()},
            {"ir_revision_id", found->second.ir_revision_id},
            {"config_digest", config_digest}};
        if (!WriteArtifact(engine_work / "CURRENT.json", current.dump(2), &error)) {
            found->second.replay_conflicts.push_back({{"kind", "artifact"}, {"reason", error}});
        }
        state_payload = SessionState(found->second);
        published_revision.snapshot_id = found->second.snapshot.id;
        published_revision.draft_revision = found->second.draft.revision;
    }
    auto result = Success("open", std::move(state_payload));
    result.revision = std::move(published_revision);
    return result;
}

OperationResult GraphEditEngine::State(const SessionHandle& handle,
                                      bool include_projection) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end()) return Refused("state", "unknown graph-edit session");
    if (!HandleMatches(found->second, handle)) return Refused("state", "session handle does not match its owner");
    if (!found->second.opened) return Refused("state", "session has not opened a project");
    auto result = Success("state", SessionState(found->second, include_projection));
    result.revision.snapshot_id = found->second.snapshot.id;
    result.revision.draft_revision = found->second.draft.revision;
    return result;
}

OperationResult GraphEditEngine::ReferenceInstance(const SessionHandle& handle,
                                                    const std::string& instance_id,
                                                    const RevisionToken& expected) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("reference-instance", "session is not open");
    if (!HandleMatches(found->second, handle))
        return Refused("reference-instance", "session handle does not match its owner");
    if (found->second.graph_stale || expected.snapshot_id.empty() ||
        !RevisionMatches(found->second, expected))
        return Refused("reference-instance", "stale graph or revision", ErrorCode::stale_revision);
    const auto* instance = FindObject(found->second.draft.graph, "instances", instance_id);
    if (!instance) return Refused("reference-instance", "instance does not exist");
    if (found->second.ir_revision_id.empty())
        return Refused("reference-instance", "the session has no published IR revision",
                       ErrorCode::stale_revision);
    // The reference is issued through the stored revision, so it can only name
    // an object that revision actually contains.
    ObjectRef ref;
    std::string ref_error;
    if (!u2::IssueSessionReference(found->second.handle.work_directory,
                                   found->second.ir_revision_id, "instance", instance_id,
                                   instance->value("parent", std::string{}),
                                   sigflow::sync::Sha256Hex(instance->dump()), &ref, &ref_error)) {
        return Refused("reference-instance", ref_error, ErrorCode::stale_revision);
    }
    auto result = Success("reference-instance", {{"object_ref", ref}});
    result.revision.snapshot_id = ref.snapshot_id;
    result.revision.draft_revision = ref.revision;
    return result;
}

OperationResult GraphEditEngine::QueryGraphUseSites(const SessionHandle& handle,
                                                     const nlohmann::json& request,
                                                     const RevisionToken& expected) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("query-use-sites", "session is not open");
    const auto& session = found->second;
    if (!HandleMatches(session, handle))
        return Refused("query-use-sites", "session handle does not match its owner");
    if (session.graph_stale || expected.snapshot_id.empty() || !RevisionMatches(session, expected) ||
        session.ir_revision_id.empty())
        return Refused("query-use-sites", "stale graph or revision", ErrorCode::stale_revision);
    if (!request.is_object()) return Refused("query-use-sites", "query must be an object");
    u2::GraphUseSiteQuery query;
    try {
        query.revision_id = session.ir_revision_id;
        query.snapshot_id = session.snapshot.id;
        query.config_digest = session.config_digest;
        query.definition_id = request.value("definition_id", std::string{});
        query.net_id = request.value("net_id", std::string{});
        query.connection_id = request.value("connection_id", std::string{});
        query.bit_index = request.value("bit_index", std::int64_t{-1});
    } catch (const std::exception& exception) {
        return Refused("query-use-sites", std::string("malformed query: ") + exception.what());
    }
    const auto resolved = u2::ResolveGraphUseSites(handle.work_directory, query);
    if (resolved.status == "stale") return Refused("query-use-sites", resolved.reason, ErrorCode::stale_revision);
    if (resolved.status == "error") return Refused("query-use-sites", resolved.reason, ErrorCode::io_error);
    auto result = Success("query-use-sites", {{"status", resolved.status}, {"reason", resolved.reason},
                                               {"evidence", "graph-connectivity"},
                                               {"source_write_authorized", false},
                                               {"candidates", resolved.candidates}});
    result.revision = expected;
    return result;
}

OperationResult GraphEditEngine::QuerySourceLocations(const SessionHandle& handle,
                                                       const std::string& definition_id,
                                                       const std::string& object_id,
                                                       const RevisionToken& expected) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("query-source-locations", "session is not open");
    const auto& session = found->second;
    if (!HandleMatches(session, handle))
        return Refused("query-source-locations", "session handle does not match its owner");
    if (session.graph_stale || expected.snapshot_id.empty() || !RevisionMatches(session, expected))
        return Refused("query-source-locations", "stale graph or revision", ErrorCode::stale_revision);
    if (definition_id.empty() || object_id.empty())
        return Refused("query-source-locations", "definition_id and object_id are required");
    const auto& graph = session.draft.graph;
    const auto* definition = FindObject(graph, "defs", definition_id);
    if (!definition) return Refused("query-source-locations", "definition does not exist");
    bool scoped = object_id == definition_id;
    for (const char* table : {"instances", "cells", "nets"}) {
        const auto* object = FindObject(graph, table, object_id);
        if (object && object->value("parent", std::string{}) == definition_id) scoped = true;
    }
    for (const auto& port_id : definition->value("ports", nlohmann::json::array()))
        if (port_id.is_string() && port_id.get<std::string>() == object_id) scoped = true;
    if (!scoped) return Refused("query-source-locations", "object is not in the requested definition");
    nlohmann::json candidates = nlohmann::json::array();
    std::set<std::string> seen;
    for (const auto& relation : graph.value("relations", nlohmann::json::array())) {
        if (!relation.is_object() || relation.value("obj", std::string{}) != object_id ||
            relation.value("config", std::string{}) != graph.value("version", std::string{})) continue;
        const auto origin = relation.value("origin", nlohmann::json::object());
        if (!origin.is_object() || origin.value("kind", std::string("unknown")) == "unknown") continue;
        nlohmann::json locations = origin.value("candidates", nlohmann::json::array());
        if (!locations.is_array() || locations.empty()) locations = nlohmann::json::array({origin});
        for (const auto& location : locations) {
            if (!location.is_object() || location.value("file", std::string{}).empty()) continue;
            const std::string key = location.dump();
            if (!seen.insert(key).second) continue;
            candidates.push_back({{"location", location}, {"evidence", relation.value("evidence", std::string{})},
                                  {"precision", "located"}});
        }
    }
    const bool draft_changed = !session.draft.ops.empty();
    const std::string status = draft_changed ? "stale" : candidates.empty() ? "unknown" :
                               candidates.size() == 1 ? "located" : "multiple";
    auto result = Success("query-source-locations", {{"status", status}, {"candidates", candidates},
                                                       {"source_write_authorized", false},
                                                       {"reason", draft_changed ?
                                                        "locations refer to the pre-edit graph and require revalidation" :
                                                        "source locations are not proof of an exact editable mapping"}});
    result.revision = expected;
    return result;
}

OperationResult GraphEditEngine::Apply(const SessionHandle& handle, const nlohmann::json& edit,
                                       const RevisionToken& expected, CancellationToken* cancel) {
    if (cancel && cancel->IsCancelled()) return Refused("apply", "operation was cancelled", ErrorCode::conflict);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened) return Refused("apply", "session is not open");
    if (!HandleMatches(found->second, handle)) return Refused("apply", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected)) return Refused("apply", "stale snapshot or draft revision", ErrorCode::stale_revision);
    // Object references are currently supported for direct instance deletion.
    // Reject other uses explicitly until every operation has its own target and
    // scope adapter; validating a reference unrelated to the edit is unsafe.
    if (edit.is_object() && edit.contains("object_ref")) {
        if (found->second.graph_stale)
            return Refused("apply", "stale graph cannot authorize an object reference", ErrorCode::stale_revision);
        try {
            const auto ref = edit.at("object_ref").get<ObjectRef>();
            if (edit.value("kind", std::string{}) != "delete_instance" || ref.kind != "instance")
                return Refused("apply", "object reference is unsupported for this operation", ErrorCode::unsupported);
            const auto args = edit.value("args", nlohmann::json::object());
            if (!args.is_object() || args.value("instance", std::string{}) != ref.stable_id)
                return Refused("apply", "object reference does not identify the edit target", ErrorCode::invalid_request);
            const auto* target = FindObject(found->second.draft.graph, "instances", ref.stable_id);
            if (!target) return Refused("apply", "stale object reference: instance no longer exists", ErrorCode::stale_revision);
            if (target->value("parent", std::string{}) != ref.definition_id)
                return Refused("apply", "object reference definition does not own the target", ErrorCode::stale_revision);
            if (!ref.instance_path.empty() || !ref.specialization_id.empty() || !ref.bit_range.is_null())
                return Refused("apply", "instance-scoped or bit-scoped deletion is not yet supported", ErrorCode::unsupported);
            std::string ref_error;
            // The reference is revalidated against the revision that is current
            // now: a reference issued before an edit no longer names this state.
            if (!u2::ValidateSessionReference(found->second.handle.work_directory,
                                              found->second.ir_revision_id, ref, &ref_error))
                return Refused("apply", ref_error, ErrorCode::stale_revision);
            const auto old_digest = sigflow::sync::Sha256Hex(target->dump());
            if (ref.expected_old_value_digest != old_digest)
                return Refused("apply",
                               "stale object reference: the object changed since the reference was issued",
                               ErrorCode::stale_revision);
        } catch (const std::exception& exception) {
            return Refused("apply", std::string("invalid object reference: ") + exception.what(), ErrorCode::invalid_request);
        }
    }
    std::string error;
    bool applied = false;
    // The draft is moved into the staging slot, not copied: its graph is the largest value
    // in the session and copying it cost about 120 ms on every edit. The small
    // bookkeeping below is what a failed publish needs to put the session back exactly as
    // it was -- the graph itself is restored from the snapshot the old draft pointed at.
    auto& session = found->second;
    DraftModel next_draft = std::move(session.draft);
    const nlohmann::json previous_ops = next_draft.ops;
    const nlohmann::json previous_redo = next_draft.redo;
    const nlohmann::json previous_issues = next_draft.issues;
    const auto previous_history = next_draft.history;
    const auto previous_redo_history = next_draft.redo_history;
    const auto previous_snapshot = next_draft.graph_snapshot;
    const std::uint64_t previous_revision = next_draft.revision;
    const std::uint64_t previous_op_seq = next_draft.op_seq;
    const auto restore_draft = [&session, &previous_ops, &previous_redo, &previous_issues,
                                &previous_history, &previous_redo_history, &previous_snapshot,
                                previous_revision, previous_op_seq] {
        DraftModel restored;
        restored.base_graph = session.base_graph;
        // The pre-edit geometry comes back from the snapshot the edit started from; a
        // session whose very first edit failed falls back to the frozen base graph.
        restored.graph_snapshot = previous_snapshot;
        restored.ops = previous_ops;
        restored.redo = previous_redo;
        restored.issues = previous_issues;
        restored.history = previous_history;
        restored.redo_history = previous_redo_history;
        restored.revision = previous_revision;
        restored.op_seq = previous_op_seq;
        // The graph itself is rebuilt from the operations that were just put back, which is
        // exactly the state the session had: the draft no longer keeps a copy of it, so
        // there is nothing to hand back here.
        restored.graph = session.base_graph;
        if (!RewindDraft(&restored, restored.history.size(), nullptr))
            restored.graph = session.base_graph;  // best effort: the base is still consistent
        session.draft = std::move(restored);
    };
    try {
        if (edit.is_object() && edit.value("kind", "") == "composite")
            applied = ApplyComposite(&next_draft, edit.value("intents", nlohmann::json::array()), &error);
        else
            applied = ApplyIntent(&next_draft, edit, &error);
    } catch (const std::exception& exception) {
        restore_draft();
        return Refused("apply", std::string("invalid edit request: ") + exception.what(), ErrorCode::invalid_request);
    }
    if (!applied) {
        const ErrorCode code = error.find("stale") != std::string::npos ? ErrorCode::stale_revision :
            error.find("unsupported") != std::string::npos || error.find("refused") != std::string::npos ? ErrorCode::unsupported : ErrorCode::conflict;
        restore_draft();
        return Refused("apply", error, code);
    }
    auto next_layout = ComputeLayout(next_draft.graph, session.layout);
    if (!CommitDraft(&session, std::move(next_draft), std::move(next_layout), "apply", &error)) {
        // The publish did not land: put the session back so no edit exists that the store
        // never received.
        restore_draft();
        return Refused("apply", error, ErrorCode::io_error);
    }
    auto result = Success("apply", SessionState(session));
    result.revision.snapshot_id = found->second.snapshot.id;
    result.revision.draft_revision = found->second.draft.revision;
    return result;
}

OperationResult GraphEditEngine::Undo(const SessionHandle& handle, const RevisionToken& expected) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened) return Refused("undo", "session is not open");
    if (!HandleMatches(found->second, handle)) return Refused("undo", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected)) return Refused("undo", "stale snapshot or draft revision", ErrorCode::stale_revision);
    DraftModel next_draft = found->second.draft;
    std::string error;
    if (!UndoDraft(&next_draft, &error)) return Refused("undo", error, ErrorCode::conflict);
    auto next_layout = ComputeLayout(next_draft.graph, found->second.layout);
    if (!CommitDraft(&found->second, std::move(next_draft), std::move(next_layout), "undo", &error))
        return Refused("undo", error, ErrorCode::io_error);
    auto result = Success("undo", SessionState(found->second));
    result.revision.snapshot_id = found->second.snapshot.id; result.revision.draft_revision = found->second.draft.revision;
    return result;
}

OperationResult GraphEditEngine::Redo(const SessionHandle& handle, const RevisionToken& expected) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened) return Refused("redo", "session is not open");
    if (!HandleMatches(found->second, handle)) return Refused("redo", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected)) return Refused("redo", "stale snapshot or draft revision", ErrorCode::stale_revision);
    DraftModel next_draft = found->second.draft;
    std::string error;
    if (!RedoDraft(&next_draft, &error)) return Refused("redo", error, ErrorCode::conflict);
    auto next_layout = ComputeLayout(next_draft.graph, found->second.layout);
    if (!CommitDraft(&found->second, std::move(next_draft), std::move(next_layout), "redo", &error))
        return Refused("redo", error, ErrorCode::io_error);
    auto result = Success("redo", SessionState(found->second));
    result.revision.snapshot_id = found->second.snapshot.id; result.revision.draft_revision = found->second.draft.revision;
    return result;
}

OperationResult GraphEditEngine::Discard(const SessionHandle& handle, const RevisionToken& expected) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened) return Refused("discard", "session is not open");
    if (!HandleMatches(found->second, handle)) return Refused("discard", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected)) return Refused("discard", "stale snapshot or draft revision", ErrorCode::stale_revision);
    DraftModel next_draft = found->second.draft;
    DiscardDraft(&next_draft);
    auto next_layout = ComputeLayout(next_draft.graph, found->second.layout);
    std::string error;
    if (!CommitDraft(&found->second, std::move(next_draft), std::move(next_layout), "discard", &error))
        return Refused("discard", error, ErrorCode::io_error);
    auto result = Success("discard", SessionState(found->second));
    result.revision.snapshot_id = found->second.snapshot.id;
    result.revision.draft_revision = found->second.draft.revision;
    return result;
}

OperationResult GraphEditEngine::MoveNode(const SessionHandle& handle,
                                          const std::string& definition_id,
                                          const std::string& node_id, double x, double y,
                                          const RevisionToken& expected) {
    if (!std::isfinite(x) || !std::isfinite(y)) return Refused("move-layout", "layout coordinates must be finite");
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened) return Refused("move-layout", "session is not open");
    if (!HandleMatches(found->second, handle)) return Refused("move-layout", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected)) return Refused("move-layout", "stale snapshot or draft revision", ErrorCode::stale_revision);
    auto next_layout = found->second.layout;
    std::string error;
    if (!sigflow::graph_edit::MoveLayoutNode(&next_layout, definition_id, node_id, x, y, &error))
        return Refused("move-layout", error, ErrorCode::invalid_request);
    // A layout-only change still publishes a revision: the view layer is part of
    // the authoritative state, and its semantic digest must stay put.
    if (!CommitDraft(&found->second, found->second.draft, std::move(next_layout), "move-layout",
                     &error))
        return Refused("move-layout", error, ErrorCode::io_error);
    auto result = Success("move-layout", SessionState(found->second));
    result.revision.snapshot_id = found->second.snapshot.id;
    result.revision.draft_revision = found->second.draft.revision;
    return result;
}

// A name-based fingerprint of what a graph MEANS, for comparing two elaborations of the same
// design. Object ids in the graph are derived from content, so renaming a port changes the
// port's id, every connection id and every byte offset recorded in `origin`; comparing the
// documents byte for byte would call a correct rename a failure. What must survive a rename is
// the structure: which module owns which ports (by name, direction and width), which instances
// exist, which nets there are, and what each pin is connected to.
nlohmann::json SemanticFingerprint(const nlohmann::json& graph, const std::string& rename_module,
                                   const std::string& rename_from, const std::string& rename_to) {
    // A rename is mapped back before anything is compared, so both sides speak the old name.
    const auto mapped = [&](const std::string& module, const std::string& name) {
        if (rename_module.empty() || rename_from.empty() || module != rename_module) return name;
        return name == rename_from ? rename_to : name;
    };
    const auto table = [&graph](const char* name) {
        static const nlohmann::json empty = nlohmann::json::array();
        const auto found = graph.find(name);
        return found != graph.end() && found->is_array() ? *found : empty;
    };
    std::map<std::string, nlohmann::json> by_name;
    for (const auto& entry : table("ports")) {
        if (!entry.is_object()) continue;
        by_name[entry.value("id", std::string{})] = entry;
    }
    const auto name_of = [&by_name](const std::string& id, const char* field) {
        const auto found = by_name.find(id);
        if (found == by_name.end()) return std::string{};
        return found->second.value(field, std::string{});
    };
    std::map<std::string, nlohmann::json> defs_by_id;
    for (const auto& entry : table("defs"))
        if (entry.is_object()) defs_by_id[entry.value("id", std::string{})] = entry;
    std::map<std::string, nlohmann::json> objects;
    for (const char* kind : {"ports", "instances", "cells", "nets"})
        for (const auto& entry : table(kind))
            if (entry.is_object()) objects[kind + std::string(":") + entry.value("id", std::string{})] = entry;

    nlohmann::json modules = nlohmann::json::array();
    for (const auto& [id, definition] : defs_by_id) {
        const std::string source_name = u2::SourceModuleName(definition.value("name", std::string{}));
        nlohmann::json ports = nlohmann::json::array();
        for (const auto& port_id : definition.value("ports", nlohmann::json::array())) {
            if (!port_id.is_string()) continue;
            const auto found = by_name.find(port_id.get<std::string>());
            if (found == by_name.end()) continue;
            ports.push_back({{"name", mapped(source_name, found->second.value("name", std::string{}))},
                             {"direction", found->second.value("direction", std::string{})},
                             {"width", found->second.value("width", 0)}});
        }
        nlohmann::json instances = nlohmann::json::array();
        for (const auto& instance_id : definition.value("instances", nlohmann::json::array())) {
            if (!instance_id.is_string()) continue;
            const auto found = objects.find("instances:" + instance_id.get<std::string>());
            if (found == objects.end()) continue;
            instances.push_back(
                {{"name", found->second.value("name", std::string{})},
                 {"module", u2::SourceModuleName(found->second.value("module_ref", std::string{}))},
                 {"params", found->second.value("params", nlohmann::json::object())}});
        }
        nlohmann::json nets = nlohmann::json::array();
        for (const auto& net : table("nets")) {
            if (!net.is_object() || net.value("parent", std::string{}) != id) continue;
            nets.push_back({{"name", mapped(source_name, net.value("name", std::string{}))},
                            {"width", net.value("width", 0)}});
        }
        modules.push_back({{"module", source_name}, {"ports", ports}, {"instances", instances},
                           {"nets", nets}});
    }
    std::sort(modules.begin(), modules.end(), [](const nlohmann::json& left, const nlohmann::json& right) {
        return left.value("module", std::string{}) < right.value("module", std::string{});
    });

    // Connectivity by NAME: owner name, pin and the nets it reaches.
    nlohmann::json connectivity = nlohmann::json::array();
    for (const auto& connection : table("connections")) {
        if (!connection.is_object()) continue;
        const std::string parent = connection.value("parent", std::string{});
        const auto definition = defs_by_id.find(parent);
        const std::string module = definition == defs_by_id.end()
                                       ? std::string{}
                                       : u2::SourceModuleName(definition->second.value("name", std::string{}));
        nlohmann::json nets = nlohmann::json::array();
        for (const auto& net_id : connection.value("net_ids", nlohmann::json::array())) {
            if (!net_id.is_string()) continue;
            const auto found = objects.find("nets:" + net_id.get<std::string>());
            if (found != objects.end())
                nets.push_back(mapped(module, found->second.value("name", std::string{})));
        }
        // A connection records one net id per bit, so the same net repeats. What matters for
        // equivalence is which nets the pin reaches, not how many bits share one -- otherwise a
        // width change would look like a connectivity change.
        std::sort(nets.begin(), nets.end());
        nets.erase(std::unique(nets.begin(), nets.end()), nets.end());
        const std::string owner = connection.value("owner", std::string{});
        std::string owner_name = name_of(owner, "name");
        // A pin name belongs to the module the pin is ON: for an instance binding that is the
        // instantiated module, not the one it sits in. The rename therefore has to be mapped
        // against the owner's module, or a renamed pin looks like a changed connection.
        std::string owner_module = module;
        for (const char* kind : {"instances", "cells"}) {
            const auto found = objects.find(kind + std::string(":") + owner);
            if (found == objects.end()) continue;
            if (owner_name.empty()) owner_name = found->second.value("name", std::string{});
            if (std::string(kind) == "instances")
                owner_module = u2::SourceModuleName(found->second.value("module_ref", std::string{}));
            break;
        }
        // The number of bits that reaches the pin is part of the meaning: a connection that used to
        // carry eight and now carries sixteen into an eight-bit pin has been truncated, and nothing
        // else in this fingerprint would notice.
        const int carried_bits =
            static_cast<int>(connection.value("bits", nlohmann::json::array()).size());
        connectivity.push_back({{"module", module},
                                {"owner", mapped(module, owner_name)},
                                {"pin", mapped(owner_module, connection.value("pin", std::string{}))},
                                {"bits", carried_bits},
                                {"direction", connection.value("direction", std::string{})},
                                {"nets", nets}});
    }
    std::sort(connectivity.begin(), connectivity.end(),
              [](const nlohmann::json& left, const nlohmann::json& right) {
                  return left.dump() < right.dump();
              });
    return {{"modules", modules}, {"connectivity", connectivity}};
}

// What the graph should look like once the edit lands.
//
// Verification compares the re-elaborated graph with this. It is a prediction, so it states the
// consequences of the edit that the edit does NOT touch directly:
//   * a rename changes the name, the connection's pin and the use sites (the graph operation
//     does exactly that);
//   * a width change also changes the WIDTH OF THE PORT'S OWN NET, because the elaborator derives
//     that net from the port -- but only when the net belongs to this port alone. A shared net
//     keeps its width here, and a rebuild that changes it will then show up as a difference
//     instead of being silently accepted.
nlohmann::json PredictExpectedGraph(const nlohmann::json& graph, const std::string& kind,
                                    const std::string& module, const std::string& port,
                                    const std::string& new_name, int width,
                                    const std::string& direction, const std::string& signal,
                                    const std::string& instance, std::string* error) {
    // Signedness changes no port, net or connection: the honest expectation is "nothing moved",
    // and a rebuild that does move something means the keyword edit touched more than a keyword.
    // This has to be answered before the graph-operation probe, because there is no operation
    // for it -- a rename would be attempted and refused.
    if (kind == "port_signed" || kind == "port_datatype") return graph;

    // A reconnect has no graph-side operation to apply: it edits one connection's reach, so the
    // prediction is made directly on a copy of the graph.
    if (kind == "port_reconnect") {
        nlohmann::json reconnect_graph = graph;

        // A reconnect changes exactly one connection's reach: the instance pin now reaches the
        // target net and its expression reads the new name. Ports, instances and nets are
        // untouched, which is what makes "nothing else changed" a real assertion here.
        std::string module_id;
        for (const auto& definition : reconnect_graph.value("defs", nlohmann::json::array()))
            if (definition.is_object() &&
                (u2::SourceModuleName(definition.value("name", std::string{})) == module ||
                 definition.value("name", std::string{}) == module))
                module_id = definition.value("id", std::string{});
        // The signal the port is re-pointed at belongs to the module that HOLDS the instance,
        // not to the module that declares the port.
        std::string target_net;
        for (const auto& net : reconnect_graph.value("nets", nlohmann::json::array())) {
            if (!net.is_object()) continue;
            if (net.value("name", std::string{}) != signal) continue;
            if (net.value("parent", std::string{}) == module_id) target_net = net.value("id", std::string{});
        }
        for (const auto& net : reconnect_graph.value("nets", nlohmann::json::array())) {
            if (!net.is_object()) continue;
            if (net.value("name", std::string{}) != signal) continue;
            if (net.value("parent", std::string{}) != module_id) target_net = net.value("id", std::string{});
        }
        for (const auto& definition : reconnect_graph.value("defs", nlohmann::json::array())) {
            if (!definition.is_object()) continue;
            for (const auto& instance_id : definition.value("instances", nlohmann::json::array())) {
                if (!instance_id.is_string()) continue;
                std::string instance_ref;
                for (const auto& instance : reconnect_graph.value("instances", nlohmann::json::array()))
                    if (instance.is_object() &&
                        instance.value("id", std::string{}) == instance_id.get<std::string>())
                        instance_ref = instance.value("module_ref", std::string{});
                if (u2::SourceModuleName(instance_ref) != module) continue;
                if (!instance.empty()) {
                    std::string this_name;
                    for (const auto& entry : reconnect_graph.value("instances", nlohmann::json::array()))
                        if (entry.is_object() &&
                            entry.value("id", std::string{}) == instance_id.get<std::string>())
                            this_name = entry.value("name", std::string{});
                    if (this_name != instance) continue;
                }
                for (auto& connection : reconnect_graph["connections"]) {
                    if (!connection.is_object()) continue;
                    if (connection.value("owner", std::string{}) != instance_id.get<std::string>()) continue;
                    if (connection.value("pin", std::string{}) != port) continue;
                    connection["expr"] = signal;
                    if (!target_net.empty()) {
                        nlohmann::json bits = nlohmann::json::array();
                        const int width = connection.value("bits", nlohmann::json::array()).size();
                        for (int bit = 0; bit < (width > 0 ? width : 1); ++bit)
                            bits.push_back(target_net);
                        connection["net_ids"] = bits;
                    }
                }
            }
        }
        return reconnect_graph;
        return reconnect_graph;
    }
    DraftModel probe;
    InitDraft(&probe, graph);
    std::string local_error;
    const nlohmann::json graph_op =
        kind == "port_width"
            ? nlohmann::json{{"kind", "set_port"},
                             {"args", {{"module", module}, {"name", port},
                                       {"width", std::to_string(width)}}}}
        : kind == "port_direction"
            ? nlohmann::json{{"kind", "set_port"},
                             {"args", {{"module", module}, {"name", port},
                                       {"direction", direction}}}}
            : nlohmann::json{{"kind", "rename_port"},
                             {"args", {{"module", module}, {"from", port}, {"to", new_name}}}};
    if (!ApplyIntent(&probe, graph_op, &local_error)) {
        if (error) *error = local_error;
        return nullptr;
    }
    nlohmann::json predicted = probe.graph;
    if (kind != "port_width") return predicted;

    // The port's own net, when it is the port's alone, takes the new width.
    std::string port_id;
    for (const auto& definition : predicted.value("defs", nlohmann::json::array())) {
        if (!definition.is_object()) continue;
        if (u2::SourceModuleName(definition.value("name", std::string{})) != module &&
            definition.value("name", std::string{}) != module)
            continue;
        for (const auto& id : definition.value("ports", nlohmann::json::array())) {
            if (!id.is_string()) continue;
            for (const auto& entry : predicted.value("ports", nlohmann::json::array())) {
                if (!entry.is_object() || entry.value("id", std::string{}) != id.get<std::string>()) continue;
                if (entry.value("name", std::string{}) == port) port_id = id.get<std::string>();
            }
        }
    }
    if (port_id.empty()) return predicted;

    std::set<std::string> exclusive_nets;
    for (const auto& connection : predicted.value("connections", nlohmann::json::array())) {
        if (!connection.is_object()) continue;
        if (connection.value("owner", std::string{}) != port_id) continue;
        for (const auto& net : connection.value("net_ids", nlohmann::json::array())) {
            if (!net.is_string()) continue;
            const std::string net_id = net.get<std::string>();
            int users = 0;
            for (const auto& other : predicted.value("connections", nlohmann::json::array())) {
                if (!other.is_object()) continue;
                for (const auto& other_net : other.value("net_ids", nlohmann::json::array()))
                    if (other_net.is_string() && other_net.get<std::string>() == net_id) ++users;
            }
            if (users == 1) exclusive_nets.insert(net_id);
        }
    }
    // A port that nothing uses has no connection at all, yet the elaborator still names its net
    // after the port and derives its width from it. That naming convention is what makes the
    // prediction right for an unused port, so a net of this module carrying the port's name is
    // treated as the port's own.
    std::string module_id;
    for (const auto& definition : predicted.value("defs", nlohmann::json::array()))
        if (definition.is_object() &&
            (u2::SourceModuleName(definition.value("name", std::string{})) == module ||
             definition.value("name", std::string{}) == module))
            module_id = definition.value("id", std::string{});
    for (const auto& net : predicted.value("nets", nlohmann::json::array())) {
        if (!net.is_object()) continue;
        if (net.value("parent", std::string{}) != module_id) continue;
        if (net.value("name", std::string{}) != port) continue;
        exclusive_nets.insert(net.value("id", std::string{}));
    }
    // The port's own connection widens with it: that connection IS how the port reaches its net,
    // so it carries `width` bits afterwards. Leaving it at the old count would make the prediction
    // disagree with the rebuild that the feature exists to check.
    for (auto& connection : predicted["connections"]) {
        if (!connection.is_object()) continue;
        if (connection.value("owner", std::string{}) != port_id) continue;
        nlohmann::json bits = nlohmann::json::array();
        for (int bit = 0; bit < width; ++bit) bits.push_back(bit);
        connection["bits"] = bits;
    }
    if (predicted.contains("nets") && predicted["nets"].is_array()) {
        for (auto& net : predicted["nets"]) {
            if (!net.is_object()) continue;
            if (exclusive_nets.count(net.value("id", std::string{})) == 0) continue;
            net["width"] = width;
            if (net.contains("declared_range") && net["declared_range"].is_object()) {
                net["declared_range"]["width"] = width;
                net["declared_range"]["left"] = width - 1;
                net["declared_range"]["right"] = 0;
            }
        }
    }
    return predicted;
}

// The graph an edit must be planned against. The draft is the working copy, but a draft written
// against another elaboration (after a commit changed the sources) is not a description of this
// design at all -- the published graph is. Comparing the recorded base version makes that
// distinction without guessing.
template <typename Session>
const nlohmann::json& WorkingGraph(const Session& session) {
    const nlohmann::json& draft_graph = session.draft.graph;
    if (draft_graph.is_object() && !draft_graph.empty()) {
        const std::string draft_version = draft_graph.value("version", std::string{});
        const std::string published_version = session.base_graph.is_object()
                                                  ? session.base_graph.value("version", std::string{})
                                                  : std::string{};
        if (published_version.empty() || draft_version == published_version) return draft_graph;
    }
    return session.base_graph;
}

// The first write-back the Port Inspector needs: rename one port in the source, leaving every
// other byte alone, with the plan frozen against the inputs it was computed from. A candidate
// is staged in memory; nothing on disk changes here.
namespace {

std::string SafeVerilogIdent(std::string s) {
    for (char& c : s) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) c = '_';
    }
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) {
        s = "w_" + s;
    }
    return s;
}

bool FindModuleBodySpan(const std::string& source, const std::string& module_name,
                        size_t* body_start, size_t* body_end) {
    const std::string needle = "module";
    size_t pos = 0;
    while ((pos = source.find(needle, pos)) != std::string::npos) {
        const bool left_ok = (pos == 0) || !(std::isalnum(static_cast<unsigned char>(source[pos - 1])) || source[pos - 1] == '_');
        const size_t after_kw = pos + needle.size();
        const bool right_ok = after_kw < source.size() && std::isspace(static_cast<unsigned char>(source[after_kw]));
        if (!left_ok || !right_ok) { pos = after_kw; continue; }
        size_t name_start = after_kw;
        while (name_start < source.size() && std::isspace(static_cast<unsigned char>(source[name_start]))) ++name_start;
        size_t name_end = name_start;
        while (name_end < source.size() && (std::isalnum(static_cast<unsigned char>(source[name_end])) || source[name_end] == '_')) ++name_end;
        if (source.substr(name_start, name_end - name_start) != module_name) {
            pos = name_end;
            continue;
        }
        // Find the ';' ending the module header (skipping balanced parens).
        int depth = 0;
        size_t header_semi = std::string::npos;
        for (size_t i = name_end; i < source.size(); ++i) {
            if (source[i] == '(') ++depth;
            else if (source[i] == ')' && depth > 0) --depth;
            else if (source[i] == ';' && depth == 0) { header_semi = i; break; }
        }
        if (header_semi == std::string::npos) return false;
        const size_t endmod = source.find("endmodule", header_semi + 1);
        if (endmod == std::string::npos) return false;
        *body_start = header_semi + 1;
        *body_end = endmod;
        return true;
    }
    return false;
}

bool EmitDefinitionBodyFromGraph(const nlohmann::json& graph, const nlohmann::json& def,
                                 std::string* out_body, std::string* error) {
    auto safe_str = [](const nlohmann::json& obj, const char* key, const std::string& fallback = "") -> std::string {
        if (!obj.is_object() || !obj.contains(key) || !obj[key].is_string()) return fallback;
        return obj[key].get<std::string>();
    };
    auto safe_int = [](const nlohmann::json& obj, const char* key, int fallback) -> int {
        if (!obj.is_object() || !obj.contains(key) || !obj[key].is_number_integer()) return fallback;
        return obj[key].get<int>();
    };
    auto safe_arr = [](const nlohmann::json& obj, const char* key) -> const nlohmann::json& {
        static const nlohmann::json kEmpty = nlohmann::json::array();
        if (!obj.is_object() || !obj.contains(key) || !obj[key].is_array()) return kEmpty;
        return obj[key];
    };

    const std::string def_id = safe_str(def, "id");
    std::map<std::string, const nlohmann::json*> port_by_id;
    for (const auto& p : safe_arr(graph, "ports")) {
        if (p.is_object()) port_by_id[safe_str(p, "id")] = &p;
    }
    std::map<std::string, const nlohmann::json*> cell_by_id;
    for (const auto& c : safe_arr(graph, "cells")) {
        if (c.is_object()) cell_by_id[safe_str(c, "id")] = &c;
    }
    std::map<std::string, const nlohmann::json*> inst_by_id;
    for (const auto& inst : safe_arr(graph, "instances")) {
        if (inst.is_object()) inst_by_id[safe_str(inst, "id")] = &inst;
    }

    // Collect connections belonging to this definition.
    std::map<std::pair<std::string, std::string>, const nlohmann::json*> conn_map;
    std::map<int, std::string> bit_driver_expr;
    std::map<std::string, std::string> net_driver_expr;
    std::set<std::string> port_names;

    for (const auto& pid : safe_arr(def, "ports")) {
        if (!pid.is_string()) continue;
        auto pit = port_by_id.find(pid.get<std::string>());
        if (pit != port_by_id.end()) port_names.insert(safe_str(*pit->second, "name"));
    }

    for (const auto& c : safe_arr(graph, "connections")) {
        if (!c.is_object() || safe_str(c, "parent") != def_id) continue;
        conn_map[{safe_str(c, "owner"), safe_str(c, "pin")}] = &c;
    }

    // Register input ports as primary bit drivers.
    for (const auto& pid : safe_arr(def, "ports")) {
        if (!pid.is_string()) continue;
        auto pit = port_by_id.find(pid.get<std::string>());
        if (pit == port_by_id.end()) continue;
        const auto& p = *pit->second;
        if (safe_str(p, "direction") != "input") continue;
        const std::string pname = safe_str(p, "name");
        auto cit = conn_map.find({safe_str(p, "id"), pname});
        if (cit == conn_map.end()) continue;
        const auto bits = safe_arr(*cit->second, "bits");
        const auto nets = safe_arr(*cit->second, "net_ids");
        for (size_t i = 0; i < bits.size(); ++i) {
            const std::string expr = bits.size() == 1 ? pname : (pname + "[" + std::to_string(i) + "]");
            if (bits[i].is_number_integer()) bit_driver_expr[bits[i].get<int>()] = expr;
        }
        if (bits.size() == 1 && nets.size() == 1 && nets[0].is_string()) {
            net_driver_expr[nets[0].get<std::string>()] = pname;
        }
    }

    std::ostringstream body;
    body << "\n";

    // Emit internal wires (non-port, non-hidden nets) and register named net drivers.
    std::map<std::string, std::string> net_name_by_id;
    for (const auto& net : safe_arr(graph, "nets")) {
        if (!net.is_object() || safe_str(net, "parent") != def_id) continue;
        const std::string nid = safe_str(net, "id");
        const std::string nname = safe_str(net, "name");
        if (nname.empty() || nname[0] == '$' || port_names.count(nname)) continue;
        const std::string safe = SafeVerilogIdent(nname);
        net_name_by_id[nid] = safe;
        const int w = safe_int(net, "width", 1);
        if (w > 1) body << "  wire [" << (w - 1) << ":0] " << safe << ";\n";
        else body << "  wire " << safe << ";\n";
    }

    auto resolve_conn_expr = [&](const nlohmann::json& conn) -> std::string {
        const auto bits = safe_arr(conn, "bits");
        const auto nets = safe_arr(conn, "net_ids");
        if (bits.empty()) return "";
        if (bits.size() == 1) {
            if (bits[0].is_number_integer()) {
                auto it = bit_driver_expr.find(bits[0].get<int>());
                if (it != bit_driver_expr.end()) return it->second;
            }
            if (bits[0].is_string()) {
                const std::string b = bits[0].get<std::string>();
                if (b == "0") return "1'b0";
                if (b == "1") return "1'b1";
                if (b == "x" || b == "X") return "1'bx";
                if (b == "z" || b == "Z") return "1'bz";
            }
            if (nets.size() == 1 && nets[0].is_string()) {
                auto nit = net_driver_expr.find(nets[0].get<std::string>());
                if (nit != net_driver_expr.end()) return nit->second;
                auto nn = net_name_by_id.find(nets[0].get<std::string>());
                if (nn != net_name_by_id.end()) return nn->second;
            }
            return "";
        }
        // Multi-bit: build concatenation from MSB to LSB.
        std::vector<std::string> parts;
        for (size_t i = bits.size(); i-- > 0;) {
            std::string item;
            if (bits[i].is_number_integer()) {
                auto it = bit_driver_expr.find(bits[i].get<int>());
                if (it != bit_driver_expr.end()) item = it->second;
            } else if (bits[i].is_string()) {
                const std::string b = bits[i].get<std::string>();
                if (b == "0") item = "1'b0";
                else if (b == "1") item = "1'b1";
            }
            if (item.empty()) return "";
            parts.push_back(item);
        }
        if (parts.size() == 1) return parts[0];
        std::string cat = "{";
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) cat += ", ";
            cat += parts[i];
        }
        cat += "}";
        return cat;
    };

    // Emit combinational cells if any remain.
    int synth_wire_idx = 0;
    for (const auto& cid : def.value("cells", nlohmann::json::array())) {
        if (!cid.is_string()) continue;
        auto cit = cell_by_id.find(cid.get<std::string>());
        if (cit == cell_by_id.end()) continue;
        const auto& cell = *cit->second;
        const std::string ct = cell.value("cell_type", "");
        auto y_it = conn_map.find({cell.value("id", ""), "Y"});
        if (y_it == conn_map.end()) y_it = conn_map.find({cell.value("id", ""), "Q"});
        if (y_it == conn_map.end()) {
            if (error) *error = "cell '" + cell.value("name", "") + "' (" + ct + ") cannot be emitted directly";
            return false;
        }
        auto get_pin = [&](const std::string& p) -> std::string {
            auto it = conn_map.find({cell.value("id", ""), p});
            return it == conn_map.end() ? std::string{} : resolve_conn_expr(*it->second);
        };
        std::string rhs;
        const std::string a = get_pin("A");
        const std::string b = get_pin("B");
        const std::string s = get_pin("S");
        const bool is_seq = (ct == "$dff" || ct == "$sdff" || ct == "$adff");
        if (is_seq) {
            const std::string clk = get_pin("CLK");
            const std::string d_pin = get_pin("D");
            const std::string rst = get_pin("RST");
            if (clk.empty() || d_pin.empty()) {
                if (error) *error = "sequential cell '" + safe_str(cell, "name") + "' (" + ct + ") is missing CLK or D connection";
                return false;
            }
            const auto ybits = safe_arr(*y_it->second, "bits");
            const auto ynets = safe_arr(*y_it->second, "net_ids");
            std::string lhs;
            if (ynets.size() == 1 && ynets[0].is_string()) {
                auto nn = net_name_by_id.find(ynets[0].get<std::string>());
                if (nn != net_name_by_id.end()) lhs = nn->second;
            }
            if (lhs.empty()) lhs = "_sigflow_q" + std::to_string(++synth_wire_idx);
            if (ybits.size() > 1) body << "  reg [" << (ybits.size() - 1) << ":0] " << lhs << ";\n";
            else body << "  reg " << lhs << ";\n";
            if (ct == "$adff" && !rst.empty()) {
                body << "  always @(posedge " << clk << " or posedge " << rst << ") begin\n"
                     << "    if (" << rst << ") " << lhs << " <= 0;\n"
                     << "    else " << lhs << " <= " << d_pin << ";\n  end\n";
            } else if (ct == "$sdff" && !rst.empty()) {
                body << "  always @(posedge " << clk << ") begin\n"
                     << "    if (" << rst << ") " << lhs << " <= 0;\n"
                     << "    else " << lhs << " <= " << d_pin << ";\n  end\n";
            } else {
                body << "  always @(posedge " << clk << ") begin\n"
                     << "    " << lhs << " <= " << d_pin << ";\n  end\n";
            }
            for (size_t i = 0; i < ybits.size(); ++i) {
                if (ybits[i].is_number_integer()) {
                    bit_driver_expr[ybits[i].get<int>()] =
                        ybits.size() == 1 ? lhs : (lhs + "[" + std::to_string(i) + "]");
                }
            }
            if (ynets.size() == 1 && ynets[0].is_string()) net_driver_expr[ynets[0].get<std::string>()] = lhs;
            continue;
        }
        if ((ct == "$not" || ct == "$logic_not") && !a.empty()) rhs = (ct == "$not" ? "~" : "!") + a;
        else if (ct == "$and" && !a.empty() && !b.empty()) rhs = a + " & " + b;
        else if (ct == "$or" && !a.empty() && !b.empty()) rhs = a + " | " + b;
        else if (ct == "$xor" && !a.empty() && !b.empty()) rhs = a + " ^ " + b;
        else if (ct == "$xnor" && !a.empty() && !b.empty()) rhs = "~(" + a + " ^ " + b + ")";
        else if (ct == "$add" && !a.empty() && !b.empty()) rhs = a + " + " + b;
        else if (ct == "$sub" && !a.empty() && !b.empty()) rhs = a + " - " + b;
        else if (ct == "$mul" && !a.empty() && !b.empty()) rhs = a + " * " + b;
        else if (ct == "$eq" && !a.empty() && !b.empty()) rhs = "(" + a + " == " + b + ")";
        else if (ct == "$ne" && !a.empty() && !b.empty()) rhs = "(" + a + " != " + b + ")";
        else if (ct == "$lt" && !a.empty() && !b.empty()) rhs = "(" + a + " < " + b + ")";
        else if (ct == "$le" && !a.empty() && !b.empty()) rhs = "(" + a + " <= " + b + ")";
        else if (ct == "$gt" && !a.empty() && !b.empty()) rhs = "(" + a + " > " + b + ")";
        else if (ct == "$ge" && !a.empty() && !b.empty()) rhs = "(" + a + " >= " + b + ")";
        else if (ct == "$shl" && !a.empty() && !b.empty()) rhs = "(" + a + " << " + b + ")";
        else if (ct == "$shr" && !a.empty() && !b.empty()) rhs = "(" + a + " >> " + b + ")";
        else if (ct == "$mux" && !a.empty() && !b.empty() && !s.empty()) rhs = s + " ? " + b + " : " + a;
        else {
            if (error) *error = "cell type '" + ct + "' does not support automatic RTL emission yet";
            return false;
        }
        const auto ybits = y_it->second->value("bits", nlohmann::json::array());
        const auto ynets = y_it->second->value("net_ids", nlohmann::json::array());
        std::string lhs;
        if (ynets.size() == 1 && ynets[0].is_string()) {
            auto nn = net_name_by_id.find(ynets[0].get<std::string>());
            if (nn != net_name_by_id.end()) lhs = nn->second;
        }
        if (lhs.empty()) {
            lhs = "_sigflow_w" + std::to_string(++synth_wire_idx);
            if (ybits.size() > 1) body << "  wire [" << (ybits.size() - 1) << ":0] " << lhs << ";\n";
            else body << "  wire " << lhs << ";\n";
        }
        body << "  assign " << lhs << " = " << rhs << ";\n";
        for (size_t i = 0; i < ybits.size(); ++i) {
            if (ybits[i].is_number_integer()) {
                bit_driver_expr[ybits[i].get<int>()] =
                    ybits.size() == 1 ? lhs : (lhs + "[" + std::to_string(i) + "]");
            }
        }
        if (ynets.size() == 1 && ynets[0].is_string()) net_driver_expr[ynets[0].get<std::string>()] = lhs;
    }

    // Emit submodule instances.
    for (const auto& iid : safe_arr(def, "instances")) {
        if (!iid.is_string()) continue;
        auto iit = inst_by_id.find(iid.get<std::string>());
        if (iit == inst_by_id.end()) continue;
        const auto& inst = *iit->second;
        const std::string mref = u2::SourceModuleName(safe_str(inst, "module_ref"));
        const std::string iname = SafeVerilogIdent(safe_str(inst, "name"));
        const std::string instId = safe_str(inst, "id");
        std::vector<std::string> bindings;
        for (const auto& kv : conn_map) {
            if (kv.first.first != instId) continue;
            const std::string expr = resolve_conn_expr(*kv.second);
            if (!expr.empty()) bindings.push_back("." + kv.first.second + "(" + expr + ")");
        }
        body << "  " << mref;
        if (inst.contains("params") && inst["params"].is_object() && !inst["params"].empty()) {
            body << " #(\n";
            std::vector<std::pair<std::string, std::string>> plist;
            for (const auto& kv : inst["params"].items()) {
                if (kv.value().is_string()) plist.emplace_back(kv.key(), kv.value().get<std::string>());
                else plist.emplace_back(kv.key(), kv.value().dump());
            }
            for (size_t i = 0; i < plist.size(); ++i) {
                body << "    ." << plist[i].first << "(" << plist[i].second << ")"
                     << (i + 1 < plist.size() ? "," : "") << "\n";
            }
            body << "  )";
        }
        body << " " << iname << " (\n";
        for (size_t i = 0; i < bindings.size(); ++i) {
            body << "    " << bindings[i] << (i + 1 < bindings.size() ? "," : "") << "\n";
        }
        body << "  );\n";
    }

    // Emit continuous assignments for output ports.
    for (const auto& pid : safe_arr(def, "ports")) {
        if (!pid.is_string()) continue;
        auto pit = port_by_id.find(pid.get<std::string>());
        if (pit == port_by_id.end()) continue;
        const auto& p = *pit->second;
        if (safe_str(p, "direction") != "output") continue;
        const std::string pname = safe_str(p, "name");
        auto cit = conn_map.find({safe_str(p, "id"), pname});
        if (cit == conn_map.end()) continue;
        const std::string expr = resolve_conn_expr(*cit->second);
        if (!expr.empty()) {
            body << "  assign " << pname << " = " << expr << ";\n";
        }
    }

    *out_body = body.str();
    return true;
}

std::string SimpleLineDiff(const std::string& path, const std::string& before,
                           const std::string& after) {
    std::ostringstream out;
    out << "--- a/" << path << "\n+++ b/" << path << "\n";
    auto split = [](const std::string& s) {
        std::vector<std::string> lines;
        std::istringstream is(s);
        std::string line;
        while (std::getline(is, line)) lines.push_back(line);
        return lines;
    };
    const auto a = split(before);
    const auto b = split(after);
    for (const auto& l : a) out << "- " << l << "\n";
    for (const auto& l : b) out << "+ " << l << "\n";
    return out.str();
}

}  // namespace

OperationResult GraphEditEngine::BuildCandidate(const SessionHandle& handle,
                                                const nlohmann::json& options,
                                                const RevisionToken& expected,
                                                CancellationToken*) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("candidate", "session is not open");
    if (!HandleMatches(found->second, handle))
        return Refused("candidate", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected))
        return Refused("candidate", "stale snapshot or draft revision", ErrorCode::stale_revision);
    auto& session = found->second;
    // A commit wrote the sources; the session's graph predates that write. Planning another edit
    // against it would compare the new sources with the old design, so the caller is told to
    // reopen instead of being given a plan built on a design that no longer exists.
    if (session.graph_stale)
        return Refused("candidate",
                       "the session's graph predates the last commit; reopen the session (or reload) "
                       "before planning another edit",
                       ErrorCode::stale_revision);

    const std::string kind = options.value("kind", "draft_emit");
    if (kind != "draft_emit" && kind != "port_rename" && kind != "port_width" && kind != "port_direction" &&
        kind != "port_reconnect" && kind != "port_signed" && kind != "port_datatype")
        return Refused("candidate",
                       "unsupported candidate kind '" + kind +
                           "'; this build plans draft edits, port renames, widths and directions",
                       ErrorCode::unsupported);

    nlohmann::json config;
    nlohmann::json files;
    std::string error;
    if (!LoadProjectSources(session.handle.project_config_path, &config, &files, &error))
        return Refused("candidate", error, ErrorCode::io_error);

    const nlohmann::json& graph = WorkingGraph(session);

    if (kind == "draft_emit") {
        std::string stage = "validate";
        auto fail_stage = [&](const std::string& st, const std::string& msg, const nlohmann::json& iss, ErrorCode code) {
            const std::filesystem::path fpath = std::filesystem::path(session.handle.work_directory) / "failed_save.json";
            std::ofstream fout(fpath, std::ios::binary | std::ios::trunc);
            if (fout) {
                fout << nlohmann::json({{"stage", st}, {"error", msg}, {"issues", iss},
                                        {"draft_revision", session.draft.revision}}).dump(2);
            }
            return Refused("candidate", "[" + st + "] " + msg, code);
        };
        try {
        nlohmann::json val_issues = nlohmann::json::array();
        std::string val_err;
        if (!ValidateDraftForSave(graph, &val_issues, &val_err)) {
            return fail_stage("validate", val_err, val_issues, ErrorCode::invalid_request);
        }
        stage = "emit_rtl";
        nlohmann::json staged = files;
        nlohmann::json edits = nlohmann::json::array();
        nlohmann::json changes = nlohmann::json::array();
        nlohmann::json change_domain = nlohmann::json::array();
        std::set<std::string> touched_files;
        std::string diff_text;
        for (const auto& def : graph.value("defs", nlohmann::json::array())) {
            if (!def.is_object() || !def.contains("file")) continue;
            const std::string path = def.value("file", "");
            if (!staged.contains(path) || !staged[path].is_string()) continue;
            const std::string mod_name = u2::SourceModuleName(def.value("name", ""));
            stage = "emit_def:" + mod_name;
            std::string body;
            if (!EmitDefinitionBodyFromGraph(graph, def, &body, &error))
                return fail_stage("emit_rtl", error, nlohmann::json::array(), ErrorCode::unsupported);
            stage = "patch_text:" + path;
            const std::string before_text = staged[path].get<std::string>();
            size_t bstart = 0, bend = 0;
            if (!FindModuleBodySpan(before_text, mod_name, &bstart, &bend))
                return Refused("candidate", "cannot locate module '" + mod_name + "' in " + path,
                               ErrorCode::invalid_request);
            const std::string after_text =
                before_text.substr(0, bstart) + body + before_text.substr(bend);
            if (after_text != before_text) {
                staged[path] = after_text;
                touched_files.insert(path);
                edits.push_back({{"path", path}, {"start", bstart}, {"end", bend},
                                 {"replacement", body}, {"reason", "emit draft for " + mod_name}});
                const std::string def_id = def.value("id", "");
                changes.push_back({{"object", def_id}, {"edit", "emit " + mod_name}});
                if (!def_id.empty()) change_domain.push_back(def_id);
                diff_text += SimpleLineDiff(path, before_text, after_text);
            }
        }
        if (touched_files.empty())
            return Refused("candidate", "no netlist changes to save", ErrorCode::invalid_request);
        std::string material;
        for (const auto& item : staged.items())
            material += item.key() + std::string(1, '\0') + item.value().get<std::string>() + std::string(1, '\0');
        const std::string digest = Sha256Hex(material);
        nlohmann::json touched = nlohmann::json::array();
        for (const auto& p : touched_files) touched.push_back(p);
        const nlohmann::json groups = nlohmann::json::array({
            {{"id", "draft"}, {"title", "Apply netlist draft edits to RTL"}}
        });
        const nlohmann::json intent = {
            {"kind", "draft_emit"},
            {"args", nlohmann::json::object()},
            {"change_domain", change_domain},
            {"impact", {{"instances", nlohmann::json::array()},
                        {"config", nlohmann::json::array()},
                        {"note", "emit updated RTL from the edited netlist draft"}}}};
        stage = "create_plan";
        const nlohmann::json plan = CreatePatchPlan(intent, config, {{"graph", graph}, {"files", files}});
        if (!plan.value("ok", false))
            return Refused("candidate",
                           plan.value("refusal", nlohmann::json::object())
                               .value("message", std::string{"the patch plan was refused"}),
                           ErrorCode::invalid_request);
        const nlohmann::json candidate = {{"kind", "draft_emit"},
                                          {"digest", digest},
                                          {"files", touched},
                                          {"changes", changes},
                                          {"edits", edits},
                                          {"groups", groups},
                                          {"diff", diff_text},
                                          {"impact", {{"summary", "Regenerate RTL from edited netlist"}}},
                                          {"texts", staged}};
        stage = "add_candidate";
        const nlohmann::json planned = AddPatchCandidate(plan, candidate);
        if (!planned.value("ok", false))
            return Refused("candidate",
                           planned.value("refusal", nlohmann::json::object())
                               .value("message", std::string{"the candidate was refused"}),
                           ErrorCode::invalid_request);
        session.candidate_plan = planned;
        session.candidate = candidate;
        auto result = Success("candidate",
                              {{"plan", planned},
                               {"candidate", {{"digest", digest},
                                              {"files", touched},
                                              {"edits", edits},
                                              {"groups", groups},
                                              {"diff", diff_text},
                                              {"impact", {{"summary", "Regenerate RTL from edited netlist"}}}}},
                               {"staged_on_disk", false},
                               {"note", "the candidate is staged in memory; nothing was written"}});
        result.revision.snapshot_id = session.snapshot.id;
        result.revision.draft_revision = session.draft.revision;
        result.revision.candidate_hash = digest;
        return result;
        } catch (const std::exception& ex) {
            return Refused("candidate", stage + ": " + ex.what(), ErrorCode::internal_error);
        }
    }

    const std::string module = options.value("module", "");
    const std::string port = options.value("port", "");
    const std::string new_name = options.value("new_name", "");
    const int width = options.value("width", 0);
    const std::string direction = options.value("direction", "");
    const std::string signal = options.value("signal", "");
    const std::string instance = options.value("instance", "");
    const bool signed_flag = options.value("signed", false);
    const std::string datatype = options.value("datatype", "");

    // The rename is planned first, because the plan's change domain has to name exactly what
    // the rename touches: the port (its declaration) and the instances whose bindings change.
    // Declaring the domain before knowing the edits made the instances look like objects the
    // plan promised to preserve, and the plan refused its own candidate.
    const u2::PortRenamePlan plan_edits =
        kind == "port_width"       ? u2::PlanPortWidth(graph, files, module, port, width)
        : kind == "port_direction" ? u2::PlanPortDirection(graph, files, module, port, direction)
        : kind == "port_reconnect" ? u2::PlanPortReconnect(graph, files, module, port, signal, instance)
        : kind == "port_signed"    ? u2::PlanPortSigned(graph, files, module, port, signed_flag)
        : kind == "port_datatype"  ? u2::PlanPortDataType(graph, files, module, port, datatype)
                                   : u2::PlanPortRename(graph, files, module, port, new_name);
    if (!plan_edits.ok) return Refused("candidate", plan_edits.error, ErrorCode::invalid_request);

    const auto instance_id_named = [&graph](const std::string& name) {
        for (const auto& entry : graph.value("instances", nlohmann::json::array())) {
            if (entry.is_object() && entry.value("name", std::string{}) == name)
                return entry.value("id", std::string{});
        }
        return std::string{};
    };

    nlohmann::json change_domain = nlohmann::json::array();
    nlohmann::json changes = nlohmann::json::array();
    std::set<std::string> domain_seen;
    const auto add_domain = [&](const std::string& id) {
        if (id.empty() || !domain_seen.insert(id).second) return;
        change_domain.push_back(id);
    };
    for (const auto& edit : plan_edits.edits) {
        if (edit.reason.rfind("declaration", 0) == 0) {
            // The declaration belongs to the port the graph names for this module.
            for (const auto& definition : graph.value("defs", nlohmann::json::array())) {
                if (!definition.is_object()) continue;
                if (u2::SourceModuleName(definition.value("name", std::string{})) != plan_edits.source_module) continue;
                for (const auto& id : definition.value("ports", nlohmann::json::array())) {
                    if (!id.is_string()) continue;
                    for (const auto& entry : graph.value("ports", nlohmann::json::array())) {
                        if (!entry.is_object()) continue;
                        if (entry.value("id", std::string{}) != id.get<std::string>()) continue;
                        if (entry.value("name", std::string{}) != port) continue;
                        add_domain(id.get<std::string>());
                    }
                }
            }
            continue;
        }
        // "binding u_leaf.a in top": the instance name is between the space and the dot.
        const std::size_t space = edit.reason.find(' ');
        const std::size_t dot = edit.reason.find('.', space == std::string::npos ? 0 : space);
        if (space == std::string::npos || dot == std::string::npos) continue;
        const std::string instance_name = edit.reason.substr(space + 1, dot - space - 1);
        const std::string instance_id = instance_id_named(instance_name);
        add_domain(instance_id);
    }
    for (const auto& edit : plan_edits.edits) {
        if (edit.reason.rfind("declaration", 0) == 0) {
            for (const auto& id : change_domain)
                changes.push_back({{"object", id}, {"edit", edit.reason}});
            continue;
        }
        const std::size_t space = edit.reason.find(' ');
        const std::size_t dot = edit.reason.find('.', space == std::string::npos ? 0 : space);
        if (space == std::string::npos || dot == std::string::npos) continue;
        const std::string instance_id = instance_id_named(edit.reason.substr(space + 1, dot - space - 1));
        if (!instance_id.empty()) changes.push_back({{"object", instance_id}, {"edit", edit.reason}});
    }

    const nlohmann::json intent = {
        {"kind", kind},
        {"args", {{"module", module}, {"port", port}, {"new_name", new_name},
                  {"width", std::to_string(width)}, {"direction", direction},
                  {"signal", signal}, {"instance", instance}, {"signed", signed_flag},
                  {"datatype", datatype}}},
        {"change_domain", change_domain},
        {"impact", {{"instances", change_domain},
                    {"config", nlohmann::json::array()},
                    {"note", "renaming a port rewrites its declaration and every named binding"}}}};
    const nlohmann::json baseline = {{"graph", graph}, {"files", files}};
    const nlohmann::json plan = CreatePatchPlan(intent, config, baseline);
    if (!plan.value("ok", false))
        return Refused("candidate",
                       plan.value("refusal", nlohmann::json::object())
                           .value("message", std::string{"the patch plan was refused"}),
                       ErrorCode::invalid_request);

    nlohmann::json staged = files;
    if (!u2::ApplyPortEdits(&staged, plan_edits, &error))
        return Refused("candidate", error, ErrorCode::invalid_request);

    // The digest names exactly what would be written, which a plan needs before it can record
    // that a candidate exists at all.
    std::string material;
    for (const auto& item : staged.items())
        material += item.key() + std::string(1, '\0') + item.value().get<std::string>() + std::string(1, '\0');
    const std::string digest = Sha256Hex(material);

    nlohmann::json edits = nlohmann::json::array();
    std::set<std::string> touched_files;
    for (const auto& edit : plan_edits.edits) {
        edits.push_back({{"path", edit.path},
                         {"start", edit.start},
                         {"end", edit.end},
                         {"replacement", edit.replacement},
                         {"reason", edit.reason}});
        touched_files.insert(edit.path);
    }
    nlohmann::json touched = nlohmann::json::array();
    for (const auto& path : touched_files) touched.push_back(path);

    const nlohmann::json candidate = {{"kind", kind},
                                      {"digest", digest},
                                      {"files", touched},
                                      {"changes", changes},
                                      {"edits", edits},
                                      {"skipped", plan_edits.skipped},
                                      {"texts", staged}};
    const nlohmann::json planned = AddPatchCandidate(plan, candidate);
    if (!planned.value("ok", false))
        return Refused("candidate",
                       planned.value("refusal", nlohmann::json::object())
                           .value("message", std::string{"the candidate was refused"}),
                       ErrorCode::invalid_request);

    session.candidate_plan = planned;
    session.candidate = candidate;

    auto result = Success("candidate",
                          {{"plan", planned},
                           {"candidate", {{"digest", digest},
                                          {"files", touched},
                                          {"edits", edits},
                                          {"skipped", plan_edits.skipped}}},
                           {"staged_on_disk", false},
                           {"note", "the candidate is staged in memory; nothing was written"}});
    result.revision.snapshot_id = session.snapshot.id;
    result.revision.draft_revision = session.draft.revision;
    result.revision.candidate_hash = digest;
    return result;
}

// Re-elaborates the staged candidate and asks whether the graph it produces is the graph the
// edit meant. The comparison is against the old graph WITH THE SAME EDIT APPLIED, not against
// the old graph: a port's name is part of the graph, so a rename that only touched the source
// would "fail" a comparison against the unchanged graph while being perfectly correct.
// The historical entry point. It forwards to the write-back verification, because a caller that
// asks the engine to "verify" means "tell me whether this candidate is right", and a fa?ade that
// reports every check as skipped is not an answer to that question.
OperationResult GraphEditEngine::Reload(const SessionHandle& handle, CancellationToken* cancel) {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->sessions.find(handle.id);
        if (found == impl_->sessions.end())
            return Refused("reload", "unknown graph-edit session");
        if (!HandleMatches(found->second, handle))
            return Refused("reload", "session handle does not match its owner");
        // Marking the session unopened on purpose: the open path treats a previously open session
        // as "there is a revision to preserve", and a reload is exactly the case where the
        // sources, not the old revision, decide the outcome.
        found->second.opened = false;
    }
    OperationResult reopened = OpenImpl(handle, cancel, std::chrono::milliseconds{0});
    reopened.operation_id = "reload";
    return reopened;
}

OperationResult GraphEditEngine::Verify(const SessionHandle& handle, const RevisionToken& expected,
                                       CancellationToken* cancel) {
    return VerifyWriteback(handle, expected, cancel);
}

OperationResult GraphEditEngine::VerifyWriteback(const SessionHandle& handle,
                                                const RevisionToken& expected,
                                                CancellationToken*) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("verify", "session is not open");
    if (!HandleMatches(found->second, handle))
        return Refused("verify", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected))
        return Refused("verify", "stale snapshot or draft revision", ErrorCode::stale_revision);
    auto& session = found->second;
    if (session.candidate_plan.is_null() || !session.candidate_plan.is_object() ||
        session.candidate_plan.empty())
        return Refused("verify", "there is no candidate to verify (port-inspector verify reached)",
                       ErrorCode::invalid_request);

    const nlohmann::json plan = session.candidate_plan;
    const nlohmann::json intent = plan.value("intent", nlohmann::json::object());
    const std::string kind = intent.value("kind", "");
    if (kind != "draft_emit" && kind != "port_rename" && kind != "port_width" && kind != "port_direction" &&
        kind != "port_reconnect" && kind != "port_signed" && kind != "port_datatype")
        return Refused("verify", "this build verifies draft edits, port renames, widths, directions, reconnections, signedness and net types",
                       ErrorCode::unsupported);

    const std::string module = intent.value("args", nlohmann::json::object()).value("module", "");
    const std::string port = intent.value("args", nlohmann::json::object()).value("port", "");
    const std::string new_name = intent.value("args", nlohmann::json::object()).value("new_name", "");
    const std::string width_text = intent.value("args", nlohmann::json::object()).value("width", "");
    const std::string direction_text = intent.value("args", nlohmann::json::object()).value("direction", "");
    const std::string signal_text = intent.value("args", nlohmann::json::object()).value("signal", "");
    const std::string instance_text = intent.value("args", nlohmann::json::object()).value("instance", "");

    const nlohmann::json& graph = WorkingGraph(session);
    nlohmann::json expected_graph;
    if (kind != "port_rename" && kind != "draft_emit") {
        std::string error;
        expected_graph = PredictExpectedGraph(graph, kind, module, port, new_name,
                                              std::atoi(width_text.c_str()), direction_text,
                                              signal_text, instance_text, &error);
        if (expected_graph.is_null())
            return Refused("verify", "the expected graph cannot be predicted: " + error,
                           ErrorCode::invalid_request);
    }

    // The staged texts, written next to a copy of the configuration, into a scratch tree.
    const nlohmann::json staged = session.candidate.value("texts", nlohmann::json::object());
    if (!staged.is_object() || staged.empty())
        return Refused("verify", "the candidate carries no staged text", ErrorCode::invalid_request);

    std::error_code ignored;
    const std::filesystem::path scratch =
        std::filesystem::path(session.handle.work_directory) / "verify-staging";
    std::filesystem::remove_all(scratch, ignored);
    std::filesystem::create_directories(scratch, ignored);
    for (const auto& item : staged.items()) {
        if (!item.value().is_string()) continue;
        const std::filesystem::path target = scratch / item.key();
        std::filesystem::create_directories(target.parent_path(), ignored);
        std::ofstream out(target, std::ios::binary);
        if (!out) return Refused("verify", "cannot stage '" + item.key() + "'", ErrorCode::io_error);
        out << item.value().get<std::string>();
    }
    const std::filesystem::path config_copy = scratch / "project.json";
    {
        std::ifstream in(session.handle.project_config_path, std::ios::binary);
        if (!in) return Refused("verify", "cannot read the project configuration", ErrorCode::io_error);
        std::ofstream out(config_copy, std::ios::binary);
        out << std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // Re-elaborate the staged tree with the same pipeline the session's open uses.
    ProjectSnapshot snapshot;
    std::string error;
    if (!FreezeProject(config_copy.string(), &snapshot, &error))
        return Refused("verify", "the staged project cannot be frozen: " + error, ErrorCode::io_error);
    std::string netlist;
    std::string synthesis_diagnostics;
    if (!SynthesizeSnapshot(snapshot, &netlist, &synthesis_diagnostics, nullptr, {},
                            std::chrono::steady_clock::now() + std::chrono::milliseconds(120000)))
        return Refused("verify",
                       "the staged project does not synthesize" +
                           (synthesis_diagnostics.empty() ? std::string{}
                                                          : ": " + synthesis_diagnostics),
                       ErrorCode::conflict);
    nlohmann::json rebuilt;
    if (!BuildGraph(snapshot, netlist, &rebuilt, &error))
        return Refused("verify", "the staged project does not produce a graph: " + error,
                       ErrorCode::conflict);

    // Compare what the edit promised with what the re-elaboration produced. Top-level tables are
    // compared one by one so a mismatch says WHERE, not just that it happened.
    const auto digest_of = [](const nlohmann::json& value) { return Sha256Hex(value.dump()); };
    nlohmann::json differences = nlohmann::json::array();
    std::set<std::string> keys;
    for (const auto& item : graph.items()) keys.insert(item.key());
    for (const auto& item : rebuilt.items()) keys.insert(item.key());
    for (const auto& key : keys) {
        const nlohmann::json left = graph.contains(key) ? graph.at(key) : nlohmann::json{};
        const nlohmann::json right = rebuilt.contains(key) ? rebuilt.at(key) : nlohmann::json{};
        if (digest_of(left) != digest_of(right))
            differences.push_back({{"key", key}, {"expected", digest_of(left)}, {"actual", digest_of(right)}});
    }

    bool renamed = false;
    bool old_gone = true;
    for (const auto& definition : rebuilt.value("defs", nlohmann::json::array())) {
        if (!definition.is_object()) continue;
        if (u2::SourceModuleName(definition.value("name", std::string{})) != module) continue;
        for (const auto& id : definition.value("ports", nlohmann::json::array())) {
            for (const auto& entry : rebuilt.value("ports", nlohmann::json::array())) {
                if (!entry.is_object() || entry.value("id", std::string{}) != id) continue;
                if (entry.value("name", std::string{}) == new_name) renamed = true;
                if (entry.value("name", std::string{}) == port) old_gone = false;
            }
        }
    }

    // Equivalence is decided on the name-based fingerprint, not on the documents: ids and byte
    // offsets move when a name changes length, and neither is part of what the edit promised.
    // Renaming a port must change nothing but that name. So the old graph is fingerprinted as it
    // stands, and the rebuilt graph is fingerprinted with the new name mapped back: a rename that
    // also moved a net, a width or a connection then shows up as a difference, which is the
    // whole point of verifying instead of trusting the patch.
    // A width change is compared against the prediction; a rename is compared against the graph
    // with the new name mapped back, because the port's own net follows the name.
    const nlohmann::json expected_fingerprint =
        kind == "draft_emit" ? nlohmann::json() :
        kind != "port_rename" ? SemanticFingerprint(expected_graph, "", "", "")
                             : SemanticFingerprint(graph, "", "", "");
    // A rename is compared with its new name mapped back; a width change keeps the name, so the
    // rebuild must match the graph with the same width applied, name for name.
    const nlohmann::json actual_fingerprint =
        kind != "port_rename" ? SemanticFingerprint(rebuilt, "", "", "")
                             : SemanticFingerprint(rebuilt, module, new_name, port);
    nlohmann::json semantic_differences = nlohmann::json::array();
    if (kind != "draft_emit") {
        for (const char* part : {"modules", "connectivity"})
            if (digest_of(expected_fingerprint.at(part)) != digest_of(actual_fingerprint.at(part)))
                semantic_differences.push_back(
                    {{"part", part},
                     {"expected", digest_of(expected_fingerprint.at(part))},
                     {"actual", digest_of(actual_fingerprint.at(part))}});
    }

    const nlohmann::json verification =
        {{"equivalent", false},
         {"structural_match", kind != "draft_emit" && semantic_differences.empty()},
         {"elaboration_ok", true},
         {"verification_kind", kind == "draft_emit" ? "elaboration_only" : "structural_comparison"},
         {"behavioral_assurance", "unverified"},
         {"candidate_digest", session.candidate.value("digest", "")},
         {"semantic_differences", semantic_differences},
         {"expected_fingerprint", digest_of(expected_fingerprint)},
         {"actual_fingerprint", digest_of(actual_fingerprint)},
         // The fingerprints themselves, so a mismatch can be read instead of guessed at. The
         // panel shows this directly when a rename does not round-trip.
         {"expected_semantic", expected_fingerprint},
         {"actual_semantic", actual_fingerprint},
         {"document_differences", differences},
         {"expected_digest", digest_of(graph)},
         {"actual_digest", digest_of(rebuilt)},
         {"normalised_name", {{"module", module}, {"from", new_name}, {"to", port}}},
         {"renamed_in_the_rebuilt_graph", renamed},
         {"old_name_gone", old_gone},
         {"staging", scratch.string()}};
    session.last_verification = verification;

    auto result = Success("verify", {{"verification", verification},
                                     {"plan_digest", plan.value("frozen", nlohmann::json::object())
                                                         .value("baseline_graph_digest", "")}});
    result.revision.snapshot_id = session.snapshot.id;
    result.revision.draft_revision = session.draft.revision;
    result.revision.candidate_hash = session.candidate.value("digest", "");
    return result;
}

// Writes a verified candidate into the project, with a backup and a re-check after writing.
//
// Three things must hold before a byte is replaced: the candidate was verified, the files are
// still the ones the plan froze, and the write can be undone. After writing, the project is
// elaborated once more and compared with the same fingerprint the verification used; a mismatch
// restores the backups and refuses, so a commit either lands correctly or does not land at all.
OperationResult GraphEditEngine::Commit(const SessionHandle& handle, const nlohmann::json& selection,
                                        const RevisionToken& expected, CancellationToken*) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("commit", "session is not open");
    if (!HandleMatches(found->second, handle))
        return Refused("commit", "session handle does not match its owner");
    if (!RevisionMatches(found->second, expected))
        return Refused("commit", "stale snapshot or draft revision", ErrorCode::stale_revision);
    auto& session = found->second;
    (void)selection;  // a rename commits as a whole; partial selection comes with paste

    if (session.candidate_plan.is_null() || session.candidate_plan.empty())
        return Refused("commit", "there is no candidate to commit", ErrorCode::invalid_request);
    const nlohmann::json plan = session.candidate_plan;
    const nlohmann::json intent = plan.value("intent", nlohmann::json::object());
    const std::string kind = intent.value("kind", "");
    const nlohmann::json verification = session.last_verification;
    if (!verification.is_object())
        return Refused("commit", "the candidate has no current verification; run verify first",
                       ErrorCode::invalid_request);
    const bool draft_elaborated = kind == "draft_emit" &&
        verification.value("verification_kind", "") == "elaboration_only" &&
        verification.value("elaboration_ok", false) &&
        !session.candidate.value("digest", std::string{}).empty() &&
        verification.value("candidate_digest", "") == session.candidate.value("digest", "");
    const bool structure_checked = kind != "draft_emit" &&
        verification.value("verification_kind", "") == "structural_comparison" &&
        verification.value("structural_match", false) &&
        !session.candidate.value("digest", std::string{}).empty() &&
        verification.value("candidate_digest", "") == session.candidate.value("digest", "");
    if (kind == "draft_emit" ? !draft_elaborated : !structure_checked)
        return Refused("commit", "the candidate has not passed its required verification; run verify first",
                       ErrorCode::invalid_request);
    const std::string module = intent.value("args", nlohmann::json::object()).value("module", "");
    const std::string port = intent.value("args", nlohmann::json::object()).value("port", "");
    const std::string new_name = intent.value("args", nlohmann::json::object()).value("new_name", "");
    const std::string width_text = intent.value("args", nlohmann::json::object()).value("width", "");
    const std::string direction_text = intent.value("args", nlohmann::json::object()).value("direction", "");
    const std::string signal_text = intent.value("args", nlohmann::json::object()).value("signal", "");
    const std::string instance_text = intent.value("args", nlohmann::json::object()).value("instance", "");
    const nlohmann::json staged = session.candidate.value("texts", nlohmann::json::object());
    if (!staged.is_object() || staged.empty())
        return Refused("commit", "the candidate carries no staged text", ErrorCode::invalid_request);

    // The files on disk must still be the ones the plan froze; otherwise the candidate describes
    // a design that no longer exists.
    nlohmann::json config;
    nlohmann::json current;
    std::string error;
    if (!LoadProjectSources(session.handle.project_config_path, &config, &current, &error))
        return Refused("commit", error, ErrorCode::io_error);
    // Ask the plan module itself, rather than re-deriving its digests here: it froze them with
    // its own function, and a second implementation of the same hash is how two sides drift.
    const nlohmann::json& graph_now = WorkingGraph(session);
    const nlohmann::json freshness =
        CheckPatchPlanFresh(plan, config, {{"graph", graph_now}, {"files", current}});
    if (!freshness.value("ok", false)) {
        std::string moved;
        for (const auto& item : freshness.value("moved", nlohmann::json::array())) {
            if (!moved.empty()) moved += ", ";
            moved += item.value("input", std::string{"?"});
            if (item.contains("path")) moved += " " + item.value("path", std::string{});
        }
        return Refused("commit",
                       "the candidate is expired: " + (moved.empty() ? std::string{"inputs moved"} : moved) +
                           "; recompute the candidate",
                       ErrorCode::stale_revision);
    }

    // A backup of every file about to be replaced, under the session's work directory.
    std::error_code ignored;
    const std::filesystem::path backup_root =
        std::filesystem::path(session.handle.work_directory) / "commit-backup";
    std::filesystem::remove_all(backup_root, ignored);
    std::filesystem::create_directories(backup_root, ignored);
    nlohmann::json cfgJson, cfgFiles;
    std::string cfgErr;
    const std::filesystem::path project_root =
        LoadProjectSources(session.handle.project_config_path, &cfgJson, &cfgFiles, &cfgErr)
            ? ResolveProjectRoot(std::filesystem::u8path(session.handle.project_config_path), cfgJson)
            : std::filesystem::path(session.handle.project_config_path).parent_path();
    nlohmann::json backed_up = nlohmann::json::array();
    nlohmann::json written = nlohmann::json::array();
    const auto restore = [&](const nlohmann::json& paths) {
        for (const auto& item : paths) {
            if (!item.is_object()) continue;
            const std::string path = item.value("path", "");
            const std::string text = item.value("text", "");
            if (path.empty()) continue;
            std::ofstream out(project_root / path, std::ios::binary);
            if (out) out << text;
        }
    };
    for (const auto& item : staged.items()) {
        if (!item.value().is_string()) continue;
        const std::filesystem::path target = project_root / item.key();
        const std::filesystem::path backup = backup_root / item.key();
        std::filesystem::create_directories(backup.parent_path(), ignored);
        {
            std::ifstream in(target, std::ios::binary);
            if (!in) return Refused("commit", "cannot read '" + item.key() + "' to back it up",
                                    ErrorCode::io_error);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::ofstream out(backup, std::ios::binary);
            if (!out) return Refused("commit", "cannot write the backup of '" + item.key() + "'",
                                     ErrorCode::io_error);
            out << text;
            backed_up.push_back({{"path", item.key()}, {"text", text}});
        }
    }

    for (const auto& item : staged.items()) {
        if (!item.value().is_string()) continue;
        const std::filesystem::path target = project_root / item.key();
        const std::filesystem::path staging_tmp = target.string() + ".sigflow.tmp";
        std::ofstream out(staging_tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::filesystem::remove(staging_tmp, ignored);
            restore(backed_up);
            return Refused("commit", "cannot write '" + item.key() + "'; the backups were restored",
                           ErrorCode::io_error);
        }
        out << item.value().get<std::string>();
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(staging_tmp, ignored);
            restore(backed_up);
            return Refused("commit", "writing '" + item.key() + "' failed; the backups were restored",
                           ErrorCode::io_error);
        }
        out.close();
        std::error_code rename_ec;
        std::filesystem::rename(staging_tmp, target, rename_ec);
        if (rename_ec) {
            std::filesystem::copy_file(staging_tmp, target,
                                       std::filesystem::copy_options::overwrite_existing, rename_ec);
            std::filesystem::remove(staging_tmp, ignored);
            if (rename_ec) {
                restore(backed_up);
                return Refused("commit",
                               "replacing '" + item.key() + "' failed; the backups were restored",
                               ErrorCode::io_error);
            }
        }
        written.push_back(item.key());
    }

    // Write-then-check: elaborate the project as it now is and compare against the same
    // fingerprint. A rename that landed wrongly is undone here, not left for the next open.
    nlohmann::json expected_graph;
    if (kind != "port_rename" && kind != "draft_emit") {
        std::string prediction_error;
        expected_graph = PredictExpectedGraph(graph_now, kind, module, port, new_name,
                                              std::atoi(width_text.c_str()), direction_text,
                                              signal_text, instance_text, &prediction_error);
        if (expected_graph.is_null())
            return Refused("commit", "the expected graph cannot be predicted: " + prediction_error,
                           ErrorCode::invalid_request);
    }
    const nlohmann::json expected_fingerprint =
        (kind != "port_rename" && kind != "draft_emit") ? SemanticFingerprint(expected_graph, "", "", "")
                                                        : SemanticFingerprint(graph_now, "", "", "");
    ProjectSnapshot after;
    nlohmann::json rebuilt;
    if (!FreezeProject(session.handle.project_config_path, &after, &error)) {
        restore(backed_up);
        return Refused("commit", "the project cannot be read back: " + error +
                                     "; the backups were restored",
                       ErrorCode::io_error);
    }
    std::string netlist;
    std::string diagnostics;
    if (!SynthesizeSnapshot(after, &netlist, &diagnostics, nullptr, {},
                            std::chrono::steady_clock::now() + std::chrono::milliseconds(120000)) ||
        !BuildGraph(after, netlist, &rebuilt, &error)) {
        restore(backed_up);
        return Refused("commit", "the written project does not elaborate" +
                                     (diagnostics.empty() ? std::string{} : ": " + diagnostics) +
                                     "; the backups were restored",
                       ErrorCode::conflict);
    }
    const nlohmann::json actual_fingerprint =
        kind != "port_rename" ? SemanticFingerprint(rebuilt, "", "", "")
                             : SemanticFingerprint(rebuilt, module, new_name, port);
    const bool write_matches_verified = (kind == "draft_emit") ?
        Sha256Hex(actual_fingerprint.dump()) == verification.value("actual_fingerprint", "") : (
        Sha256Hex(expected_fingerprint.at("modules").dump()) ==
            Sha256Hex(actual_fingerprint.at("modules").dump()) &&
        Sha256Hex(expected_fingerprint.at("connectivity").dump()) ==
            Sha256Hex(actual_fingerprint.at("connectivity").dump()));
    if (!write_matches_verified) {
        restore(backed_up);
        // Say which part moved: "it did not match" sends the reader back to the debugger.
        nlohmann::json moved = nlohmann::json::array();
        for (const char* part : {"modules", "connectivity"}) {
            const std::string left = Sha256Hex(expected_fingerprint.at(part).dump());
            const std::string right = Sha256Hex(actual_fingerprint.at(part).dump());
            if (left != right) moved.push_back(part);
        }
        return Refused("commit",
                       "the written project does not match the graph after the edit (" +
                           (moved.empty() ? std::string{"unknown part"} : moved.dump()) +
                           "); the backups were restored",
                       ErrorCode::conflict);
    }

    nlohmann::json written_digests = nlohmann::json::object();
    for (const auto& item : staged.items()) {
        if (!item.value().is_string()) continue;
        written_digests[item.key()] = Sha256Hex(item.value().get<std::string>());
    }
    session.last_commit = {{"files", written},
                           {"written", written_digests},
                           {"backup_directory", backup_root.string()},
                           {"candidate_digest", session.candidate.value("digest", "")},
                           {"verified_after_write", true},
                           {"equivalent", false},
                           {"structural_match", kind != "draft_emit"},
                           {"behavioral_assurance", "unverified"},
                           {"verification_kind", kind == "draft_emit" ? "elaboration_only" : "structural_comparison"}};
    // Record immutable committed version checkpoint in <work>/versions/ and clear any failed_save.json.
    {
        std::error_code vec;
        std::filesystem::remove(std::filesystem::path(session.handle.work_directory) / "failed_save.json", vec);
        const std::filesystem::path versions_root = std::filesystem::path(session.handle.work_directory) / "versions";
        std::filesystem::create_directories(versions_root, vec);
        std::size_t next_seq = 1;
        for (const auto& entry : std::filesystem::directory_iterator(versions_root, vec)) {
            if (entry.is_directory()) ++next_seq;
        }
        const std::string ver_id = "v" + std::to_string(next_seq) + "_" +
                                   session.candidate.value("digest", std::string("00000000")).substr(0, 8);
        const std::filesystem::path ver_dir = versions_root / ver_id;
        std::filesystem::create_directories(ver_dir / "files", vec);
        for (const auto& item : staged.items()) {
            if (!item.value().is_string()) continue;
            const std::filesystem::path dst = ver_dir / "files" / item.key();
            std::filesystem::create_directories(dst.parent_path(), vec);
            std::ofstream vout(dst, std::ios::binary | std::ios::trunc);
            if (vout) vout << item.value().get<std::string>();
        }
        std::ofstream mout(ver_dir / "manifest.json", std::ios::binary | std::ios::trunc);
        if (mout) {
            mout << nlohmann::json({
                {"id", ver_id},
                {"seq", next_seq},
                {"kind", kind},
                {"files", written},
                {"digests", written_digests},
                {"draft_revision", session.draft.revision}
            }).dump(2);
        }
        session.last_commit["version_id"] = ver_id;
    }
    session.graph_stale = true;  // the session's snapshots predate the source
    session.candidate = nlohmann::json::object();
    session.candidate_plan = nlohmann::json::object();
    // The commit is a fact about the working tree, not about the draft: writing it to the store is
    // what lets a later reopen still offer a revert (and still know where the backups are).
    std::string persist_error;
    if (!PersistSession(session, &persist_error))
        return Refused("commit",
                       "the edit was written but the session could not record it: " + persist_error,
                       ErrorCode::io_error);

    auto result = Success("commit",
                          {{"committed", written},
                           {"backup_directory", backup_root.string()},
                           {"verified_after_write", true},
                           {"note", "the source now carries the edit; reopen the session to "
                                    "elaborate the new graph"}});
    result.revision.snapshot_id = session.snapshot.id;
    result.revision.draft_revision = session.draft.revision;
    return result;
}

OperationResult GraphEditEngine::ListVersions(const SessionHandle& handle) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end()) return Refused("versions", "unknown graph-edit session");
    if (!HandleMatches(found->second, handle)) return Refused("versions", "session handle mismatch");
    const std::filesystem::path versions_root =
        std::filesystem::path(found->second.handle.work_directory) / "versions";
    nlohmann::json list = nlohmann::json::array();
    std::error_code ec;
    if (std::filesystem::exists(versions_root, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(versions_root, ec)) {
            if (!entry.is_directory()) continue;
            std::ifstream min(entry.path() / "manifest.json", std::ios::binary);
            if (!min) continue;
            nlohmann::json m = nlohmann::json::parse(min, nullptr, false);
            if (m.is_object()) list.push_back(std::move(m));
        }
    }
    std::sort(list.begin(), list.end(), [](const nlohmann::json& a, const nlohmann::json& b) {
        return a.value("seq", 0) > b.value("seq", 0);
    });
    return Success("versions", {{"versions", list}});
}

OperationResult GraphEditEngine::GetFailedSaveState(const SessionHandle& handle) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end()) return Refused("failed-save", "unknown graph-edit session");
    const std::filesystem::path fpath =
        std::filesystem::path(found->second.handle.work_directory) / "failed_save.json";
    std::ifstream in(fpath, std::ios::binary);
    if (!in) return Success("failed-save", {{"has_failed_save", false}});
    nlohmann::json doc = nlohmann::json::parse(in, nullptr, false);
    if (!doc.is_object()) return Success("failed-save", {{"has_failed_save", false}});
    doc["has_failed_save"] = true;
    return Success("failed-save", doc);
}

OperationResult GraphEditEngine::RestoreVersion(const SessionHandle& handle, const std::string& version_id,
                                                CancellationToken* cancel) {
    std::filesystem::path ver_files;
    std::filesystem::path project_root;
    std::vector<std::string> files_to_restore;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->sessions.find(handle.id);
        if (found == impl_->sessions.end()) return Refused("restore-version", "unknown graph-edit session");
        if (!HandleMatches(found->second, handle)) return Refused("restore-version", "session handle mismatch");
        auto& session = found->second;
        const std::filesystem::path ver_dir =
            std::filesystem::path(session.handle.work_directory) / "versions" / version_id;
        ver_files = ver_dir / "files";
        std::ifstream min(ver_dir / "manifest.json", std::ios::binary);
        if (!min) return Refused("restore-version", "version '" + version_id + "' not found", ErrorCode::invalid_request);
        nlohmann::json manifest = nlohmann::json::parse(min, nullptr, false);
        if (!manifest.is_object()) return Refused("restore-version", "corrupt version manifest");
        for (const auto& f : manifest.value("files", nlohmann::json::array())) {
            if (f.is_string()) files_to_restore.push_back(f.get<std::string>());
        }
        nlohmann::json cfgJson, cfgFiles;
        std::string cfgErr;
        if (LoadProjectSources(session.handle.project_config_path, &cfgJson, &cfgFiles, &cfgErr)) {
            project_root = ResolveProjectRoot(std::filesystem::u8path(session.handle.project_config_path), cfgJson);
        } else {
            project_root = std::filesystem::path(session.handle.project_config_path).parent_path();
        }
        for (const auto& rel : files_to_restore) {
            std::ifstream src(ver_files / rel, std::ios::binary);
            if (!src) return Refused("restore-version", "missing snapshot file '" + rel + "'");
            const std::string bytes((std::istreambuf_iterator<char>(src)), std::istreambuf_iterator<char>());
            const std::filesystem::path dst = project_root / rel;
            const std::filesystem::path tmp = dst.string() + ".sigflow.tmp";
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return Refused("restore-version", "cannot write '" + rel + "'");
            out << bytes;
            out.close();
            std::error_code ec;
            std::filesystem::rename(tmp, dst, ec);
            if (ec) {
                std::filesystem::copy_file(tmp, dst, std::filesystem::copy_options::overwrite_existing, ec);
                std::filesystem::remove(tmp, ec);
                if (ec) return Refused("restore-version", "cannot replace '" + rel + "'");
            }
        }
        std::error_code ec;
        std::filesystem::remove(std::filesystem::path(session.handle.work_directory) / "failed_save.json", ec);
        session.opened = false;
    }
    OperationResult reopened = OpenImpl(handle, cancel, std::chrono::milliseconds{0});
    reopened.operation_id = "restore-version";
    return reopened;
}

OperationResult GraphEditEngine::ApplyPortIntent(const SessionHandle& handle,
                                               const nlohmann::json& options,
                                               nlohmann::json* steps) {
    nlohmann::json trace = nlohmann::json::array();
    const auto note = [&trace](const std::string& step, bool ok, const std::string& detail) {
        trace.push_back({{"step", step}, {"ok", ok}, {"detail", detail}});
    };

    const auto state = State(handle, false);
    if (!state.ok) {
        note("state", false, state.error.message);
        if (steps != nullptr) *steps = trace;
        return state;
    }
    note("state", true, {});

    const auto candidate = BuildCandidate(handle, options, state.revision);
    if (!candidate.ok) {
        note("candidate", false, candidate.error.message);
        if (steps != nullptr) *steps = trace;
        return candidate;
    }
    note("candidate", true, {});
    if (!candidate.payload.contains("candidate"))
        return Refused("apply", "the candidate payload carries no plan", ErrorCode::internal_error);

    const auto verified = VerifyWriteback(handle, candidate.revision);
    if (!verified.ok) {
        note("verify", false, verified.error.message);
        if (steps != nullptr) *steps = trace;
        return verified;
    }
    const auto verification = verified.payload.value("verification", nlohmann::json::object());
    const bool verified_for_write =
        (verification.value("verification_kind", "") == "structural_comparison" &&
         verification.value("structural_match", false)) ||
        (verification.value("verification_kind", "") == "elaboration_only" &&
         verification.value("elaboration_ok", false));
    note("verify", verified_for_write,
         verified_for_write ? std::string{} : std::string("the edit did not pass its required verification"));
    if (!verified_for_write) {
        // Refuse writes when the candidate fails its declared structural or elaboration check.
        if (steps != nullptr) *steps = trace;
        return Refused("apply",
                       "the edit failed its required structural or elaboration check; nothing was written",
                       ErrorCode::conflict);
    }

    const auto committed = Commit(handle, nlohmann::json::object(), verified.revision);
    if (!committed.ok) {
        note("commit", false, committed.error.message);
        if (steps != nullptr) *steps = trace;
        return committed;
    }
    note("commit", true, {});

    const auto reloaded = Reload(handle);
    if (!reloaded.ok) {
        note("reload", false, reloaded.error.message);
        if (steps != nullptr) *steps = trace;
        return reloaded;
    }
    note("reload", true, {});

    auto result = Success("apply", {{"steps", trace},
                                    {"note", "planned, verified, committed and reloaded"}});
    result.revision = reloaded.revision;
    if (steps != nullptr) *steps = trace;
    return result;
}

OperationResult GraphEditEngine::RevertLastCommit(const SessionHandle& handle, CancellationToken*) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end() || !found->second.opened)
        return Refused("revert", "session is not open");
    if (!HandleMatches(found->second, handle))
        return Refused("revert", "session handle does not match its owner");
    auto& session = found->second;
    const nlohmann::json commit = session.last_commit;
    if (commit.is_null() || !commit.is_object() || commit.empty())
        return Refused("revert", "this session has no commit to revert", ErrorCode::invalid_request);
    const std::string backup_root = commit.value("backup_directory", std::string{});
    const nlohmann::json files = commit.value("files", nlohmann::json::array());
    if (backup_root.empty() || !files.is_array() || files.empty())
        return Refused("revert", "the commit recorded no backups to restore", ErrorCode::io_error);

    nlohmann::json cfgJson, cfgFiles;
    std::string cfgErr;
    const std::filesystem::path project_root =
        LoadProjectSources(session.handle.project_config_path, &cfgJson, &cfgFiles, &cfgErr)
            ? ResolveProjectRoot(std::filesystem::u8path(session.handle.project_config_path), cfgJson)
            : std::filesystem::path(session.handle.project_config_path).parent_path();
    // Read every backup first: if one is missing, nothing has been written yet.
    std::vector<std::pair<std::string, std::string>> restorations;
    for (const auto& item : files) {
        if (!item.is_string()) continue;
        const std::string relative = item.get<std::string>();
        std::ifstream in(std::filesystem::path(backup_root) / relative, std::ios::binary);
        if (!in)
            return Refused("revert", "the backup of '" + relative + "' is missing",
                           ErrorCode::io_error);
        restorations.emplace_back(
            relative, std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }
    // Then check every file still holds what this commit wrote. If it does not, someone has edited
    // since, and reverting would throw that away without asking.
    const nlohmann::json written = commit.value("written", nlohmann::json::object());
    for (const auto& item : restorations) {
        const std::filesystem::path target = project_root / item.first;
        std::ifstream in(target, std::ios::binary);
        if (!in) return Refused("revert", "cannot read '" + item.first + "'", ErrorCode::io_error);
        const std::string current((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (current == item.second) continue;               // already back where it started
        if (written.contains(item.first) && written.at(item.first).is_string() &&
            Sha256Hex(current) == written.at(item.first).get<std::string>())
            continue;                                       // still exactly what the commit wrote
        return Refused("revert",
                       "'" + item.first + "' changed after the commit; reverting would discard "
                       "that change",
                       ErrorCode::conflict);
    }
    nlohmann::json restored = nlohmann::json::array();
    for (const auto& item : restorations) {
        std::ofstream out(project_root / item.first, std::ios::binary);
        if (!out) return Refused("revert", "cannot write '" + item.first + "'", ErrorCode::io_error);
        out << item.second;
        if (!out.good())
            return Refused("revert", "writing '" + item.first + "' failed", ErrorCode::io_error);
        restored.push_back(item.first);
    }
    session.last_commit = nlohmann::json::object();
    session.graph_stale = true;
    std::string persist_error;
    if (!PersistSession(session, &persist_error))
        return Refused("revert",
                       "the sources were restored but the session could not record it: " + persist_error,
                       ErrorCode::io_error);

    auto result = Success("revert", {{"reverted", restored},
                                     {"note", "the sources are back to the state before the commit; "
                                              "reload to elaborate them"}});
    result.revision.snapshot_id = session.snapshot.id;
    result.revision.draft_revision = session.draft.revision;
    return result;
}

OperationResult GraphEditEngine::Recover(const SessionHandle& handle) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->sessions.find(handle.id);
    if (found == impl_->sessions.end())
        return Refused("recover", "session is not registered");
    if (!HandleMatches(found->second, handle))
        return Refused("recover", "session handle does not match its owner");
    const std::filesystem::path project_root =
        std::filesystem::path(handle.project_config_path).parent_path();
    const nlohmann::json report =
        RecoverTransactions(handle.work_directory, project_root.string());
    auto result = Success("recover", report);
    result.revision.snapshot_id = found->second.snapshot.id;
    result.revision.draft_revision = found->second.draft.revision;
    return result;
}

const char* ToString(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::none: return "none";
    case ErrorCode::invalid_request: return "invalid_request";
    case ErrorCode::incompatible_api: return "incompatible_api";
    case ErrorCode::stale_revision: return "stale_revision";
    case ErrorCode::conflict: return "conflict";
    case ErrorCode::unsupported: return "unsupported";
    case ErrorCode::not_implemented: return "not_implemented";
    case ErrorCode::io_error: return "io_error";
    case ErrorCode::internal_error: return "internal_error";
    }
    return "internal_error";
}

const char* ToString(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::debug: return "debug";
    case LogLevel::info: return "info";
    case LogLevel::warning: return "warning";
    case LogLevel::error: return "error";
    }
    return "error";
}

void to_json(nlohmann::json& json, const SessionRequest& value) {
    json = {{"schema", value.schema}, {"api_version", value.api_version},
            {"project_config_path", value.project_config_path},
            {"work_directory", value.work_directory}};
}
void from_json(const nlohmann::json& json, SessionRequest& value) {
    RequireSchema(json, kRequestSchema);
    value.schema = json.at("schema").get<std::string>();
    value.api_version = json.at("api_version").get<std::uint32_t>();
    value.project_config_path = json.at("project_config_path").get<std::string>();
    value.work_directory = json.at("work_directory").get<std::string>();
}
void to_json(nlohmann::json& json, const SessionHandle& value) {
    json = {{"schema", kSessionSchema}, {"api_version", value.api_version},
            {"id", value.id}, {"project_config_path", value.project_config_path},
            {"work_directory", value.work_directory}};
}
void from_json(const nlohmann::json& json, SessionHandle& value) {
    RequireSchema(json, kSessionSchema);
    value.api_version = json.at("api_version").get<std::uint32_t>();
    value.id = json.at("id").get<std::string>();
    value.project_config_path = json.at("project_config_path").get<std::string>();
    value.work_directory = json.at("work_directory").get<std::string>();
}
void to_json(nlohmann::json& json, const RevisionToken& value) {
    json = {{"schema", kRevisionSchema}, {"snapshot_id", value.snapshot_id},
            {"draft_revision", value.draft_revision},
            {"candidate_hash", value.candidate_hash}};
}
void from_json(const nlohmann::json& json, RevisionToken& value) {
    RequireSchema(json, kRevisionSchema);
    value.snapshot_id = json.at("snapshot_id").get<std::string>();
    value.draft_revision = json.at("draft_revision").get<std::uint64_t>();
    value.candidate_hash = json.at("candidate_hash").get<std::string>();
}
void to_json(nlohmann::json& json, const EngineError& value) {
    json = {{"code", ToString(value.code)}, {"message", value.message},
            {"object_id", value.object_id}, {"details", value.details}};
}
void from_json(const nlohmann::json& json, EngineError& value) {
    value.code = ParseErrorCode(json.at("code").get<std::string>());
    value.message = json.at("message").get<std::string>();
    value.object_id = json.value("object_id", std::string{});
    value.details = json.value("details", nlohmann::json::object());
}
void to_json(nlohmann::json& json, const OperationResult& value) {
    json = {{"schema", kResultSchema}, {"api_version", value.api_version},
            {"ok", value.ok}, {"operation_id", value.operation_id},
            {"revision", value.revision}, {"payload", value.payload},
            {"error", value.error}};
}
void from_json(const nlohmann::json& json, OperationResult& value) {
    RequireSchema(json, kResultSchema);
    value.api_version = json.at("api_version").get<std::uint32_t>();
    value.ok = json.at("ok").get<bool>();
    value.operation_id = json.at("operation_id").get<std::string>();
    value.revision = json.at("revision").get<RevisionToken>();
    value.payload = json.value("payload", nlohmann::json::object());
    value.error = json.at("error").get<EngineError>();
}
void to_json(nlohmann::json& json, const EngineState& value) {
    json = {{"schema", value.schema}, {"api_version", value.api_version},
            {"session_id", value.session_id}, {"revision", value.revision},
            {"payload", value.payload}};
}
void from_json(const nlohmann::json& json, EngineState& value) {
    RequireSchema(json, kStateSchema);
    value.schema = json.at("schema").get<std::string>();
    value.api_version = json.at("api_version").get<std::uint32_t>();
    value.session_id = json.at("session_id").get<std::string>();
    value.revision = json.at("revision").get<RevisionToken>();
    value.payload = json.value("payload", nlohmann::json::object());
}

bool IsCurrentTask(const TaskStamp& completed, const TaskStamp& current,
                   const CancellationToken* cancellation) noexcept {
    if (cancellation && cancellation->IsCancelled()) return false;
    return completed.session_id == current.session_id &&
           completed.revision.snapshot_id == current.revision.snapshot_id &&
           completed.revision.draft_revision == current.revision.draft_revision &&
           completed.revision.candidate_hash == current.revision.candidate_hash;
}

}  // namespace sigflow::graph_edit
