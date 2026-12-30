#include <wx/datetime.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/filename.h> 
#include <wx/sstream.h>
#include <wx/aui/aui.h>
#include <wx/progdlg.h>
#include <wx/filedlg.h>
#include <wx/textdlg.h>
#include <wx/textctrl.h>
#include <wx/listbox.h>
#include <wx/button.h>
#include <wx/statline.h>
#include <wx/filefn.h>
#include <wx/stc/stc.h>
#include <wx/stdpaths.h>
#include <wx/aui/tabart.h>
#include <wx/app.h>
#include <wx/simplebook.h>
#include <wx/splitter.h>
#include "ui/UiWorkspaceSplitter.h"
// 选择证据的有界投影是纯 C++ 模块：无论 EDU Agent 是否开启都能编译（裁剪口径只有一份）。
#include "agent/gui/AgentSelectionContext.h"
#if defined(SIGFLOW_BUILD_EDU_AGENT)
#include "agent/AgentDashboardController.h"
#include "agent/gui/AgentDashboardDialog.h"
#include "agent/gui/AgentFormCoordinator.h"
#include "agent/gui/AgentReportSelection.h"
#include "agent/gui/AgentWorkspace.h"
#include "agent/gui/AgentWorkspaceHost.h"
#include "agent/gui/AgentWireProjection.h"
#ifndef SIGFLOW_CORE_BUILD
#include "eda-agent-gateway/RtlSimGatewayService.h"
#include "eda-rtl-project/RtlProjectService.h"
#endif
#endif
#include <wx/utils.h>
#include <wx/process.h>
#include <wx/timer.h>
#include <wx/weakref.h>
#include <wx/config.h>
#include <wx/accel.h>

#include "platform/Log.h"
#ifdef __WXMSW__
// T-620：WM_GETDLGCODE 查询（判断某个控件是否自己要 Tab；AdvanceKeyboardFocus 用）。
// 位置刻意放在 platform/Log.h 之后：windows.h 已按该头文件的 WIN32_LEAN_AND_MEAN 约定先引入，
// wrapwin.h 只补充 STRICT/NOMINMAX 与 winundef，不会改变既有包含顺序。
#include <wx/msw/wrapwin.h>
#endif
#include "platform/PlatformPaths.h"
#include "ui/UiTheme.h"
#include "virtual/VirtualBoardPanel.h"
#include "virtual/VirtualBoardFloatFrame.h"
#include "virtual/VirtualUartPanel.h"
#include "virtual/VirtualTeachingPanel.h"
#include "virtual/FaultInjectionPanel.h"
#ifndef SIGFLOW_CORE_BUILD
#include "verification/VerificationCenterPanel.h"
#include "verification/VerificationArtifacts.h"
#endif
#include <wx/display.h>  // T-660：wxDisplay / wxDisplay::GetClientArea（工作区校验 PLT-010）
#include "ui/UiFocusTrace.h"
#include "ui/UiToolBarKeyboard.h"
#include "CanvasPanel.h"  // T-340：状态栏需要读取当前画布的 Grid / Zoom（CMP-072）
#include "ui/EditorChrome.h"
#include "ui/UiLayoutPicker.h"
#include "eda-core/Toolchain.h"
#include "eda-platform/Platform.h"
#include "eda-platform/Sha256.h"
#include <eda/api/toolchain.hpp>
#include <filesystem>
#include <fstream>

using sigflow::platform::JoinPath;

#include <cstring>
#include <cstdarg>
#include <algorithm>
#include <memory>
#include <limits>
#include <mutex>
#include <functional>
#include <chrono>
#include <random>
#include <thread>

#include "MainFrame.h"
#include "fpga/ArtifactValidator.h"
#include "fpga/FpgaPackService.h"
#include "jobs/JobService.h"
#include "MainMenuBar.h"
#include "FpgaYosysRuntime.h"
#include "FpgaYosysExecutor.h"
#include "FpgaYosysScriptGenerator.h"
#include "FpgaSynthesisJob.h"
#include "fpga/FpgaYosysLogParser.h"
#include "fpga/FpgaYosysReport.h"
#include "fpga/FpgaToolWindow.h"
#include "debug/TraceBridgeWindow.h"
#include "debug/DebugContractConfigWindow.h"
#include "debug/DebugAcquisition.h"
#include "debug/CaptureRunService.h"
#include "debug/DeviceControl.h"
#include "debug/TransportBackend.h"
#include "debug/DebugSession.h"
#include "debug/TraceBridgeBuildPreflight.h"
#include "debug/DebugOverlayBuilder.h"
#include "debug/DebugNetlistValidator.h"
#include "debug/DebugFingerprint.h"
#include "debug/DebugMappingBuilder.h"
#include "debug/SerialTransport.h"
#include "debug/FtdiTransport.h"
#include "ToolboxPanel.h"  
#include "CanvasModel.h"
#include "my_log.h"
#include "CanvasNoteBook.h"
#include "VerilogStructuring.h"
#include "VerilogManager.h"
#include "fpga/NextpnrLogParser.h"
#include "fpga/NextpnrReport.h"
#include "fpga/CstValidator.h"
#include "fpga/NextpnrExecutor.h"
#include "fpga/NextpnrJob.h"
#include "Simulation/GuiSimulationJobProvider.h"
#include "VcdWaveformBackend.h"

extern std::vector<SecondElement> g_elements;
extern "C" TSLanguage* tree_sitter_verilog();

#include "MainFrameInternal.h"
using namespace sigflow_mainframe_detail;

#if defined(SIGFLOW_BUILD_EDU_AGENT)
void MainFrame::SetAgentPagePanesHidden(bool hidden)
{
    if (hidden) {
        // Whole-page Agent mode: the three business docks step aside, the rail
        // (mode selector) and the app toolbar/menu/status stay.
        for (const char* name : {"left_sidebar", "right_sidebar", "bottom_tabs"}) {
            SetPaneVisible(name, false);
        }
    } else {
        // Restore exactly what the persisted layout state says, never a guess.
        SetPaneVisible("left_sidebar", m_layoutState.left);
        SetPaneVisible("right_sidebar", m_layoutState.right);
        SetPaneVisible("bottom_tabs", m_layoutState.bottom);
    }
    m_auiMgr.Update();
}

bool MainFrame::ShowAgentWorkspace(bool show)
{
    return SetAgentForm(show ? agent::gui::AgentForm::Center
                             : agent::gui::AgentForm::None);
}

bool MainFrame::SetAgentForm(agent::gui::AgentForm form)
{
    if (m_agentWorkspaceHost == nullptr || !m_agentForms) {
        return false;
    }
    if (form != agent::gui::AgentForm::None && m_agentWorkspace == nullptr) {
        // One instance for this frame: no form switch ever recreates the editor,
        // canvas, Agent model or draft. Existing teaching commands stay intact.
        m_agentWorkspace = new agent::gui::AgentWorkspace(
            m_agentWorkspaceHost, [this] { SetAgentForm(agent::gui::AgentForm::None); });
        // AGUI-T09: the in-page rail/head form buttons drive this same coordinator;
        // no second coordinator or second workspace is ever created.
        m_agentWorkspace->SetFormRequestHandler(
            [this](agent::gui::AgentForm requested) { return SetAgentForm(requested); });
        m_agentWorkspace->SetReportSelectionHandler([this] { SelectAgentReport(); });
        m_agentWorkspace->SetDashboardHandler([this] { OpenAgentDashboard(); });
        m_agentForms->Attach(m_agentWorkspace);
        SyncAgentWorkspace();
    }
    if (!m_agentForms->SetPresentation(form)) {
        return false;
    }
    return true;
}

