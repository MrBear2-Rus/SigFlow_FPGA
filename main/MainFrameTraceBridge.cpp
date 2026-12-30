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

void MainFrame::DoTraceBridge()
{
    if (!m_traceBridgeWindow) return;
    m_traceBridgeWindow->SetProjectContext(m_currentProjectPath);
    m_traceBridgeWindow->Show();
    m_traceBridgeWindow->Raise();
    // AUI Dock：在右侧 notebook 中查找或创建 "TraceBridge" Tab
    wxAuiPaneInfoArray& panes = m_auiMgr.GetAllPanes();
    for (size_t i = 0; i < panes.GetCount(); ++i) {
        wxWindow* w = panes[i].window;
        wxAuiNotebook* nb = dynamic_cast<wxAuiNotebook*>(w);
        if (!nb) continue;
        for (size_t j = 0; j < nb->GetPageCount(); ++j) {
            if (nb->GetPageText(j) == wxT("TraceBridge")) {
                nb->SetSelection(j);
                return;
            }
        }
        break; // 用第一个找到的 wxAuiNotebook
    }
}

void MainFrame::DoDebugContract()
{
    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox(wxT("请先打开一个 SigFlow 项目。"), wxT("debug_contract"),
                     wxOK | wxICON_WARNING, this);
        return;
    }
    if (!m_debugContractConfigWindow) return;
    m_debugContractConfigWindow->SetProjectContext(m_currentProjectPath);
    m_debugContractConfigWindow->Show();
    m_debugContractConfigWindow->Raise();
}