wxString MainFrame::AgentServiceSummary()
{
    wxString text = wxString::FromUTF8("Agent 服务：未启用");
    if (m_agentSidecar) {
        const auto status = m_agentSidecar->status();
        wxString state = "stopped";
        switch (status.state) {
            case AgentServiceController::State::Disabled: state = "disabled"; break;
            case AgentServiceController::State::Starting: state = "starting"; break;
            case AgentServiceController::State::Ready: state = "ready"; break;
            case AgentServiceController::State::BackingOff: state = "backing-off"; break;
            case AgentServiceController::State::Failed: state = "failed"; break;
            case AgentServiceController::State::Stopped: break;
        }
        // Concatenate instead of a narrow "%s" format: a UTF-8 format literal
        // plus a const char* argument crashes inside wx 3.2.11's format-string
        // wide conversion on this MinGW build (SIGSEGV in wxLongLongNative).
        text = wxString::FromUTF8("Agent 服务：") + state;
        if (!status.message.empty()) {
            text += "\n" + wxString::FromUTF8(status.message.c_str());
        }
        if (status.port > 0) {
            text += wxString::FromUTF8(" · 端口 ") + wxString::Format("%d", status.port);
        }
    }
    const Json::Value& model = m_agentCapabilities["model"];
    if (model.isObject()) {
        const bool available = model["available"].isBool() && model["available"].asBool();
        text += wxString::FromUTF8("\n模型：") +
                (available ? wxString::FromUTF8("可用") : wxString::FromUTF8("规则模式"));
        if (model["model"].isString() && !model["model"].asString().empty()) {
            text += wxString::FromUTF8(" · ") +
                    wxString::FromUTF8(model["model"].asString().c_str());
        }
        if (model["reason"].isString() && !model["reason"].asString().empty()) {
            text += "\n" + wxString::FromUTF8(model["reason"].asString().c_str());
        }
    } else {
        text += wxString::FromUTF8("\n模型状态：尚未读取");
    }
    return text;
}

void MainFrame::OpenAgentDashboard()
{
    if (m_agentDashboard != nullptr) return;
    if (!m_agentDashboardController) {
        m_agentDashboardController = std::make_unique<agent::AgentDashboardController>(
            [this](const agent::AgentDashboardController::Snapshot& snapshot) {
                // The controller runs on a worker; every UI touch is marshalled.
                wxTheApp->CallAfter([this, snapshot] {
                    if (m_agentDashboard == nullptr) return;
                    if (snapshot.generation != m_agentClientGeneration) {
                        m_agentDashboard->CancelQuery(
                            wxString::FromUTF8("Agent 服务已重启，请重新查询。"));
                        return;
                    }
                    if (snapshot.usageOk) {
                        m_agentDashboard->ShowUsage(snapshot.usage);
                    } else {
                        m_agentDashboard->ShowUsageFailure(snapshot.usageErrorCode,
                                                           snapshot.usageErrorMessage);
                    }
                    if (snapshot.balanceOk) {
                        m_agentDashboard->ShowBalance(snapshot.balance);
                    } else {
                        m_agentDashboard->ShowBalanceFailure(snapshot.balanceErrorCode,
                                                             snapshot.balanceErrorMessage);
                    }
                    m_agentDashboard->EndQuery();
                });
            });
    }

    const auto restartSidecar = [this] {
        if (!m_agentSidecar) return;
        m_agentSidecar->Stop();
        m_agentSidecar->SetModelSettings(m_agentModelSettings.apiKey, m_agentModelSettings.model,
                                         m_agentModelSettings.baseUrl);
        m_agentSidecar->Start();
    };

    agent::gui::AgentDashboardDialog::Host host;
    host.settings = [this] { return m_agentModelSettings; };
    host.ready = [this] { return m_agentSidecar && m_agentSidecar->ready(); };
    host.restartPossible = [this] {
        return m_agentSidecar &&
               m_agentSidecar->status().state != AgentServiceController::State::Disabled;
    };
    host.serviceState = [this] {
        if (!m_agentSidecar) return wxString::FromUTF8("stopped");
        switch (m_agentSidecar->status().state) {
            case AgentServiceController::State::Disabled: return wxString::FromUTF8("disabled");
            case AgentServiceController::State::Starting: return wxString::FromUTF8("starting");
            case AgentServiceController::State::Ready: return wxString::FromUTF8("ready");
            case AgentServiceController::State::BackingOff: return wxString::FromUTF8("backing-off");
            case AgentServiceController::State::Failed: return wxString::FromUTF8("failed");
            case AgentServiceController::State::Stopped: break;
        }
        return wxString::FromUTF8("stopped");
    };
    host.modelAvailable = [this] {
        const Json::Value& model = m_agentCapabilities["model"];
        return model.isObject() && model["available"].isBool() && model["available"].asBool();
    };
    host.serviceText = [this] { return AgentServiceSummary(); };
    host.save = [this, restartSidecar](const agent::ModelSettings& settings, std::string* error) {
        if (!agent::AgentModelSettings::Save(eda::platform::AppDataRoot(), settings, error)) {
            return false;
        }
        m_agentModelSettings = agent::AgentModelSettings::Load(eda::platform::AppDataRoot());
        restartSidecar();
        return true;
    };
    host.clear = [this, restartSidecar](std::string* error) {
        if (!agent::AgentModelSettings::Clear(eda::platform::AppDataRoot(), error)) return false;
        m_agentModelSettings = agent::AgentModelSettings::Load(eda::platform::AppDataRoot());
        restartSidecar();
        return true;
    };
    host.refresh = [this]() -> bool {
        if (!m_agentSidecar || !m_agentSidecar->ready() || !m_agentApiClient) return false;
        return m_agentDashboardController->Start(m_agentApiClient, m_agentClientGeneration);
    };

    auto* dialog = new agent::gui::AgentDashboardDialog(this, std::move(host));
    m_agentDashboard = dialog;
    dialog->ShowModal();
    m_agentDashboard = nullptr;
    dialog->Destroy();
}

// The coordinator reports every accepted form change here; only MainFrame knows
// the AUI docks, so pane visibility is applied in exactly one place.
void MainFrame::ApplyAgentFormState()
{
    if (!m_agentForms) return;
    const auto form = m_agentForms->CurrentForm();
    const bool fullPage = m_agentForms->IsFullPage();
    m_agentPageActive = fullPage;

    // AGUI-T09: both form-button groups (rail + in-page aw-head) are pressed from
    // this single coordinator state; they never keep their own copy.
    if (m_agentWorkspace != nullptr) m_agentWorkspace->SetFormState(form);

    if (form == agent::gui::AgentForm::Float || form == agent::gui::AgentForm::Pet) {
        // Detached Agent hosts leave the main window on the third (canvas/toolbox)
        // entry. Do not dispatch wxEVT_TOOL here: that handler is user navigation.
        m_lastWorkbenchRailId = ID_TBOX;
        if (auto* book = dynamic_cast<wxSimplebook*>(m_agentWorkbenchBook)) book->ChangeSelection(2);
        auto& pane = m_auiMgr.GetPane("left_sidebar");
        if (pane.IsOk()) pane.Caption("Component Library");
    }

    if (m_agentRail != nullptr) {
        // Exactly one selected entry, whichever way the form was reached.
        m_agentRail->ToggleTool(ID_PROJ, !fullPage && m_lastWorkbenchRailId == ID_PROJ);
        m_agentRail->ToggleTool(ID_FLOW, !fullPage && m_lastWorkbenchRailId == ID_FLOW);
        m_agentRail->ToggleTool(ID_TBOX, !fullPage && m_lastWorkbenchRailId == ID_TBOX);
        m_agentRail->ToggleTool(ID_AGENT, fullPage);
        m_agentRail->Refresh();
    }

    if (fullPage) {
        SetAgentPagePanesHidden(true);
        return;
    }
    // Leaving Center/Dock, or entering Float/Pet: the docks come back from the
    // saved preference (never from a guess), float/pet then overlay the page.
    m_lastResponsiveWidthDip = -1;  // force the responsive pass to re-run
    ApplyLayoutVisibility();
    ApplyResponsiveLayout();
    // Native children hidden by the Agent page need their final AUI geometry
    // and an invalidation even when the host itself did not change size.
    m_auiMgr.Update();
    Layout();
    if (m_agentWorkspaceHost) m_agentWorkspaceHost->SendSizeEvent();
    Refresh(false);
    Update();
    (void)form;
}

bool MainFrame::IsAgentWorkspaceShown() const
{
    return m_agentForms && m_agentForms->IsPresented();
}

int MainFrame::AgentRailToolId() const { return ID_AGENT; }

void MainFrame::ConfigureAgentProjectStorage()
{
    if (!m_agentGateway || m_currentProjectPath.IsEmpty()) return;
    const std::filesystem::path projectRoot(sigflow::platform::Utf8Path(m_currentProjectPath));
    const std::filesystem::path agentRoot = projectRoot / ".sigflow" / "agent";
    if (m_composer) {
        const std::string projectKey = eda::platform::StablePathKey(projectRoot);
        if (!m_composer->ConfigureJobStorage(eda::platform::PathToUtf8(agentRoot), projectKey)) {
            if (m_terminalCtrl) {
                m_terminalCtrl->PrintOutput(
                    "[edu-agent] Job storage root was not switched (existing Job records remain active).\n");
            }
        } else {
            if (m_fpgaToolWindow) {
                m_fpgaToolWindow->SetCoreJobService(
                    &m_composer->JobService(),
                    wxString::FromUTF8(m_composer->JobServiceRoot().c_str()));
            }
            if (m_terminalCtrl && !m_composer->JobServiceRootWarning().empty()) {
                m_terminalCtrl->PrintOutput(
                    "[edu-agent] Job storage fallback: " +
                    wxString::FromUTF8(m_composer->JobServiceRootWarning().c_str()) + "\n");
            }
        }
    }
    const wxString grantPath = JoinPath(
        JoinPath(JoinPath(m_currentProjectPath, ".sigflow"), "agent"), "grants.json");
    std::string error;
    if (!m_agentGateway->ConfigureGrantPersistence(
            sigflow::platform::Utf8String(grantPath), error)) {
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                "[edu-agent] Grant persistence unavailable; execution grants are disabled: " +
                wxString::FromUTF8(error.c_str()) + "\n");
        }
    }
}

#ifndef SIGFLOW_CORE_BUILD
void MainFrame::RefreshAgentRtlProject(bool dirty, bool synchronized)
{
    if (!m_agentRtlSimService) return;

    if (!m_agentRtlRegisteredProjectId.empty() &&
        m_agentRtlRegisteredProjectId != m_agentProjectId) {
        m_agentRtlPendingUnregisterProjectId = m_agentRtlRegisteredProjectId;
        if (m_agentRtlSimService->TryUnregisterProject(m_agentRtlPendingUnregisterProjectId)) {
            m_agentRtlPendingUnregisterProjectId.clear();
        }
        m_agentRtlRegisteredProjectId.clear();
    }

    if (dirty || !synchronized || m_agentProjectId.empty() || m_currentProjectPath.IsEmpty()) {
        if (!m_agentProjectId.empty() &&
            m_agentRtlRegisteredProjectId == m_agentProjectId) {
            if (!m_agentRtlSimService->TryUnregisterProject(m_agentProjectId)) {
                m_agentRtlPendingUnregisterProjectId = m_agentProjectId;
            }
            m_agentRtlRegisteredProjectId.clear();
        }
        m_agentRtlClearPending = !m_agentRtlPendingUnregisterProjectId.empty();
        m_agentRtlSyncPending = m_agentRtlClearPending;
        m_agentRtlNetlistFingerprint.clear();
        return;
    }

    const std::string projectPath = sigflow::platform::Utf8String(
        JoinPath(m_currentProjectPath, "sigflow.project"));
    if (!m_agentRtlProjectService || m_agentRtlProjectServicePath != projectPath) {
        auto project = std::make_shared<eda::rtl::RtlProjectService>();
        std::string error;
        if (!project->OpenProject(projectPath, error)) {
            if (m_terminalCtrl) {
                m_terminalCtrl->PrintOutput("[rtl-agent] RTL project index unavailable: " +
                    wxString::FromUTF8(error.c_str()) + "\n");
            }
            m_agentRtlProjectService.reset();
            m_agentRtlProjectServicePath.clear();
            return;
        }
        m_agentRtlProjectService = std::move(project);
        m_agentRtlProjectServicePath = projectPath;
        m_agentRtlNetlistFingerprint.clear();
    } else {
        m_agentRtlProjectService->ReindexIncremental();
    }

    if (!m_agentRtlSimService->TryRegisterProject(m_agentProjectId, *m_agentRtlProjectService)) {
        m_agentRtlSyncPending = true;
        m_agentRtlClearPending = false;
        return;
    }
    m_agentRtlRegisteredProjectId = m_agentProjectId;
    m_agentRtlSyncPending = false;
    m_agentRtlClearPending = false;
}

void MainFrame::RetryAgentRtlProjectSync()
{
    if (!m_agentRtlSimService) return;
    if (!m_agentRtlPendingUnregisterProjectId.empty()) {
        if (m_agentRtlSimService->TryUnregisterProject(m_agentRtlPendingUnregisterProjectId)) {
            m_agentRtlPendingUnregisterProjectId.clear();
        }
    }
    if (!m_agentRtlSyncPending) return;
    if (m_agentRtlClearPending) {
        if (m_agentProjectId.empty() ||
            m_agentRtlSimService->TryUnregisterProject(m_agentProjectId)) {
            m_agentRtlSyncPending = false;
            m_agentRtlClearPending = false;
        }
        return;
    }
    if (m_agentRtlProjectService && !m_agentProjectId.empty() &&
        m_agentRtlSimService->TryRegisterProject(m_agentProjectId, *m_agentRtlProjectService)) {
        m_agentRtlRegisteredProjectId = m_agentProjectId;
        m_agentRtlSyncPending = false;
    }
}
#endif

void MainFrame::OnAgentEventTimer(wxTimerEvent& event)
{
#ifndef SIGFLOW_CORE_BUILD
    RetryAgentRtlProjectSync();
#endif
    if (m_agentGateway) {
        m_agentGateway->PollJobEvents();
        // NG-08：快照保留调度。内部按 5 分钟节流，因此可以跟着 500 ms 定时器一起调用；
        // 活跃 Job/grant 引用与当前 revision 的快照由 Gateway 固定保留。
        m_agentGateway->RunSnapshotRetention(20, 7ull * 24ull * 3600ull);
        if (m_agentContextPending) RefreshAgentDesignContext();
    }
    if (m_agentSidecar) m_agentSidecar->Tick();
    PollAgentCapabilities();
    if (m_teachingSession) m_teachingSession->Tick();
    SyncAgentWorkspace();
    event.Skip();
}

void MainFrame::MarkAgentContextDirty()
{
    m_agentContextPending = true;
}