void MainFrame::RunTraceBridgeCapture(
    const TraceBridgeCaptureRequest& request,
    std::function<void(bool, const wxString&)> completion)
{
    const wxWeakRef<MainFrame> weakFrame(this);
    const wxWeakRef<TraceBridgeWindow> captureWindow(m_traceBridgeWindow);
    std::vector<std::string> mappingSources;
    wxString mappingTop;
    std::vector<wxString> sourceFiles;
    if (LoadProjectConfig(wxString::FromUTF8(request.projectPath), mappingTop, sourceFiles)) {
        for (const auto& source : sourceFiles) mappingSources.push_back(sigflow::platform::Utf8String(source));
    }
    const std::string mappingTopModule = request.contract.topModule.empty()
        ? sigflow::platform::Utf8String(mappingTop) : request.contract.topModule;
    std::thread([weakFrame, captureWindow, request, mappingSources, mappingTopModule,
                 completion = std::move(completion)]() mutable {
        std::string error;
        std::string vcdPath;
        bool success = false;
        sigflow::debug::CaptureRunResult runResult;
        auto postStatus = [captureWindow](const wxString& message) {
            if (!wxTheApp) return;
            wxTheApp->CallAfter([captureWindow, message]() {
                if (captureWindow) {
                    captureWindow->SetCaptureStatus(message);
                }
            });
        };

        try {
            sigflow::debug::CaptureRunPlan plan;
            plan.outputRoot = JoinPath(JoinPath(request.projectPath, ".sigflow"), "debug/runs");
            // targetProfile is a board model, not a verified physical device ID.
            plan.deviceId.clear();
            plan.contractSnapshot = request.contract.ToJson();
            Json::Value runtimeConfig(Json::objectValue);
            runtimeConfig["contract"] = plan.contractSnapshot;
            runtimeConfig["sync_calibrate"] = request.options.syncCalibrate;
            runtimeConfig["check_fingerprint"] = request.options.checkFingerprint;
            runtimeConfig["auto_reconnect"] = request.options.autoReconnect;
            runtimeConfig["poll_interval_ms"] = request.options.pollIntervalMs;
            runtimeConfig["command_timeout_ms"] = request.options.commandTimeoutMs;
            runtimeConfig["command_attempts"] = request.options.commandAttempts;
            runtimeConfig["capture_timeout_ms"] = request.captureAttemptTimeoutMs;
            Json::StreamWriterBuilder configWriter;
            configWriter["indentation"] = "";
            plan.runtimeConfigHash = sigflow::debug::Sha256String(Json::writeString(configWriter, runtimeConfig));
            plan.targetCount = request.captureTargetCount;
            plan.maxAttempts = request.captureMaxAttempts;
            plan.stopAfterFailures = request.captureStopAfterFailures;
            plan.totalTimeoutMs = request.captureTotalTimeoutMs;
            plan.attemptTimeoutMs = request.captureAttemptTimeoutMs;
            plan.interAttemptDelayMs = request.captureInterAttemptDelayMs;

            auto runService = request.captureRunService;
            if (!runService) runService = std::make_shared<sigflow::debug::CaptureRunService>();
            sigflow::debug::DeviceControlLease deviceLease;
            std::string runError;
            success = runService->Run(
                plan,
                [&](const sigflow::debug::CaptureAttemptContext& context) {
                    sigflow::debug::CaptureAttemptResult attempt;
                    attempt.state = sigflow::debug::CaptureAttemptState::Running;
                    const auto addIssue = [&attempt](const std::string& code,
                                                      const std::string& stage,
                                                      sigflow::debug::DiagnosticSeverity severity,
                                                      const std::string& observed,
                                                      const std::string& action,
                                                      std::vector<std::string> evidence = {}) {
                        attempt.issues.push_back({code, stage, severity, observed, action,
                                                  std::move(evidence)});
                    };
                    postStatus(wxString::Format("Capture attempt %zu/%zu...",
                                                context.attemptNumber, context.plan.maxAttempts));
                    if (context.cancelled.load() ||
                        (request.options.aborted && request.options.aborted->load())) {
                        attempt.state = sigflow::debug::CaptureAttemptState::Cancelled;
                        attempt.error = "Cancelled";
                        addIssue("USER_CANCELLED", "acquiring",
                                 sigflow::debug::DiagnosticSeverity::Warning,
                                 "采集在下一次布防前被取消", "保留已提交窗口并在安全状态下重试");
                        return attempt;
                    }
                    if (!deviceLease.IsHeld()) {
                        std::string leaseError;
                        if (!sigflow::debug::DeviceControlLease::Acquire(
                                "tracebridge-hardware", context.runId, deviceLease, leaseError)) {
                            attempt.state = sigflow::debug::CaptureAttemptState::Failed;
                            attempt.error = leaseError;
                            addIssue("DEVICE_BUSY", "device",
                                     sigflow::debug::DiagnosticSeverity::Blocking,
                                     leaseError, "等待现有采集/烧录/自检任务结束后重试");
                            return attempt;
                        }
                        postStatus("Device control acquired for this capture run.");
                    }

                    try {
                        sigflow::debug::DebugSessionService sessionService;
                        sigflow::debug::DebugSessionInfo session;
                        std::string attemptError;
                        postStatus("Creating TraceBridge debug session...");
                        // Build identity stays in the contract snapshot; each attempt
                        // needs its own artifact directory even for a fixed contract ID.
                        auto attemptContract = request.contract;
                        attemptContract.sessionId = context.attemptId;
                        if (!sessionService.Create(request.projectPath, attemptContract,
                                                   session, attemptError)) {
                            attempt.state = sigflow::debug::CaptureAttemptState::Failed;
                            attempt.error = "Unable to create TraceBridge session: " + attemptError;
                            addIssue("SESSION_CREATE_FAILED", "validating",
                                     sigflow::debug::DiagnosticSeverity::Blocking,
                                     attemptError, "检查工程目录权限、契约和会话目录");
                            return attempt;
                        }

                        const auto paths = sigflow::debug::DebugSessionService::GetPaths(
                            request.projectPath, session.id);
                        attempt.window.sessionId = session.id;
                        sigflow::debug::DebugMappingBuildResult mappingResult;
                        std::string mappingError;
                        const std::string topModule = mappingTopModule.empty()
                            ? request.contract.topModule : mappingTopModule;
                        if (!sigflow::debug::DebugMappingBuilder::Generate(
                                topModule, mappingSources, request.contract, paths.root,
                                mappingResult, mappingError)) {
                            postStatus(wxT("Warning: source mapping sidecar generation failed: ") +
                                       wxString::FromUTF8(mappingError));
                        } else {
                            postStatus(wxString::Format(
                                "Generated signal map (%zu signals, %zu upstream edges).",
                                mappingResult.mappedSignals, mappingResult.graphEdges));
                        }
                        const auto transition = [&sessionService, &request, &session,
                                                 &attemptError, &postStatus](
                            sigflow::debug::DebugSessionState state, const char* reason,
                            const wxString& progress) {
                            postStatus(progress);
                            return sessionService.Transition(request.projectPath, session.id,
                                                             state, reason, 0, attemptError);
                        };
                        if (!transition(sigflow::debug::DebugSessionState::Validating,
                                        "TraceBridge GUI validated contract.",
                                        "Validating debug contract...") ||
                            !transition(sigflow::debug::DebugSessionState::Building,
                                         "Using externally prepared debug bitstream.",
                                         "Using the externally prepared debug bitstream...") ||
                            !transition(sigflow::debug::DebugSessionState::Programming,
                                         "Using user-programmed debug bitstream.",
                                         "Checking programmed debug-bitstream session...") ||
                            !transition(sigflow::debug::DebugSessionState::Armed,
                                         "Opening TraceBridge UART capture.",
                                         "Opening TraceBridge UART...")) {
                            attempt.state = sigflow::debug::CaptureAttemptState::Failed;
                            attempt.error = "Unable to arm TraceBridge session: " + attemptError;
                            addIssue("SESSION_ARM_FAILED", "arming",
                                     sigflow::debug::DiagnosticSeverity::Blocking,
                                     attemptError, "检查契约、位流身份和会话状态迁移");
                            return attempt;
                        }

                        const sigflow::debug::TransportOpenOptions transportOptions{
                            request.serialPort,
                            static_cast<std::uint32_t>(request.contract.transport.baud),
                            true,
                            true};
                        sigflow::debug::TransportOpenResult transportResult;
                        std::string transportError;
                        if (!sigflow::debug::OpenDebugTransport(
                                transportOptions, transportResult, transportError)) {
                            attempt.state = sigflow::debug::CaptureAttemptState::Failed;
                            attempt.error = "Unable to open debug link: " + transportError;
                            addIssue("DEVICE_OPEN_FAILED", "device",
                                     sigflow::debug::DiagnosticSeverity::Blocking,
                                     transportError, "检查设备枚举、占用、驱动和串口权限",
                                     transportResult.diagnostics);
                            std::string transitionError;
                            sessionService.Transition(request.projectPath, session.id,
                                                      sigflow::debug::DebugSessionState::Failed,
                                                      attempt.error, -1, transitionError);
                            return attempt;
                        }
                        auto transport = std::move(transportResult.transport);
                        const std::string transportUsed = transportResult.backendId;
                        if (transportUsed.rfind("serial:", 0) == 0 &&
                            !transportResult.diagnostics.empty()) {
                            addIssue("BACKEND_FALLBACK", "device",
                                     sigflow::debug::DiagnosticSeverity::Warning,
                                     "首选后端未使用，已回退到串口",
                                     "确认 FTDI 编译支持、枚举状态和目标通道",
                                     transportResult.diagnostics);
                        }
                        postStatus(wxString::FromUTF8(("Transport: " + transportUsed).c_str()));
                        for (const auto& diagnostic : transportResult.diagnostics) {
                            postStatus(wxString::FromUTF8(("Transport detail: " + diagnostic).c_str()));
                        }

                        postStatus("Armed. Waiting for trigger and reading samples...");
                        const sigflow::debug::DebugSessionPaths sessionPaths =
                            sigflow::debug::DebugSessionService::GetPaths(request.projectPath, session.id);
                        sigflow::debug::DebugAcquisition acquisition(*transport, request.contract);
                        sigflow::debug::DebugAcquisitionOptions acquisitionOptions = request.options;
                        const auto budget = context.RemainingBudgetMs();
                        if (budget == 0 || (acquisitionOptions.aborted && acquisitionOptions.aborted->load())) {
                            const bool cancelled = acquisitionOptions.aborted && acquisitionOptions.aborted->load();
                            transport->Close();
                            attempt.state = cancelled ? sigflow::debug::CaptureAttemptState::Cancelled
                                                      : sigflow::debug::CaptureAttemptState::TimedOut;
                            attempt.error = cancelled ? "Cancelled" : "capture run timeout before acquisition";
                            std::string transitionError;
                            sessionService.Transition(request.projectPath, session.id,
                                cancelled ? sigflow::debug::DebugSessionState::Cancelled
                                          : sigflow::debug::DebugSessionState::TimedOut,
                                attempt.error, 1, transitionError);
                            return attempt;
                        }
                        acquisitionOptions.captureTimeoutMs = static_cast<int>(std::min({
                            context.plan.attemptTimeoutMs, budget,
                            static_cast<std::uint32_t>(std::numeric_limits<int>::max())}));
                        const auto priorProgress = acquisitionOptions.onProgress;
                        std::chrono::steady_clock::time_point waitStarted;
                        std::chrono::steady_clock::time_point readbackStarted;
                        std::chrono::steady_clock::time_point readbackCompleted;
                        acquisitionOptions.onProgress = [&, priorProgress](
                            sigflow::debug::DebugAcqStage stage, int percent,
                            const std::string& message) {
                            if (priorProgress) priorProgress(stage, percent, message);
                            const auto now = std::chrono::steady_clock::now();
                            const auto stamp = sigflow::debug::CaptureNowUtc();
                            if (stage == sigflow::debug::DebugAcqStage::Arm && percent == 0 &&
                                attempt.timing.armRequestedAtUtc.empty()) {
                                attempt.timing.armRequestedAtUtc = stamp;
                            } else if (stage == sigflow::debug::DebugAcqStage::PollStatus && percent == 0) {
                                attempt.timing.waitStartedAtUtc = stamp;
                                waitStarted = now;
                            } else if (stage == sigflow::debug::DebugAcqStage::PollStatus && percent == 100) {
                                attempt.timing.captureReadyAtUtc = stamp;
                                if (waitStarted.time_since_epoch().count() != 0) {
                                    attempt.timing.waitMs = static_cast<std::uint64_t>(
                                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                            now - waitStarted).count());
                                }
                            } else if (stage == sigflow::debug::DebugAcqStage::ReadSamples && percent == 0) {
                                attempt.timing.readbackStartedAtUtc = stamp;
                                readbackStarted = now;
                            } else if (stage == sigflow::debug::DebugAcqStage::ReadSamples && percent == 100) {
                                attempt.timing.readbackCompletedAtUtc = stamp;
                                readbackCompleted = now;
                                if (readbackStarted.time_since_epoch().count() != 0) {
                                    attempt.timing.readbackMs = static_cast<std::uint64_t>(
                                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                            now - readbackStarted).count());
                                }
                            } else if (stage == sigflow::debug::DebugAcqStage::Done && percent == 100) {
                                attempt.timing.artifactsCompletedAtUtc = stamp;
                                if (readbackCompleted.time_since_epoch().count() != 0) {
                                    attempt.timing.artifactMs = static_cast<std::uint64_t>(
                                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                            now - readbackCompleted).count());
                                }
                            }
                        };
                        std::string acquisitionError;
                        const bool captured = acquisition.AcquireWithSession(
                            request.projectPath, session.id, sessionPaths.artifacts,
                            acquisitionError, acquisitionOptions);
                        attempt.transportStats = acquisition.Result().transportStats;
                        attempt.protocolStats = acquisition.Result().protocolStats;
                        transport->Close();
                        if (!captured) {
                            attempt.error = acquisitionError + " ［传输层=" + transportUsed + "］";
                            const bool aborted = acquisitionError == "Aborted";
                            const bool timedOut = acquisitionError.find("timeout") != std::string::npos ||
                                                  acquisitionError.find("Timeout") != std::string::npos ||
                                                  acquisitionError.find("超时") != std::string::npos;
                            const bool identityMismatch = acquisitionError.find("指纹不一致") != std::string::npos ||
                                                          acquisitionError.find("fingerprint") != std::string::npos;
                            const bool crcError = acquisitionError.find("CRC") != std::string::npos ||
                                                  acquisitionError.find("crc") != std::string::npos;
                            attempt.state = aborted
                                ? sigflow::debug::CaptureAttemptState::Cancelled
                                : timedOut ? sigflow::debug::CaptureAttemptState::TimedOut
                                           : sigflow::debug::CaptureAttemptState::Failed;
                            addIssue(aborted ? "USER_CANCELLED"
                                             : identityMismatch ? "IDENTITY_MISMATCH"
                                                                 : crcError ? "CRC_ERROR"
                                                                            : timedOut ? "CAPTURE_TIMEOUT"
                                                                                       : "CAPTURE_FAILED",
                                     aborted ? "acquiring" : "acquiring",
                                     aborted ? sigflow::debug::DiagnosticSeverity::Warning
                                             : identityMismatch ? sigflow::debug::DiagnosticSeverity::Blocking
                                                                 : sigflow::debug::DiagnosticSeverity::Error,
                                     acquisitionError,
                                     aborted ? "保留已提交窗口并在安全状态下重试"
                                             : identityMismatch ? "检查当前位流、契约和指纹来源"
                                                                 : crcError ? "检查链路字节透明性和协议校验"
                                                                            : timedOut ? "检查触发条件、板端时钟和采集超时"
                                                                                       : "查看传输层诊断并决定是否重试");
                            return attempt;
                        }

                        const auto& capture = acquisition.Result();
                        attempt.state = sigflow::debug::CaptureAttemptState::Captured;
                        attempt.window.captureId = session.id;
                        attempt.window.completeness = "complete";
                        attempt.window.sessionId = session.id;
                        attempt.window.rawPath = capture.rawPath;
                        attempt.window.vcdPath = capture.vcdPath;
                        attempt.window.metadataPath = capture.metadataPath;
                        attempt.window.timeDomain = capture.vcdMeta.timeDomain;
                        attempt.window.vcdTimescale = capture.vcdMeta.timescale;
                        attempt.window.sampleClockHz = capture.vcdMeta.sampleClockHz;
                        attempt.window.decimation = capture.vcdMeta.decimation;
                        attempt.window.triggerTime = capture.vcdMeta.triggerTime;
                        attempt.window.triggerObserved = capture.vcdMeta.triggerObserved;
                        if (!capture.vcdMeta.triggerObserved) {
                            addIssue("TRIGGER_NOT_OBSERVED", "acquiring",
                                sigflow::debug::DiagnosticSeverity::Warning,
                                "线性缓冲已填满，但 STATUS 未报告触发；不使用旧 trigger_index 作时间锚点",
                                "检查触发条件；完整样本窗口仍保留用于分析");
                        }
                        attempt.window.sampleCount = capture.samples.size();
                        attempt.window.triggerIndex = capture.triggerIndex;
                        // Hash canonical little-endian sample words so repeated
                        // windows can be marked as duplicates without hashing
                        // VCD timestamps or capture-specific file headers.
                        std::string sampleBytes;
                        sampleBytes.reserve(capture.samples.size() * sizeof(std::uint32_t));
                        for (const std::uint32_t sample : capture.samples) {
                            for (unsigned shift = 0; shift < 32; shift += 8) {
                                sampleBytes.push_back(static_cast<char>((sample >> shift) & 0xFFu));
                            }
                        }
                        attempt.window.dataHash = sigflow::debug::Sha256String(sampleBytes);
                        attempt.window.identity = request.contract.transport.protocol == "full" &&
                                                  acquisitionOptions.checkFingerprint &&
                                                  request.contract.fingerprints.fingerprint64 != 0
                            ? "device_verified" : "host_bound";
                        if (attempt.window.identity == "host_bound") {
                            addIssue("IDENTITY_UNVERIFIED", "acquiring",
                                     sigflow::debug::DiagnosticSeverity::Warning,
                                     "当前采集没有可证明的板端指纹身份",
                                     "使用 full 协议并启用指纹校验后再做跨设备归因");
                        }
                        vcdPath = capture.vcdPath;
                        return attempt;
                    } catch (const std::exception& exception) {
                        attempt.state = sigflow::debug::CaptureAttemptState::Failed;
                        attempt.error = std::string("TraceBridge acquisition exception: ") +
                                        exception.what();
                        return attempt;
                    } catch (...) {
                        attempt.state = sigflow::debug::CaptureAttemptState::Failed;
                        attempt.error = "TraceBridge acquisition failed with an unknown exception.";
                        return attempt;
                    }
                },
                runResult, runError);
            postStatus(wxString::Format(
                "Capture run %s: %zu attempts, %zu complete, %zu timeout, %zu failure.",
                runResult.state == sigflow::debug::CaptureRunState::Completed ? "completed" : "stopped",
                runResult.attempts, runResult.completedWindows,
                runResult.timeoutCount, runResult.failureCount));
            if (!success) error = runError;
        } catch (const std::exception& exception) {
            error = "TraceBridge acquisition exception: " + std::string(exception.what());
        } catch (...) {
            error = "TraceBridge acquisition failed with an unknown exception.";
        }

        if (!wxTheApp) return;
        wxTheApp->CallAfter([weakFrame, captureWindow, success, error, vcdPath, runResult,
                             completion]() {
            if (!weakFrame || !captureWindow) return;
            captureWindow->SetCaptureRunResult(runResult);
            wxString completionMessage;
            if (success) {
                const wxString captureVcd = wxString::FromUTF8(vcdPath);
                if (weakFrame->m_wavePanel) {
                    weakFrame->m_wavePanel->OpenTrace(std::string(captureVcd.ToUTF8().data()));
                    if (auto* notebook = dynamic_cast<wxAuiNotebook*>(
                            weakFrame->m_wavePanel->GetParent())) {
                        const size_t page = notebook->GetPageIndex(weakFrame->m_wavePanel);
                        if (page != wxNOT_FOUND) notebook->SetSelection(page);
                    }
                }
                captureWindow->SetCaptureResult(
                    true, "Capture completed and loaded into WavePanel.", captureVcd);
                completionMessage = wxT("采集完成：") + captureVcd;
            } else {
                captureWindow->SetCaptureResult(
                    false, "Capture failed: " + wxString::FromUTF8(error));
                completionMessage = wxT("采集失败：") + wxString::FromUTF8(error);
            }
            if (completion) completion(success, completionMessage);
        });
    }).detach();
}