void MainFrame::RefreshAgentDesignContext()
{
    m_agentContextPending = false;
    if (!m_agentGateway || m_agentProjectId.empty() || m_currentProjectPath.IsEmpty()) return;

    eda::agent::ProjectSnapshotState projectState;
    if (!m_agentGateway->ProjectState(m_agentProjectId, projectState)) return;
    const std::string revision = projectState.request.currentRevision;
    if (revision.empty()) return;

    eda::agent::SelectionContext selection;
    selection.revision = revision;
    selection.dirty = (m_verilogEditor && m_verilogEditor->GetModify()) ||
                      (m_canvas && m_canvas->HasUnsavedChanges());
    std::vector<eda::agent::DesignNodeRecord> nodes;
    std::vector<std::string> selectedNodeIds;

    // 同一份可信事实同时服务两处（一次抽取，两处使用，不各猜一份）：
    //   * Gateway 选择上下文：现有行为不变（未选中时用光标所在行兜底）；
    //   * v1 run 请求的 selection：只认**显式**选中（选中区间 / 画布节点），
    //     未选中就是空证据——不能拿光标行冒充"学生选中的代码"。
    agent::gui::selection::Snapshot captured;
    captured.projectId = m_agentProjectId;
    captured.revision = revision;
    captured.dirty = selection.dirty;

    // 画布选择映射到 SigTree 的稳定 uid。没有可靠 RTL 映射的图形节点标为
    // unsaved_only，允许教学解释但不会成为 snapshot/job 的执行输入。
    if (m_canvas) {
        for (CanvasPanel* panel : m_canvas->cvses) {
            if (!panel) continue;
            const auto& elements = panel->GetSecond();
            for (const SecondElement& element : elements) {
                if (!element.self || element.self->uid == 0) continue;
                eda::agent::DesignNodeRecord node;
                node.nodeId = "canvas-" + std::to_string(element.self->uid);
                node.kind = "instance";
                node.name = sigflow::platform::Utf8String(element.GetIdentifier());
                node.moduleName = sigflow::platform::Utf8String(element.type);
                node.instancePath = node.name;
                node.origin = "schematic";
                node.revision = revision;
                node.unsavedOnly = selection.dirty;
                nodes.push_back(std::move(node));
            }
        }
        if (CanvasPanel* panel = m_canvas->GetSelectedPage()) {
            for (int index : panel->GetSelectedElementIndexes()) {
                const auto& elements = panel->GetSecond();
                if (index < 0 || index >= static_cast<int>(elements.size())) continue;
                const SecondElement& element = elements[static_cast<std::size_t>(index)];
                if (element.self && element.self->uid != 0) {
                    selectedNodeIds.push_back("canvas-" + std::to_string(element.self->uid));
                }
            }
        }
    }
    // 画布节点是 opaque ID（canvas-<uid>），可以单独成为请求证据（无代码片段也算选中）。
    if (!selectedNodeIds.empty()) captured.nodeId = selectedNodeIds.front();

    // 编辑器上下文只携带当前文件的有界行区间。未保存时只生成 buffer excerpt，
    // 不登记 source_ref，确保旧磁盘内容不会被误当成当前教学证据。
    if (m_verilogEditor && !m_verilogEditor->GetCurrentPath().IsEmpty() &&
        !m_currentProjectPath.IsEmpty()) {
        const int textLength = m_verilogEditor->GetTextLength();
        int start = std::clamp(m_verilogEditor->GetSelectionStart(), 0, textLength);
        int end = std::clamp(m_verilogEditor->GetSelectionEnd(), start, textLength);
        // 显式选中的区间边界必须在展开成"当前行"之前记下来。
        const bool explicitRange = end > start;
        int startLine = m_verilogEditor->LineFromPosition(start);
        int endLine = m_verilogEditor->LineFromPosition(std::max(start, end - 1));
        if (!explicitRange) {
            const int lineStart = m_verilogEditor->PositionFromLine(startLine);
            const int lineEnd = m_verilogEditor->GetLineEndPosition(startLine);
            start = std::max(0, lineStart);
            end = std::max(start, lineEnd);
        }
        wxString selectedText = m_verilogEditor->GetTextRange(start, end);
        const std::string selectedUtf8Text = sigflow::platform::Utf8String(selectedText);
        bool selectedTruncated = false;
        const std::string text = ClampUtf8ForAgent(selectedUtf8Text, 64 * 1024,
                                                   selectedTruncated);

        wxFileName fileName(m_verilogEditor->GetCurrentPath());
        wxFileName projectRoot(m_currentProjectPath);
        fileName.MakeRelativeTo(projectRoot.GetFullPath());
        wxString relativeWx = fileName.GetFullPath();
        std::string relative = sigflow::platform::Utf8String(relativeWx);
        std::replace(relative.begin(), relative.end(), '\\', '/');
        const bool relativeSafe = !relative.empty() && relative.rfind("../", 0) != 0 &&
                                  relative != ".." && relative.find(':') == std::string::npos &&
                                  relative.front() != '/';
        if (relativeSafe && endLine >= startLine) {
            const std::string absolutePath = sigflow::platform::Utf8String(
                m_verilogEditor->GetCurrentPath());
            const std::string diskHash = eda::platform::Sha256FileHex(
                sigflow::platform::Utf8Path(absolutePath));
            const wxScopedCharBuffer allUtf8 = m_verilogEditor->GetText().ToUTF8();
            const std::string allText = allUtf8.data() ? std::string(allUtf8.data()) : std::string();
            const std::string bufferHash = eda::platform::Sha256Hex(
                allText.data(), allText.size());
            const std::uint64_t startLine1 = static_cast<std::uint64_t>(startLine + 1);
            const std::uint64_t endLine1 = static_cast<std::uint64_t>(endLine + 1);
            // opaque source_id 由工程相对路径哈希得到：请求里只有这个 ID，绝无路径。
            std::string opaqueSourceId;
            selection.bufferHash = selection.dirty ? bufferHash : std::string();
            if (selection.dirty) {
                eda::agent::BufferExcerpt excerpt;
                excerpt.path = relative;
                excerpt.bufferHash = bufferHash;
                excerpt.startLine = startLine1;
                excerpt.endLine = endLine1;
                excerpt.text = text;
                excerpt.truncated = selectedTruncated;
                selection.bufferExcerpts.push_back(std::move(excerpt));
            } else if (!diskHash.empty()) {
                eda::agent::DesignSourceRef ref;
                opaqueSourceId = "source-" +
                    eda::platform::Sha256Hex(relative.data(), relative.size()).substr(0, 24);
                ref.sourceId = opaqueSourceId;
                ref.path = relative;
                ref.fileHash = diskHash;
                ref.startLine = startLine1;
                ref.endLine = endLine1;
                selection.sourceRefs.push_back(std::move(ref));
            }
            // 只有显式选中才进入 run 请求。未保存缓冲只带 text+dirty（origin=buffer），
            // 且 Resolve/Bound 会再保证它不带 source_id。
            if (explicitRange) {
                captured.text = text;
                captured.truncated = selectedTruncated;
                captured.startLine = startLine1;
                captured.endLine = endLine1;
                if (selection.dirty) captured.bufferHash = bufferHash;
                else captured.sourceId = opaqueSourceId;
            }
        }
    }
    // 无论指纹是否变化都要刷新这份投影：它绑定当前 revision，供提交时冻结。
    m_agentSelection = std::move(captured);
    selection.selectedNodeIds = std::move(selectedNodeIds);

    std::string fingerprint = revision + "|" + (selection.dirty ? "1" : "0") + "|" +
                              selection.bufferHash + "|";
    for (const auto& id : selection.selectedNodeIds) fingerprint += id + ",";
    for (const auto& ref : selection.sourceRefs) {
        fingerprint += ref.sourceId + ":" + std::to_string(ref.startLine) + ":" +
                        std::to_string(ref.endLine) + ",";
    }
    for (const auto& excerpt : selection.bufferExcerpts) {
        fingerprint += excerpt.path + ":" + excerpt.bufferHash + ":" +
                       std::to_string(excerpt.startLine) + ":" + std::to_string(excerpt.endLine) + ",";
    }
    if (fingerprint == m_agentContextFingerprint) return;
    m_agentContextFingerprint = std::move(fingerprint);
    selection.stateVersion = ++m_agentContextStateVersion;
    m_agentGateway->SetDesignNodes(m_agentProjectId, revision, std::move(nodes));
    m_agentGateway->UpdateSelectionContext(m_agentProjectId, selection);
}

void MainFrame::StartTeachingQuestion(const std::string& question)
{
    StartTeachingRequest(question, "explain");
}

void MainFrame::ContinueTeachingHint(const std::string& question)
{
    StartTeachingRequest(question, "hint");
}

void MainFrame::CancelTeachingQuestion()
{
    if (m_teachingSession && m_teachingSession->busy()) m_teachingSession->Cancel();
}

void MainFrame::SyncAgentWorkspace()
{
    if (!m_agentWorkspace) return;
    eda::agent::ProjectSnapshotState projectState;
    agent::gui::submit::Context context;
    if (m_agentGateway && !m_agentProjectId.empty() &&
        m_agentGateway->ProjectState(m_agentProjectId, projectState)) {
        context.projectId = m_agentProjectId;
        context.revision = projectState.request.currentRevision;
    }
    if (!m_agentEvidenceJob.empty() && (context.projectId != m_agentEvidenceProject ||
                                        context.revision != m_agentEvidenceRevision)) {
        if (m_teachingSession && m_teachingSession->HasTeachingRun()) {
            m_teachingSession->TeachingAction("cancel");
            m_teachingSession->InvalidateGeneration(m_agentClientGeneration);
            m_agentWorkspace->Model().BeginLocalCancel();
        }
        if (m_teachingSession) m_teachingSession->DiscardFinalRecords();
        m_agentWorkspace->SetWorkflowActions(false, false, false, false, {});
        m_agentEvidenceJob.clear();
    }
    context.jobId = m_agentEvidenceJob;
    if (m_agentPendingSubmission &&
        (context.projectId != m_agentPendingProject || context.revision != m_agentPendingRevision)) {
        if (m_teachingSession && m_teachingSession->busy()) m_teachingSession->Cancel();
        m_agentPendingSubmission = 0;
    }
    m_agentWorkspace->SetTeachingContext(context);
    if (m_agentCapabilities.isObject()) {
        const auto capabilities = agent::gui::ProjectCapabilities(m_agentCapabilities);
        if (!(m_agentWorkspace->Model().Capabilities() == capabilities))
            m_agentWorkspace->Model().SetCapabilities(capabilities);
    }
    const bool ready = m_agentApiClient && m_agentSidecar && m_agentSidecar->ready();
    if (ready != m_agentWorkspaceReady) {
        m_agentWorkspaceReady = ready;
        if (!ready) {
            m_agentWorkspace->SetSubmitHandler({});
        } else {
            m_agentWorkspace->SetSubmitHandler([this](const agent::gui::submit::Intent& intent) {
                using namespace agent::gui::submit;
                if (!m_agentApiClient || !m_teachingSession || !m_agentSidecar || !m_agentSidecar->ready())
                    return Receipt{ReceiptStatus::NotReady, "教学服务尚未就绪。"};
                if (m_agentWorkspace->Model().DemoMode())
                    return Receipt{ReceiptStatus::NotReady, "请先退出演示，再使用真实教学服务。"};
                if (intent.context.level != "L1" && intent.context.level != "L2" &&
                    intent.context.level != "L3")
                    return Receipt{ReceiptStatus::NotReady, "请选择 L1、L2 或 L3 教学等级。"};
                if (!intent.context.jobId.empty() && intent.context.level != "L1")
                    return Receipt{ReceiptStatus::NotReady, "报告教学从 L1 开始，请用下一步提示逐级继续。"};
                RefreshAgentDesignContext();
                TeachingSessionController::Request request;
                request.projectId = intent.context.projectId;
                request.revision = intent.context.revision;
                request.question = intent.text;
                request.kind = intent.context.kind;
                request.level = intent.context.level;
                request.sourceId = intent.context.sourceId;
                request.nodeId = intent.context.nodeId;
                request.jobId = intent.context.jobId;
                // 普通讲解（explain/hint）必须带上当前 GUI 选中的可信证据；
                // 报告教学由 job_id 决定证据，选择只作定位提示。投影在提交时冻结：
                // 跨工程/跨 revision/非 opaque ID/路径一律被 Resolve 拒绝。
                request.selection = agent::gui::selection::Resolve(
                    m_agentSelection, request.projectId, request.revision);
                if (!m_teachingSession->Start(m_agentApiClient, m_agentClientGeneration, std::move(request)))
                    return Receipt{ReceiptStatus::Busy, "上一条请求尚未结束。"};
                // 已受理：先把问题显示在对话里；结果到达时再原地对账成正式
                // question-<runId>，失败时保留问题并追加可见错误。
                m_agentWorkspace->ShowPendingQuestion(intent.submissionId, intent.text);
                m_agentWorkspace->SetWorkflowActions(false, false, false, false, {});
                m_agentPendingSubmission = intent.submissionId;
                m_agentPendingProject = intent.context.projectId;
                m_agentPendingRevision = intent.context.revision;
                m_agentPendingQuestion = intent.text;
                m_agentWorkspace->SetExternalBusy(true);
                return Receipt{ReceiptStatus::Accepted, intent.context.jobId.empty()
                    ? "正在根据当前工程和选中内容生成讲解。" : "正在核对所选报告并启动教学。"};
            });
            if (!m_agentWorkspace->Model().CurrentLevel().bound())
                m_agentWorkspace->Model().SetLevel(agent::gui::vm::Level::V1("L1"));
        }
    }
    m_agentWorkspace->SetExternalBusy(m_teachingSession && m_teachingSession->busy());
    m_agentWorkspace->SetReportJob(m_agentEvidenceJob, ready && !context.projectId.empty() &&
        !context.revision.empty() && m_teachingSession && !m_teachingSession->busy() &&
        !m_teachingSession->HasTeachingRun());
}