void MainFrame::RunTraceBridgeDebugBuild(const TraceBridgeDebugBuildRequest& request)
{
    const auto workflowCompletion = request.completion;
    const auto finishWorkflow = [workflowCompletion](bool success, const wxString& message) {
        if (workflowCompletion) workflowCompletion(success, message);
    };
    if (m_currentProjectPath.IsEmpty() || request.projectPath.empty()) {
        finishWorkflow(false, wxT("未打开 SigFlow 项目，无法开始一键流程。"));
        return;
    }
    if ((m_yosysExecutor && m_yosysExecutor->GetState() == YosysExecutor::State::Running) ||
        (m_nextpnrExecutor && m_nextpnrExecutor->GetState() == NextpnrExecutor::State::Running)) {
        wxMessageBox(wxT("已有 FPGA 构建任务运行，请等待完成后再构建调试位流。"),
                     wxT("TraceBridge 调试构建"), wxOK | wxICON_WARNING, this);
        finishWorkflow(false, wxT("已有 FPGA 构建任务运行。"));
        return;
    }

    wxString projectPath = wxString::FromUTF8(request.projectPath);
    wxString topModule;
    std::vector<wxString> sourceFiles;
    if (!LoadProjectConfig(projectPath, topModule, sourceFiles)) {
        wxMessageBox(wxT("无法从 sigflow.project 读取顶层模块和源文件。"),
                     wxT("TraceBridge 调试构建"), wxOK | wxICON_ERROR, this);
        finishWorkflow(false, wxT("无法读取 sigflow.project。"));
        return;
    }
    FpgaProjectOptions options;
    wxString error;
    FpgaTargetProfile targetProfile;
    if (!LoadFpgaProjectOptions(projectPath, options, error) ||
        !ResolveFpgaTargetProfile(options.targetProfileId, targetProfile, error)) {
        wxMessageBox(error, wxT("TraceBridge 调试构建"), wxOK | wxICON_ERROR, this);
        finishWorkflow(false, error);
        return;
    }
    wxString configuredCstPath;
    for (const auto& arg : options.nextpnrArgs) {
        if (arg.StartsWith(wxT("cst="))) {
            configuredCstPath = arg.Mid(4);
            break;
        }
    }
    sigflow::debug::DebugContract contract = request.contract;
    contract.topModule = std::string(topModule.ToUTF8().data());
    if (contract.sessionId.empty()) contract.sessionId = sigflow::debug::NewDebugSessionId();
    contract.ApplyDefaults();
    std::string contractError;
    if (!contract.AssignProbeBitOffsets(contractError) || !contract.Validate(contractError)) {
        wxMessageBox(wxString::FromUTF8(contractError), wxT("TraceBridge 调试构建"),
                     wxOK | wxICON_ERROR, this);
        finishWorkflow(false, wxString::FromUTF8(contractError));
        return;
    }

    const bool jtagBuild = contract.transport.kind == "jtag";
    const wxString yosysExecutable = jtagBuild
        ? wxString() : FindFpgaTool(options.yosysPath, "SIGFLOW_YOSYS", "yosys");
    const wxString nextpnrExecutable = jtagBuild
        ? wxString() : FindFpgaTool(options.nextpnrPath, "SIGFLOW_NEXTPNR", "nextpnr-himbaechel");
    const wxString packExecutable = jtagBuild
        ? wxString() : FindFpgaTool(options.gowinPackPath, "SIGFLOW_GOWIN_PACK", "gowin_pack");
    const wxString gowinShellExecutable = jtagBuild ? FindGowinShell() : wxString();
    if ((!jtagBuild && (yosysExecutable.IsEmpty() || nextpnrExecutable.IsEmpty() || packExecutable.IsEmpty())) ||
        (jtagBuild && gowinShellExecutable.IsEmpty())) {
        const wxString message = jtagBuild
            ? wxT("JTAG 调试构建需要 Gowin 官方 gw_sh.exe。请设置 SIGFLOW_GOWIN_SH 或 SIGFLOW_GOWIN。")
            : wxT("调试构建需要 yosys.exe、nextpnr-himbaechel.exe 和 gowin_pack.exe。");
        wxMessageBox(message, wxT("TraceBridge 调试构建"), wxOK | wxICON_ERROR, this);
        finishWorkflow(false, message);
        return;
    }

    const wxString legacyJson =JoinPath(JoinPath(projectPath, "yosys"), "") + topModule + wxT(".json");
    wxString jsonText;
    bool jsonReadable = false;
    {
        // 该文件不存在时下面已经会弹一个友好的提示框；这里若直接 wxFile::read，
        // 会先经 wxLogSysError 打出一行 "can't open file ... (error 2)" 到日志/终端，
        // 与随后的提示框内容重复且更容易被误认为故障。用 wxLogNull 静默预期失败。
        wxLogNull suppressLog;
        wxFile jsonFile(legacyJson, wxFile::read);
        jsonReadable = jsonFile.IsOpened() && jsonFile.ReadAll(&jsonText);
    }
    if (!jsonReadable) {
        wxMessageBox(wxT("找不到已完成的 Yosys JSON：") + legacyJson +
                     wxT("\n请先完成普通综合。"), wxT("TraceBridge 调试构建"),
                     wxOK | wxICON_WARNING, this);
        finishWorkflow(false, wxT("找不到已完成的 Yosys JSON，请先完成普通综合。"));
        return;
    }
    std::vector<sigflow::debug::DebugPortInfo> ports;
    if (!sigflow::debug::DebugNetlistValidator::ParseTopPorts(
            std::string(jsonText.ToUTF8().data()), std::string(topModule.ToUTF8().data()),
            ports, contractError)) {
        wxMessageBox(wxString::FromUTF8(contractError), wxT("TraceBridge 调试构建"),
                     wxOK | wxICON_ERROR, this);
        finishWorkflow(false, wxString::FromUTF8(contractError));
        return;
    }

    sigflow::debug::DebugSessionService sessionService;
    sigflow::debug::DebugSessionInfo session;
    if (!sessionService.Create(request.projectPath, contract, session, contractError)) {
        wxMessageBox(wxString::FromUTF8(contractError), wxT("TraceBridge 调试构建"),
                     wxOK | wxICON_ERROR, this);
        finishWorkflow(false, wxString::FromUTF8(contractError));
        return;
    }
    const auto paths = sigflow::debug::DebugSessionService::GetPaths(request.projectPath, session.id);
    sigflow::debug::DebugOverlayResult overlay;
    sigflow::debug::DebugOverlayBuilder builder;
    const wxString debugRtlDirectory = FindTraceBridgeDebugRtl(projectPath);
    if (debugRtlDirectory.IsEmpty()) {
        const wxString message =
            wxT("找不到 TraceBridge 调试 RTL（rtl/debug）。请确认程序从 SigFlow 仓库运行，"
                "或将 rtl/debug 放在工程目录/安装目录下。\n"
                "UART 需要 sf_micro_ila.sv、sf_uart_link.sv、sf_debug_link.sv；"
                "JTAG 需要 sf_micro_ila.sv、sf_gowin_jtag_register.sv、sf_jtag_debug_link.sv。\n"
                "Debug session: ") + wxString::FromUTF8(session.id);
        sessionService.Transition(request.projectPath, session.id,
                                   sigflow::debug::DebugSessionState::Failed,
                                   std::string(message.ToUTF8().data()), -1, contractError);
        wxMessageBox(message, wxT("TraceBridge 调试构建"), wxOK | wxICON_ERROR, this);
        finishWorkflow(false, message);
        return;
    }
    std::map<std::string, std::string> sourceSnapshot;
    if (!builder.SnapshotUserSources(
            [&sourceFiles] { std::vector<std::string> result; for (const auto& f : sourceFiles) result.push_back(std::string(f.ToUTF8().data())); return result; }(),
            sourceSnapshot, contractError) ||
        !builder.GenerateOverlay(contract, request.projectPath, paths.root, paths.artifacts,
                                 [&sourceFiles] { std::vector<std::string> result; for (const auto& f : sourceFiles) result.push_back(std::string(f.ToUTF8().data())); return result; }(),
                                 ports, std::string(debugRtlDirectory.ToUTF8().data()),
                                 std::string(targetProfile.device.ToUTF8().data()),
                                 std::string(targetProfile.family.ToUTF8().data()), false,
                                 std::string(configuredCstPath.ToUTF8().data()),
                                 overlay, contractError)) {
        sessionService.Transition(request.projectPath, session.id,
                                  sigflow::debug::DebugSessionState::Failed,
                                  contractError, -1, contractError);
        wxMessageBox(wxString::FromUTF8(contractError), wxT("TraceBridge 调试构建"),
                     wxOK | wxICON_ERROR, this);
        finishWorkflow(false, wxString::FromUTF8(contractError));
        return;
    }
    sessionService.Transition(request.projectPath, session.id,
                              sigflow::debug::DebugSessionState::Validating,
                              "TraceBridge debug contract validated.", 0, contractError);
    sessionService.Transition(request.projectPath, session.id,
                              sigflow::debug::DebugSessionState::Building,
                              jtagBuild ? "JTAG overlay generated; starting official Gowin gw_sh."
                                        : "Debug overlay generated; starting Yosys.",
                              0, contractError);

    const wxWeakRef<MainFrame> weakSelf(this);
    const wxString sessionRoot = wxString::FromUTF8(paths.root);
    const wxString jsonPath = wxString::FromUTF8(overlay.netlistJsonPath);
    const wxString pnrPath = wxString::FromUTF8(JoinPath(paths.artifacts, "sf_debug_top.pnr.json"));
    const wxString fsPath = wxString::FromUTF8(overlay.fsPath);
    const wxString buildSessionId = wxString::FromUTF8(session.id);
    const bool programAndCapture = request.programAndCapture;
    const TraceBridgeCaptureRequest captureRequest = request.captureRequest;
    m_activeDebugSessionId = buildSessionId;

    if (jtagBuild) {
        if (m_terminalCtrl) {
            m_terminalCtrl->BeginProcessOutput(wxT("[TraceBridge] official Gowin JTAG build started\n"));
        }
        const wxString tclPath = wxString::FromUTF8(overlay.officialTclPath);
        // Never accept a previous session's bitstream as a successful build.
        // The generated project is disposable, so removing only this session's
        // expected output is safe and makes the freshness check unambiguous.
        if (wxFileExists(fsPath) && !wxRemoveFile(fsPath)) {
            std::string ignored;
            sessionService.Transition(request.projectPath, session.id,
                                      sigflow::debug::DebugSessionState::Failed,
                                      "Unable to remove a stale JTAG bitstream before build.",
                                      -1, ignored);
            finishWorkflow(false, wxT("无法删除本次会话的旧 JTAG 位流，已停止构建。"));
            return;
        }
        const bool started = LaunchFpgaTool(
            // gw_sh treats the first positional argument as the Tcl script;
            // passing a literal "-tcl" makes this Gowin version enter an
            // interactive console without evaluating the generated file.
            gowinShellExecutable, { tclPath }, sessionRoot,
            m_terminalCtrl, wxT("TraceBridge official Gowin JTAG"), {},
            [weakSelf, projectPath, buildSessionId, overlay, fsPath, sourceSnapshot,
             workflowCompletion, programAndCapture](int exitCode, const wxString&) {
                if (!wxTheApp) return;
                wxTheApp->CallAfter([weakSelf, projectPath, buildSessionId, overlay, fsPath,
                                     sourceSnapshot, workflowCompletion, programAndCapture,
                                     exitCode] {
                    auto* self = weakSelf.get();
                    if (!self) return;
                    std::string ignored;
                    if (exitCode != 0 || !wxFileExists(fsPath)) {
                        sigflow::debug::DebugSessionService().Transition(
                            std::string(projectPath.ToUTF8().data()),
                            std::string(buildSessionId.ToUTF8().data()),
                            sigflow::debug::DebugSessionState::Failed,
                            "Official Gowin JTAG build failed or did not produce an .fs.",
                            exitCode, ignored);
                        self->SetStatusText(wxT("TraceBridge JTAG 官方构建失败"));
                        if (workflowCompletion)
                            workflowCompletion(false, wxT("Gowin 官方 JTAG 构建失败，或未生成新的 .fs。"));
                        return;
                    }
                    std::string sourceError;
                    if (!sigflow::debug::DebugOverlayBuilder().VerifyUserSourcesUntouched(
                            sourceSnapshot, sourceError)) {
                        sigflow::debug::DebugSessionService().Transition(
                            std::string(projectPath.ToUTF8().data()),
                            std::string(buildSessionId.ToUTF8().data()),
                            sigflow::debug::DebugSessionState::Failed, sourceError, -1, ignored);
                        wxMessageBox(wxString::FromUTF8(sourceError), wxT("TraceBridge 调试构建"),
                                     wxOK | wxICON_ERROR, self);
                        if (workflowCompletion)
                            workflowCompletion(false, wxString::FromUTF8(sourceError));
                        return;
                    }
                    sigflow::debug::DebugSessionInfo metadata;
                    metadata.overlayPath = overlay.wrapperPath;
                    metadata.mergedCstPath = overlay.cstPath;
                    metadata.bitstreamPath = std::string(fsPath.ToUTF8().data());
                    metadata.bitstreamSha256 = sigflow::debug::Sha256File(metadata.bitstreamPath);
                    metadata.resourceReportPath = overlay.officialTclPath;
                    metadata.timingReportPath = overlay.sdcPath;
                    sigflow::debug::DebugSessionService service;
                    service.UpdateBuildMetadata(std::string(projectPath.ToUTF8().data()),
                                                std::string(buildSessionId.ToUTF8().data()),
                                                metadata, ignored);
                    service.Transition(std::string(projectPath.ToUTF8().data()),
                                       std::string(buildSessionId.ToUTF8().data()),
                                       sigflow::debug::DebugSessionState::Programming,
                                       "Official Gowin JTAG bitstream ready.", 0, ignored);
                    self->SetStatusText(wxT("TraceBridge JTAG 官方位流已生成"));
                    if (programAndCapture) {
                        // The capture backend is deliberately still guarded by
                        // TraceBridgeWindow until the FTDI/TAP GUI acceptance
                        // run is complete; never fall back to UART here.
                        if (workflowCompletion)
                            workflowCompletion(false,
                                wxT("JTAG 位流已生成；下载/采集入口仍需完成 GUI 实板验收。"));
                    } else if (workflowCompletion) {
                        workflowCompletion(true, wxT("Gowin 官方 JTAG 位流已生成。"));
                    }
                });
            });
        if (!started) {
            std::string ignored;
            sessionService.Transition(request.projectPath, session.id,
                                      sigflow::debug::DebugSessionState::Failed,
                                      "Unable to start official Gowin gw_sh.", -1, ignored);
            wxMessageBox(wxT("无法启动 Gowin 官方 gw_sh。"), wxT("TraceBridge 调试构建"),
                         wxOK | wxICON_ERROR, this);
            finishWorkflow(false, wxT("无法启动 Gowin 官方 gw_sh。"));
        }
        return;
    }

    if (m_terminalCtrl) m_terminalCtrl->BeginProcessOutput(wxT("[TraceBridge] debug Yosys started\n"));
    m_yosysExecutor = std::make_unique<YosysExecutor>();
    YosysExecutor::Config yosysConfig;
    yosysConfig.workingDirectory = sessionRoot;
    yosysConfig.combinedLogPath =JoinPath(JoinPath(sessionRoot, "logs"), "debug-yosys.combined.log");
    const bool started = m_yosysExecutor->Execute(
        yosysExecutable, { wxT("-s"), wxString::FromUTF8(overlay.yosysScriptPath) }, yosysConfig,
        [weakSelf](YosysExecutor::OutputStream stream, const wxString& text) {
            if (!wxTheApp) return;
            wxTheApp->CallAfter([weakSelf, stream, text] {
                auto* self = weakSelf.get();
                if (self && self->m_terminalCtrl) self->m_terminalCtrl->AppendProcessOutput(
                    (stream == YosysExecutor::OutputStream::StdErr ? wxT("[debug yosys stderr] ") : wxEmptyString) + text);
            });
        },
        [weakSelf, projectPath, buildSessionId, jsonPath, pnrPath, fsPath, overlay,
         targetProfile, nextpnrExecutable, packExecutable, sourceSnapshot,
         workflowCompletion, programAndCapture, captureRequest](const YosysExecutor::Result& result) {
            if (!wxTheApp) return;
            wxTheApp->CallAfter([weakSelf, projectPath, buildSessionId, jsonPath, pnrPath, fsPath,
                                 overlay, targetProfile, nextpnrExecutable, packExecutable,
                                 sourceSnapshot, workflowCompletion, programAndCapture,
                                 captureRequest, result] {
                auto* self = weakSelf.get();
                if (!self) return;
                if (result.reason != YosysExecutor::CompletionReason::Success) {
                    std::string ignored;
                    sigflow::debug::DebugSessionService().Transition(
                        std::string(projectPath.ToUTF8().data()), std::string(buildSessionId.ToUTF8().data()),
                        sigflow::debug::DebugSessionState::Failed, "Debug Yosys failed.", result.exitCode, ignored);
                    self->m_yosysExecutor.reset();
                    self->SetStatusText(wxT("TraceBridge 调试 Yosys 失败"));
                    if (workflowCompletion) workflowCompletion(false, wxT("TraceBridge 调试 Yosys 失败。"));
                    return;
                }
                std::string sourceError;
                if (!sigflow::debug::DebugOverlayBuilder().VerifyUserSourcesUntouched(
                        sourceSnapshot, sourceError)) {
                    std::string ignored;
                    sigflow::debug::DebugSessionService().Transition(
                        std::string(projectPath.ToUTF8().data()), std::string(buildSessionId.ToUTF8().data()),
                        sigflow::debug::DebugSessionState::Failed, sourceError, -1, ignored);
                    self->m_yosysExecutor.reset();
                    wxMessageBox(wxString::FromUTF8(sourceError), wxT("TraceBridge 调试构建"),
                                 wxOK | wxICON_ERROR, self);
                    if (workflowCompletion) workflowCompletion(false, wxString::FromUTF8(sourceError));
                    return;
                }
                self->m_yosysExecutor.reset();
                NextpnrExecuteRequest request;
                request.projectPath = projectPath;
                request.topModule = wxT("sf_debug_top");
                request.jsonPath = jsonPath;
                request.configuredCstPath = wxString::FromUTF8(overlay.cstPath);
                request.deviceName = targetProfile.device;
                request.familyName = targetProfile.family;
                request.executablePath = nextpnrExecutable;
                request.outputDirectory = wxFileName(jsonPath).GetPath();
                self->m_nextpnrExecutor = std::make_unique<NextpnrExecutor>();
                wxString prepError;
                if (!self->m_nextpnrExecutor->Prepare(request, prepError)) {
                    std::string ignored;
                    sigflow::debug::DebugSessionService().Transition(
                        std::string(projectPath.ToUTF8().data()), std::string(buildSessionId.ToUTF8().data()),
                        sigflow::debug::DebugSessionState::Failed, std::string(prepError.ToUTF8().data()), -1, ignored);
                    self->m_nextpnrExecutor.reset();
                    wxMessageBox(prepError, wxT("TraceBridge 调试构建"), wxOK | wxICON_ERROR, self);
                    if (workflowCompletion) workflowCompletion(false, prepError);
                    return;
                }
                NextpnrExecutor::Config config;
                config.workingDirectory = request.outputDirectory;
                config.combinedLogPath = wxFileName(request.outputDirectory, wxT("debug-nextpnr.combined.log")).GetFullPath();
                self->m_nextpnrExecutor->Execute(
                    nextpnrExecutable, self->m_nextpnrExecutor->GetArguments(), config,
                    [weakSelf](NextpnrExecutor::OutputStream stream, const wxString& text) {
                        if (!wxTheApp) return;
                        wxTheApp->CallAfter([weakSelf, stream, text] {
                            auto* frame = weakSelf.get();
                            if (frame && frame->m_terminalCtrl) frame->m_terminalCtrl->AppendProcessOutput(
                                (stream == NextpnrExecutor::OutputStream::StdErr ? wxT("[debug nextpnr stderr] ") : wxEmptyString) + text);
                        });
                    },
                    [weakSelf, projectPath, buildSessionId, pnrPath, fsPath, overlay, targetProfile,
                     packExecutable, sourceSnapshot, workflowCompletion, programAndCapture, captureRequest]
                    (const NextpnrExecutor::Result& pnrResult) {
                        if (!wxTheApp) return;
                        wxTheApp->CallAfter([weakSelf, projectPath, buildSessionId, pnrPath, fsPath,
                                             overlay, targetProfile, packExecutable, sourceSnapshot,
                                             workflowCompletion, programAndCapture, captureRequest,
                                             pnrResult] {
                            auto* self = weakSelf.get();
                            if (!self) return;
                            const wxString pnrDir = wxFileName(pnrPath).GetPath();
                            const NextpnrJobResult report = self->m_nextpnrExecutor->Finalize(
                                pnrResult.exitCode, pnrResult.combinedLog);
                                self->m_nextpnrExecutor.reset();
                            if (!report.succeeded) {
                                std::string ignored;
                                sigflow::debug::DebugSessionService().Transition(
                                    std::string(projectPath.ToUTF8().data()), std::string(buildSessionId.ToUTF8().data()),
                                    sigflow::debug::DebugSessionState::Failed, "Debug nextpnr failed.", pnrResult.exitCode, ignored);
                                self->SetStatusText(wxT("TraceBridge 调试 nextpnr 失败"));
                                if (workflowCompletion) workflowCompletion(false, wxT("TraceBridge 调试 nextpnr 失败。"));
                                return;
                            }
                            std::vector<wxString> args = { wxT("-d"), targetProfile.family };
                            if (targetProfile.family == wxT("GW2A-18")) {
                                args.push_back(wxT("--ready_as_gpio"));
                                args.push_back(wxT("--done_as_gpio"));
                            }
                            args.push_back(wxT("-o"));
                            args.push_back(fsPath);
                            args.push_back(pnrPath);
                            LaunchFpgaTool(packExecutable, args, pnrDir, self->m_terminalCtrl, wxT("debug gowin_pack"), {},
                                [weakSelf, projectPath, buildSessionId, overlay, fsPath, pnrPath,
                                 workflowCompletion, programAndCapture, captureRequest]
                                (int exitCode, const wxString&) {
                                    if (!wxTheApp) return;
                                    wxTheApp->CallAfter([weakSelf, projectPath, buildSessionId, overlay,
                                                         fsPath, pnrPath, workflowCompletion,
                                                         programAndCapture, captureRequest, exitCode] {
                                        auto* self = weakSelf.get();
                                        if (!self) return;
                                        std::string ignored;
                                        sigflow::debug::DebugSessionInfo metadata;
                                        metadata.overlayPath = overlay.wrapperPath;
                                        metadata.mergedCstPath = overlay.cstPath;
                                        metadata.netlistJsonPath = overlay.netlistJsonPath;
                                        metadata.pnrJsonPath = std::string(pnrPath.ToUTF8().data());
                                        metadata.bitstreamPath = std::string(fsPath.ToUTF8().data());
                                        metadata.bitstreamSha256 = sigflow::debug::Sha256File(metadata.bitstreamPath);
                                        metadata.resourceReportPath = metadata.pnrJsonPath;
                                        metadata.timingReportPath = metadata.pnrJsonPath;
                                        sigflow::debug::DebugSessionService service;
                                        service.UpdateBuildMetadata(std::string(projectPath.ToUTF8().data()), std::string(buildSessionId.ToUTF8().data()), metadata, ignored);
                                        service.Transition(std::string(projectPath.ToUTF8().data()), std::string(buildSessionId.ToUTF8().data()),
                                            exitCode == 0 ? sigflow::debug::DebugSessionState::Programming : sigflow::debug::DebugSessionState::Failed,
                                            exitCode == 0 ? "Debug bitstream ready for programming." : "gowin_pack failed.", exitCode, ignored);
                                        self->SetStatusText(exitCode == 0 ? wxT("TraceBridge 调试位流已生成") : wxT("TraceBridge 调试打包失败"));
                                        if (exitCode != 0) {
                                            if (workflowCompletion) workflowCompletion(false, wxT("TraceBridge 调试打包失败。"));
                                            return;
                                        }
                                        if (!programAndCapture) return;

                                        if (self->m_traceBridgeWindow) {
                                            self->m_traceBridgeWindow->SetCaptureStatus(
                                                wxT("调试位流已生成，准备下载 FPGA…"));
                                        }
                                        // Tang Nano 9K 的板载 FTDI/JTAG 打开经常失败，单次下载
                                        // 成功率很低；一键流程必须在失败时重试，而不是直接放弃。
                                        auto attemptProgram =
                                            std::make_shared<std::function<void(int)>>();
                                        *attemptProgram =
                                            [weakSelf, fsPath, captureRequest, workflowCompletion,
                                             attemptProgram](int attempt) {
                                                auto* frame = weakSelf.get();
                                                if (!frame) return;
                                                frame->RunFpgaProgram(
                                                    fsPath,
                                                    [weakSelf, attempt, captureRequest,
                                                     workflowCompletion, attemptProgram](
                                                        bool programmed, const wxString& message) {
                                                        auto* f = weakSelf.get();
                                                        if (!f) return;
                                                        if (!programmed) {
                                                            constexpr int kMaxProgramAttempts = 5;
                                                            if (attempt < kMaxProgramAttempts) {
                                                                if (f->m_traceBridgeWindow) {
                                                                    f->m_traceBridgeWindow->SetCaptureStatus(
                                                                        wxString::Format(
                                                                            wxT("FPGA 下载失败，重试 %d/%d…"),
                                                                            attempt + 1,
                                                                            kMaxProgramAttempts));
                                                                }
                                                                (*attemptProgram)(attempt + 1);
                                                                return;
                                                            }
                                                            if (workflowCompletion)
                                                                workflowCompletion(false, message);
                                                            return;
                                                        }
                                                        if (f->m_traceBridgeWindow) {
                                                            f->m_traceBridgeWindow->SetCaptureStatus(
                                                                wxT("FPGA 下载完成，开始采集…"));
                                                        }
                                                        f->RunTraceBridgeCapture(captureRequest,
                                                                                 workflowCompletion);
                                                    },
                                                    true);
                                            };
                                        (*attemptProgram)(1);
                                    });
                                });
                        });
                    });
            });
        });
    if (!started) {
        m_yosysExecutor.reset();
        wxMessageBox(wxT("无法启动调试 Yosys。"), wxT("TraceBridge 调试构建"), wxOK | wxICON_ERROR, this);
        finishWorkflow(false, wxT("无法启动调试 Yosys。"));
        return;
    }
    SetStatusText(wxT("TraceBridge 调试构建已启动"));
}