void MainFrame::SelectAgentReport()
{
    if (!m_agentWorkspace || !m_agentGateway || m_agentProjectId.empty() ||
        (m_teachingSession && (m_teachingSession->busy() || m_teachingSession->HasTeachingRun()))) return;
    eda::agent::ProjectSnapshotState state;
    if (!m_agentGateway->ProjectState(m_agentProjectId, state) || state.request.currentRevision.empty()) return;
    const std::string targetProject = m_agentProjectId;
    const std::string targetRevision = state.request.currentRevision;
    const eda::Json data = m_agentGateway->ListProjectJobs(targetProject);
    if (!data.contains("jobs") || !data["jobs"].is_array()) {
        m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("读取报告失败，请重试。"));
        return;
    }
    // 终态报告选择：过滤口径在纯 C++ 模型里（成功/失败/超时/取消/拒绝都可被选择，
    // 只接受当前 revision + 支持的 EDA 能力 + 合法 job_id）。这里只负责渲染与二次校验；
    // 报告内容本身仍由教学服务核验，宿主不读取、不改写任何报告正文。
    const auto entries = agent::gui::reports::SelectTerminalJobs(
        data, targetProject, targetRevision);
    // 列表为空不是“不能用报告”：先给出明确反馈，再保留对话框里的
    // “选中代码讲解（不使用报告）”和“手动输入 Gateway Job ID…”入口。手动输入仍走
    // 原有的 1..128 / [A-Za-z0-9_-] 校验，并在关闭对话框后重新校验 project/revision；
    // 是否存在、是否属于本工程本版本由教学服务核验，宿主不猜、不放宽。
    const bool noSelectableEntries = entries.empty();
    if (noSelectableEntries) {
        m_agentWorkspace->SetWorkflowFeedback(
            wxString::FromUTF8(agent::gui::reports::NoSelectableFeedback().c_str()));
    }
    wxArrayString choices;
    std::vector<std::string> ids;
    choices.Add(wxString::FromUTF8("选中代码讲解（不使用报告）"));
    ids.emplace_back();
    for (const auto& entry : entries) {
        ids.push_back(entry.jobId);
        choices.Add(wxString::FromUTF8(entry.display.c_str()));
    }
    choices.Add(wxString::FromUTF8("手动输入 Gateway Job ID…"));
    const wxString dialogMessage = noSelectableEntries
        ? wxString::FromUTF8("当前工程当前版本没有可列出的终态 Job 报告（成功、失败、超时、取消或拒绝）。"
                             "你仍可以手动输入已知属于当前工程、当前版本的 Gateway Job ID；"
                             "该报告是否存在、是否属于本版本，由教学服务核验。")
        : wxString::FromUTF8("选择当前工程当前版本的终态 Job 报告（成功、失败、超时、取消或拒绝）。报告内容仍会由教学服务核验。");
    wxSingleChoiceDialog dialog(this, dialogMessage,
        wxString::FromUTF8("选择教学证据"), choices);
    if (dialog.ShowModal() != wxID_OK) return;
    const int selected = dialog.GetSelection();
    if (selected < 0) return;
    std::string job;
    if (static_cast<std::size_t>(selected) < ids.size()) job = ids[selected];
    else {
        wxTextEntryDialog manual(this, wxString::FromUTF8("输入当前工程、当前版本的 Gateway Job ID（报告仍会由教学服务核验）。"),
                                 wxString::FromUTF8("输入 Job ID"));
        if (manual.ShowModal() != wxID_OK) return;
        const wxScopedCharBuffer buffer = manual.GetValue().Trim(true).Trim(false).utf8_str();
        job = buffer.data() ? std::string(buffer.data(), buffer.length()) : std::string();
    }
    if (job.size() > 128 || std::any_of(job.begin(), job.end(), [](unsigned char c) {
            return !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '_');
        })) {
        m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("Job ID 格式无效。"));
        return;
    }
    if (m_agentProjectId != targetProject || !m_agentGateway->ProjectState(m_agentProjectId, state) ||
        state.request.currentRevision != targetRevision ||
        (m_teachingSession && (m_teachingSession->busy() || m_teachingSession->HasTeachingRun()))) return;
    m_agentEvidenceJob = job;
    m_agentEvidenceProject = targetProject;
    m_agentEvidenceRevision = targetRevision;
    // 报告教学一律强制从 L1 开始：失败/超时/取消/拒绝报告也不例外。
    if (!job.empty()) m_agentWorkspace->Model().SetLevel(agent::gui::vm::Level::V1("L1"));
    SyncAgentWorkspace();
    std::string message = "已切换为选中代码讲解。";
    if (!job.empty()) {
        std::string stateLabel;
        for (const auto& entry : entries) {
            if (entry.jobId == job) { stateLabel = entry.stateLabel; break; }
        }
        message = "将使用报告 " + job + (stateLabel.empty() ? std::string() : "（" + stateLabel + "）") +
                  " 作为教学证据，报告教学从 L1 开始。";
    }
    m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8(message.c_str()));
}

void MainFrame::PollAgentCapabilities()
{
    if (m_agentCapabilitiesProbe.valid() &&
        m_agentCapabilitiesProbe.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        const auto response = m_agentCapabilitiesProbe.get();
        if (m_agentCapabilitiesGeneration == m_agentClientGeneration && m_agentSidecar &&
            m_agentSidecar->ready() && response.ok() &&
            response.envelope["data"].isObject()) {
            m_agentCapabilities = response.envelope["data"];
            if (m_terminalCtrl != nullptr &&
                m_agentModelReportedGeneration != m_agentCapabilitiesGeneration) {
                const Json::Value& model = m_agentCapabilities["model"];
                if (model.isObject()) {
                    m_agentModelReportedGeneration = m_agentCapabilitiesGeneration;
                    // 只记录来源/连通性/原因，绝不打印密钥或请求正文。
                    m_terminalCtrl->PrintOutput(wxString::Format(
                        "[edu-agent] model settings: configured=%s source=%s model=%s "
                        "connectivity=%s reason=%s\n",
                        model.get("configured", false).asBool() ? "true" : "false",
                        wxString::FromUTF8(model.get("source", "").asString().c_str()),
                        wxString::FromUTF8(model.get("model", "").asString().c_str()),
                        wxString::FromUTF8(model.get("connectivity", "").asString().c_str()),
                        wxString::FromUTF8(model.get("reason", "").asString().c_str())));
                }
            }
        }
        m_agentCapabilitiesNext = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    }
    if (!m_agentCapabilitiesProbe.valid() && !m_agentCapabilities.isObject() &&
        m_agentApiClient && m_agentSidecar && m_agentSidecar->ready() &&
        std::chrono::steady_clock::now() >= m_agentCapabilitiesNext) {
        const auto client = m_agentApiClient;
        m_agentCapabilitiesGeneration = m_agentClientGeneration;
        m_agentCapabilitiesProbe = std::async(std::launch::async, [client] { return client->Capabilities(); });
    }
}

namespace {

/// Translate a controller error code into a learner-facing sentence. Unknown
/// codes keep the backend message verbatim; no invented cause is added.
std::string AgentFailureText(const TeachingSessionController::Result& result)
{
    const std::string& code = result.errorCode;
    std::string text;
    if (code == "CAPABILITY_UNAVAILABLE") text = "当前服务未启用报告教学扩展。";
    else if (code == "GATEWAY_UNAVAILABLE") text = "EDA Gateway 不可用，无法核对当前工程证据。";
    else if (code == "STALE_REVISION") text = "工程版本已变化，请保存并同步后重试。";
    else if (code == "NOT_FOUND") text = "没有找到对应的工程、报告或会话。";
    else if (code == "POLICY_DENIED") text = "该操作被策略拒绝。";
    else if (code == "INVALID_CLIENT_CONFIG") text = "本地请求参数不合法：" + result.errorMessage;
    else if (code == "INVALID_RESPONSE") text = "服务返回了不兼容的数据，已拒绝显示。";
    else if (code == "SERVICE_UNAVAILABLE") text = "教学服务暂时不可用。";
    else if (code == "IDEMPOTENCY_CONFLICT") text = "状态正在更新，请稍后重试。";
    else if (code == "StartRequiresRetry") text = "教学启动未完成，请重试。";
    else if (!result.errorMessage.empty()) text = result.errorMessage;
    else if (!code.empty()) text = code;
    else text = "教学服务没有返回可用结果。";
    // Keep the backend's own detail: it distinguishes persistence/transport,
    // privacy-boundary and teaching-core failures that share HTTP 503.
    if (!result.errorMessage.empty() && text.find(result.errorMessage) == std::string::npos) {
        text += "：后端说明：" + result.errorMessage;
    }
    std::string meta;
    if (!result.errorCode.empty()) meta = result.errorCode;
    if (result.httpStatus >= 400) {
        if (!meta.empty()) meta += "，";
        meta += "HTTP " + std::to_string(result.httpStatus);
    }
    if (!meta.empty()) text += "（" + meta + "）";
    return text;
}

/// Prefer the run's own omitted model reason; fall back to the capabilities
/// snapshot. This is what explains "为什么只有规则卡".
std::string RunModelReason(const Json::Value& data, const Json::Value& capabilities)
{
    if (data["omitted"].isArray()) for (const auto& item : data["omitted"]) {
        if (item.isObject() && item.get("kind", "").asString() == "model_explanation") {
            const std::string reason = item.get("reason", "").asString();
            if (!reason.empty()) return reason;
        }
    }
    const Json::Value& model = capabilities["model"];
    if (!model.isObject()) return {};
    std::string reason = model.get("reason", "").asString();
    const std::string source = model.get("source", "").asString();
    if (!reason.empty() && !source.empty()) {
        reason += "（来源：" + source + "）";
    }
    return reason;
}

/// U2 teaching reasons are fixed codes; map only the known ones.
std::string TeachingReasonText(const std::string& code)
{
    if (code == "model_auth_failed") return "模型鉴权失败（HTTP 401/403），已改用规则讲解。";
    if (code == "model_timeout") return "模型请求超时，已改用规则讲解。";
    if (code == "model_rate_limited") return "模型请求过于频繁（HTTP 429），已改用规则讲解。";
    if (code == "model_unavailable") return "模型服务不可用，已改用规则讲解。";
    if (code == "model_unconfigured") return "未配置模型，已改用规则讲解。";
    if (code == "model_budget_exceeded") return "模型调用预算已用完，已改用规则讲解。";
    if (code == "invalid_output") return "模型输出未通过教学约束，已改用规则讲解。";
    return {};
}

}  // namespace

void MainFrame::HandleAgentResult(const TeachingSessionController::Result& result)
{
    if (!m_agentWorkspace || (!m_agentPendingSubmission && !result.teaching)) return;
    if (result.recordsOnly) {
        eda::agent::ProjectSnapshotState current;
        if (!m_agentGateway || !m_agentGateway->ProjectState(m_agentProjectId, current) ||
            result.generation != m_agentClientGeneration || result.projectId != m_agentProjectId ||
            result.revision != current.request.currentRevision) return;
        auto& model = m_agentWorkspace->Model();
        const auto frozen = model.Inflight();
        if (!frozen || frozen->sessionId != result.sessionId || frozen->runId != result.runId ||
            frozen->projectId != result.projectId || frozen->revision != result.revision ||
            frozen->generation != result.generation) return;
        agent::gui::vm::RunSnapshot snapshot;
        std::string error;
        if (!agent::gui::ProjectTeachingRun(result.data, snapshot, error) ||
            !model.Status().hydrated || snapshot.version != model.Status().version) return;
        const auto applied = model.ApplyRunResult(*frozen, snapshot);
        if (applied != agent::gui::vm::ApplyResult::Applied &&
            applied != agent::gui::vm::ApplyResult::Duplicated) return;
        const bool canRetry = snapshot.record.rawState == "unavailable";
        m_agentWorkspace->SetWorkflowActions(canRetry, false, false, false,
            [this](const std::string&) { RunTeachingAction("refresh_records"); }, true);
        return;
    }
    const auto submission = m_agentPendingSubmission;
    m_agentPendingSubmission = 0;
    m_agentWorkspace->SetExternalBusy(false);
    if (!result.teaching && result.state == TeachingSessionController::Result::State::Cancelled) {
        // 已提出的问题不删除；补一条本地说明，避免看起来像“发出去了但没反应”。
        m_agentWorkspace->ShowLocalFailure(submission, "已停止等待；后端可能仍在处理。");
        m_agentWorkspace->NotifySubmissionFinished(submission, false,
            wxString::FromUTF8("已停止等待；后端可能仍在处理。"));
        return;
    }
    eda::agent::ProjectSnapshotState current;
    if (!m_agentGateway || !m_agentGateway->ProjectState(m_agentProjectId, current) ||
        result.generation != m_agentClientGeneration || result.projectId != m_agentProjectId ||
        result.revision != current.request.currentRevision) {
        m_agentWorkspace->NotifySubmissionFinished(submission, false,
            wxString::FromUTF8("工程或服务已切换，旧结果已丢弃。"));
        return;
    }
    if (result.state == TeachingSessionController::Result::State::Failed) {
        const std::string message = AgentFailureText(result);
        // 没有可信状态时，问题仍留在对话里，并补一条可见的失败原因；
        // 只有未展示过问题（例如非 GUI 入口）才把问题放回草稿，避免重复。
        if (submission && !result.data.isObject()) {
            m_agentWorkspace->ShowLocalFailure(submission, "请求未完成：" + message);
        } else if (submission && m_agentWorkspace->Model().Draft().empty() &&
                   !result.question.empty() && !m_agentWorkspace->HasPendingQuestion(submission)) {
            m_agentWorkspace->Model().SetDraft(result.question);
        }
        if (submission) m_agentWorkspace->NotifySubmissionFinished(submission, false,
            wxString::FromUTF8(message.c_str()));
        else m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8(message.c_str()));
        if (result.teaching && !result.runId.empty() && !result.data.isObject()) {
            // 失败结果没有可信状态：只保留“刷新状态/取消”，不显示恢复入口。
            m_agentWorkspace->SetRecoveryActions(false, false, wxString());
            m_agentWorkspace->SetWorkflowActions(true, false, false, true,
                [this](const std::string& action) { RunTeachingAction(action); });
        }
        if (!result.data.isObject()) return;
        // A real terminal failure may still carry its last committed status.
        if (!result.teaching) return;
    }
    agent::gui::vm::RunSnapshot snapshot;
    std::string error;
    if (!(result.teaching ? agent::gui::ProjectTeachingRun(result.data, snapshot, error)
                          : agent::gui::ProjectV1Run(result.data, snapshot, error))) {
        if (submission) {
            m_agentWorkspace->ShowLocalFailure(submission, "结果未通过显示校验：" + error);
            m_agentWorkspace->NotifySubmissionFinished(submission, false, wxString::FromUTF8(error.c_str()));
        } else {
            m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8(error.c_str()));
        }
        return;
    }
    auto& model = m_agentWorkspace->Model();
    if (result.capabilities.isObject()) model.SetCapabilities(agent::gui::ProjectCapabilities(result.capabilities));
    const auto level = agent::gui::vm::Level::V1(result.level);
    const bool first = model.BoundSessionId() != result.sessionId || model.BoundRunId() != result.runId;
    if (first) {
        if (model.BoundSessionId() == result.sessionId && model.Inflight()) {
            const auto previous = *model.Inflight();
            const auto previousCards = model.Cards();
            for (const auto& card : previousCards) {
                agent::gui::vm::MessageView history;
                history.messageId = "answer-" + previous.runId + "-" + card.cardId;
                history.role = "assistant";
                history.text = card.title + "\n\n" + card.body;
                history.runId = previous.runId;
                history.limitations = card.limitations;
                model.ApplyMessage(previous, std::move(history));
            }
        }
        if (!model.BindSession(result.projectId, result.revision, result.generation, result.sessionId) ||
            !model.BeginRun(result.sessionId, result.runId, level)) {
            if (submission) {
                m_agentWorkspace->ShowLocalFailure(submission, "无法绑定当前教学会话。");
                m_agentWorkspace->NotifySubmissionFinished(submission, false,
                    wxString::FromUTF8("无法绑定当前教学会话。"));
            } else {
                m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("无法绑定当前教学会话。"));
            }
            return;
        }
        // 乐观消息已显示时只对账，不重复追加；老入口没有乐观消息才回退到追加。
        if (!m_agentWorkspace->ReconcilePendingQuestion(submission, result.runId)) {
            agent::gui::vm::MessageView question;
            question.messageId = "question-" + result.runId;
            question.role = "user";
            question.text = result.question.empty() ? m_agentPendingQuestion : result.question;
            question.runId = result.runId;
            model.AppendLocalMessage(std::move(question));
        }
    }
    const auto frozen = model.Inflight();
    const auto applied = frozen ? model.ApplyRunResult(*frozen, snapshot) : agent::gui::vm::ApplyResult::Rejected;
    if (applied != agent::gui::vm::ApplyResult::Applied && applied != agent::gui::vm::ApplyResult::Duplicated) {
        if (submission) {
            m_agentWorkspace->ShowLocalFailure(submission, "结果未通过当前会话校验，已拒绝显示。");
            m_agentWorkspace->NotifySubmissionFinished(submission, false,
                wxString::FromUTF8("教学结果未通过当前会话校验。"));
        } else {
            m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("教学状态未通过当前会话校验。"));
        }
        return;
    }
    if (result.teaching) {
        const bool terminal = agent::gui::vm::IsTerminal(snapshot.status);
        const bool waiting = result.state == TeachingSessionController::Result::State::Waiting &&
                             snapshot.status == agent::gui::vm::RunStatus::WaitingStudent;
        // 刷新证据只在活跃教学 run 时可见；恢复只在后端报告 RecoveryRequired 时可见/可用。
        const auto recovery = agent::gui::vm::ProjectRecoveryActions(
            snapshot.rawStatus, !terminal,
            m_teachingSession && m_teachingSession->busy());
        m_agentWorkspace->SetWorkflowActions(!terminal, waiting, waiting, !terminal,
            [this](const std::string& action) { RunTeachingAction(action); });
        m_agentWorkspace->SetRecoveryActions(recovery.refreshEvidenceVisible,
            recovery.recoverVisible,
            wxString::FromUTF8(recovery.recoverReason.c_str()));
        wxString feedback = terminal ? wxString::FromUTF8("教学流程已结束。") :
            waiting ? wxString::FromUTF8("请查看提示，可继续下一步或完成学习。") :
                      wxString::FromUTF8("教学流程仍在进行，可刷新或取消。" );
        const std::string rawReason = result.data["reason"].isString()
            ? result.data["reason"].asString() : std::string();
        const std::string reason = TeachingReasonText(rawReason);
        if (!reason.empty()) {
            const std::string suffix = (terminal ? std::string(" ") : std::string()) + reason;
            feedback += wxString::FromUTF8(suffix.c_str());
        }
        if (submission) m_agentWorkspace->NotifySubmissionFinished(submission, true, feedback);
        else m_agentWorkspace->SetWorkflowFeedback(feedback);
    } else if (submission) {
        m_agentWorkspace->SetRecoveryActions(false, false, wxString());
        const bool degraded = result.state == TeachingSessionController::Result::State::Degraded;
        std::string feedback = "讲解已生成，请查看证据与限制。";
        if (degraded) {
            const std::string reason = RunModelReason(result.data, result.capabilities);
            feedback = reason.empty() ? "当前为规则讲解；模型未回答你的具体问题。"
                                      : "当前为规则讲解：" + reason;
        }
        m_agentWorkspace->NotifySubmissionFinished(submission, true,
            wxString::FromUTF8(feedback.c_str()));
    } else {
        m_agentWorkspace->SetRecoveryActions(false, false, wxString());
    }
}

void MainFrame::RunTeachingAction(const std::string& action)
{
    if (!m_teachingSession || !m_agentWorkspace) return;
    if (action == "refresh_records") {
        eda::agent::ProjectSnapshotState current;
        if (m_agentGateway && m_agentGateway->ProjectState(m_agentProjectId, current))
            m_teachingSession->RefreshFinalRecords(m_agentClientGeneration, m_agentProjectId,
                                                   current.request.currentRevision);
        return;
    }
    bool started = false;
    if (action == "recover") {
        // 恢复只用当前草稿；空白/非法内容由 controller/client fail-closed，绝不发空问题。
        const std::string question = m_agentWorkspace->Model().Draft();
        started = m_teachingSession->RecoverTeaching(question);
        if (!started) {
            m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8(
                "请先写下恢复说明：空白或不合规的草稿不会被发送。"));
            return;
        }
    } else if (action == "refresh_evidence") {
        // 只读动作：POST refresh_evidence，随后由 controller 再 GET 读状态。
        started = m_teachingSession->RefreshEvidence();
    } else {
        started = m_teachingSession->TeachingAction(action);
    }
    if (!started) return;
    m_agentWorkspace->SetExternalBusy(true);
    m_agentWorkspace->SetWorkflowActions(true, false, false, false, {});
    m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("正在同步教学状态。"));
}

void MainFrame::StartTeachingRequest(const std::string& question, const std::string& kind)
{
    if (!m_teachingSession || !m_agentApiClient || m_agentProjectId.empty() || question.empty()) {
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                "[edu-agent] teaching is unavailable until the verified sidecar and project are ready\n");
        }
        return;
    }
    std::string revision = "working-tree";
    eda::agent::ProjectSnapshotState projectState;
    if (m_agentGateway && m_agentGateway->ProjectState(m_agentProjectId, projectState)) {
        if (!projectState.request.currentRevision.empty()) {
            revision = projectState.request.currentRevision;
        }
    } else if (m_terminalCtrl) {
        m_terminalCtrl->PrintOutput(
            "[edu-agent] project revision is unavailable; teaching request was not sent\n");
        return;
    }
    TeachingSessionController::Request request;
    request.projectId = m_agentProjectId;
    request.revision = revision;
    request.question = question;
    request.kind = kind;
    // 与工作台提交路径同一份投影：先按当前事实刷新，再冻结为请求证据。
    RefreshAgentDesignContext();
    request.selection = agent::gui::selection::Resolve(m_agentSelection, request.projectId,
                                                       request.revision);
    if (m_teachingSession->Start(m_agentApiClient, m_agentClientGeneration, std::move(request))) {
        if (m_agentWorkspace) m_agentWorkspace->SetWorkflowActions(false, false, false, false, {});
    } else if (m_terminalCtrl) {
        m_terminalCtrl->PrintOutput("[edu-agent] another teaching request is still running\n");
    }
}

void MainFrame::RefreshAgentProjectSnapshotState(bool dirty, bool synchronized)
{
    if (!m_agentGateway || m_currentProjectPath.IsEmpty()) return;
    std::string projectId;
    std::string error;
    if (!m_agentGateway->RefreshProjectSnapshotStateFromDisk(
            sigflow::platform::Utf8Path(m_currentProjectPath), dirty, synchronized,
            projectId, error)) {
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                "[edu-agent] Project context unavailable: " +
                wxString::FromUTF8(error.c_str()) + "\n");
        }
        return;
    }
    if (!m_agentProjectId.empty() && m_agentProjectId != projectId) {
        // 切工程：先按可信事实投递 project/closed，再清理旧工程的运行时状态。
        m_agentGateway->NotifyProjectClosed(m_agentProjectId);
    }
    const bool projectChanged = m_agentProjectId != projectId;
    m_agentProjectId = std::move(projectId);
    // Resolve tools on the UI thread with the same discovery chain as the
    // manual FPGA actions (project config, bundled runtime, environment, PATH).
    // Composer/Gateway workers must consume this trusted result instead of
    // checking only PATH and incorrectly declaring a bundled Yosys unavailable.
    eda::agent::ProjectSnapshotState state;
    if (m_agentGateway->ProjectState(m_agentProjectId, state)) {
        const auto configured = [&state](const char* key) {
            return wxString::FromUTF8(
                state.trustedToolPaths.value(key, std::string()).c_str());
        };
        const wxString yosys = FindFpgaTool(configured("yosys_path"), "SIGFLOW_YOSYS", "yosys");
        if (!yosys.empty()) state.trustedToolPaths["yosys_path"] = sigflow::platform::Utf8String(yosys);
        const wxString verilator = FindFpgaTool(configured("verilator_path"),
                                               "SIGFLOW_VERILATOR", "verilator_bin");
        const wxString bundledVerilator = verilator.empty()
            ? sigflow::platform::FindBundledVerilatorBinary() : verilator;
        if (!bundledVerilator.empty())
            state.trustedToolPaths["verilator_path"] = sigflow::platform::Utf8String(bundledVerilator);
        if (m_composer) m_composer->SetAgentToolConfig(state.trustedToolPaths);
        std::string updateError;
        if (!m_agentGateway->UpdateProjectSnapshotState(state, updateError) && m_terminalCtrl)
            m_terminalCtrl->PrintOutput("[edu-agent] Tool context unavailable: " +
                wxString::FromUTF8(updateError.c_str()) + "\n");
    }
    // NG-08：事件由 Gateway 依据事实生成，UI 不直接拼事件体。
    if (projectChanged) {
        m_agentGateway->NotifyProjectOpened(m_agentProjectId);
    } else {
        m_agentGateway->NotifyProjectSaved(m_agentProjectId);
    }
    m_agentContextFingerprint.clear();
    MarkAgentContextDirty();
#ifndef SIGFLOW_CORE_BUILD
    RefreshAgentRtlProject(dirty, synchronized);
#endif
}
#endif

