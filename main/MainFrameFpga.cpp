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

void MainFrame::KillAsyncToolProcess(long processId)
{
    if (processId <= 0) return;
    wxProcess::Kill(static_cast<int>(processId), wxSIGKILL);
}

void MainFrame::DoFpgaSynthesis()
{
    ShowFpgaToolWindow(FpgaToolPage::Yosys);
}

// P1-8：工具链后端能力查询（UI 下拉/管理中心数据源；执行路径仍为 legacy）。
std::vector<std::string> MainFrame::AvailableToolCapabilities() const {
    return m_composer ? m_composer->Capabilities() : std::vector<std::string>{};
}

std::vector<eda::PluginInfo> MainFrame::ToolProviders(const std::string& capability) const {
    return m_composer ? m_composer->Providers(capability) : std::vector<eda::PluginInfo>{};
}

eda::PluginInfo MainFrame::DefaultToolProvider(const std::string& capability) const {
    return m_composer ? m_composer->DefaultProvider(capability) : eda::PluginInfo{};
}

void MainFrame::SetDefaultToolProvider(const std::string& capability,
                                       const std::string& pluginId) {
    sigflow::Composer::StoreDefaultProvider(capability, pluginId);
}

// P1-8：Help 菜单的 "Toolchain Backends" 子菜单（能力 → 后端 单选）。
// 菜单 id 约定：wxID_HIGHEST + 3000 + n（见 MainMenuBar::OnToolchainBackend）。
void MainFrame::BuildToolchainBackendsMenu(wxMenu* menu) {
    if (menu == nullptr) return;
    const std::vector<std::string> capabilities = AvailableToolCapabilities();
    if (capabilities.empty()) {
        menu->Append(wxID_ANY, wxT("(no toolchain backends found)"))->Enable(false);
        return;
    }
    int counter = 0;
    for (const std::string& capability : capabilities) {
        const std::vector<eda::PluginInfo> providers = ToolProviders(capability);
        if (providers.empty()) continue;
        const eda::PluginInfo current = DefaultToolProvider(capability);
        wxMenu* capabilityMenu = new wxMenu;
        for (const eda::PluginInfo& provider : providers) {
            const int menuId = wxID_HIGHEST + 3000 + counter;
            ++counter;
            wxString label = wxString::FromUTF8(provider.id.c_str());
            if (!provider.version.empty()) {
                label += wxString::Format(" (%s)", wxString::FromUTF8(provider.version.c_str()));
            }
            wxMenuItem* item = capabilityMenu->AppendRadioItem(menuId, label);
            item->Check(provider.id == current.id);
            // 绑定：切换该能力的默认后端（能力 id 通过事件字符串携带）。
            const std::string cap = capability;
            const std::string pid = provider.id;
            Bind(wxEVT_MENU, [this, cap, pid](wxCommandEvent&) {
                SetDefaultToolProvider(cap, pid);
                SetStatusText(wxString::Format(
                    "Default backend for %s set to %s",
                    wxString::FromUTF8(cap.c_str()), wxString::FromUTF8(pid.c_str())));
            }, menuId);
        }
        menu->AppendSubMenu(capabilityMenu, wxString::FromUTF8(capability.c_str()));
    }
}


#if defined(SIGFLOW_BUILD_EDU_AGENT)
namespace {
// 快照源清单与工程源文件的比较键：Windows 大小写不敏感，其它平台保持原样。
std::string AgentSourcePathKey(const std::string& value) {
#ifdef __WXMSW__
    std::string key = value;
    for (char& c : key) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return key;
#else
    return value;
#endif
}
} // namespace


eda::agent::HostJobBinding MainFrame::PrepareHostSynthesisBinding(const wxString& topModule,
                                                                  std::string& reason) {
    reason.clear();
    eda::agent::HostJobBinding binding;
    if (!m_agentGateway || m_agentProjectId.empty()) {
        reason = "agent gateway or project context is unavailable";
        return binding;
    }
    eda::agent::ProjectSnapshotState state;
    if (!m_agentGateway->ProjectState(m_agentProjectId, state)) {
        reason = "project context is unavailable";
        return binding;
    }
    // 未保存编辑缓冲不是执行输入：先让用户保存，再由保存路径刷新 revision。
    if (state.request.dirty) {
        reason = "the project has unsaved editor changes";
        return binding;
    }
    eda::agent::HostJobBindingRequest request;
    request.projectId = m_agentProjectId;
    request.jobType = "synth";
    request.expectedRevision = state.request.currentRevision;
    request.topModule = sigflow::platform::Utf8String(topModule);
    binding = m_agentGateway->PrepareHostJobBinding(request);
    if (!binding.ok) {
        reason = binding.error.empty() ? "host binding was refused" : binding.error;
    }
    return binding;
}

bool MainFrame::FreezeHostSynthesisInputs(const eda::agent::HostJobBinding& binding,
                                          const std::vector<wxString>& sourceFiles,
                                          std::vector<wxString>& frozenFiles) {
    frozenFiles.clear();
    if (!binding.ok || binding.sourceRoot.empty() || binding.sources.empty()) return false;
    // 只接受快照里登记过的相对路径：路径不在清单里就不是冻结输入。
    std::map<std::string, std::filesystem::path> byRelative;
    for (const eda::agent::SnapshotSource& source : binding.sources) {
        if (source.relativePath.empty()) return false;
        byRelative[AgentSourcePathKey(source.relativePath)] =
            binding.sourceRoot / eda::platform::PathFromUtf8(source.relativePath);
    }
    std::error_code ec;
    const std::filesystem::path projectRoot = std::filesystem::weakly_canonical(
        sigflow::platform::Utf8Path(m_currentProjectPath), ec);
    if (ec || projectRoot.empty()) return false;
    for (const wxString& file : sourceFiles) {
        const std::filesystem::path absolute =
            std::filesystem::weakly_canonical(sigflow::platform::Utf8Path(file), ec);
        if (ec || absolute.empty()) return false;
        const std::filesystem::path relative = absolute.lexically_relative(projectRoot);
        if (relative.empty() || relative == ".") return false;
        const auto found =
            byRelative.find(AgentSourcePathKey(eda::platform::RelativePathToUtf8(relative)));
        if (found == byRelative.end()) return false;
        if (!std::filesystem::is_regular_file(found->second, ec) || ec) return false;
        frozenFiles.push_back(wxString::FromUTF8(eda::platform::PathToUtf8(found->second).c_str()));
    }
    return !frozenFiles.empty();
}
#endif

void MainFrame::RunFpgaSynthesis()
{
    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox("Open a project before running FPGA synthesis.", "FPGA Synthesis",
                     wxOK | wxICON_WARNING, this);
        return;
    }
    if (!m_activeYosysJobId.IsEmpty()) {
        wxMessageBox("A Yosys synthesis job is already running. Cancel it before starting another one.",
                     "FPGA Synthesis", wxOK | wxICON_WARNING, this);
        return;
    }
    m_yosysExecutor.reset();

    const wxString yosysDirectory =JoinPath(m_currentProjectPath, "yosys");
    const wxString nextpnrDirectory =JoinPath(m_currentProjectPath, "nextpnr");
    if (!EnsureDirectory(yosysDirectory) || !EnsureDirectory(nextpnrDirectory)) {
        wxMessageBox("Unable to create the yosys and nextpnr work directories.",
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    wxString topModule;
    std::vector<wxString> sourceFiles;
    if (!LoadProjectConfig(m_currentProjectPath, topModule, sourceFiles)) {
        wxMessageBox("sigflow.project must define build.top_module and paths.source_files.",
                     "FPGA Synthesis", wxOK | wxICON_WARNING, this);
        return;
    }
    if (!IsValidVerilogIdentifier(topModule)) {
        wxMessageBox("The configured top module is not a valid Verilog identifier.",
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }
    for (const wxString& sourceFile : sourceFiles) {
        if (!wxFileExists(sourceFile)) {
            wxMessageBox("Configured source file does not exist:\n" + sourceFile,
                         "FPGA Synthesis", wxOK | wxICON_ERROR, this);
            return;
        }
    }

    FpgaProjectOptions options;
    wxString optionsError;
    if (!LoadFpgaProjectOptions(m_currentProjectPath, options, optionsError)) {
        wxMessageBox(optionsError, "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    FpgaTargetProfile targetProfile;
    if (!ResolveFpgaTargetProfile(options.targetProfileId, targetProfile, optionsError)) {
        wxMessageBox(optionsError, "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    FpgaYosysSynthesisStrategy strategy;
    if (!ParseFpgaYosysSynthesisStrategy(options.yosysStrategy, strategy)) {
        wxMessageBox("fpga.yosys_strategy must be one of: baseline, debug, resource_optimized.",
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }
    const FpgaYosysStrategyInfo& strategyInfo = GetFpgaYosysStrategyInfo(strategy);

    // ── 前置条件检查：先确认工具存在、运行时完整，**再**创建作业状态 ──
    // 旧顺序是"先建作业目录、写 run_yosys.ys，然后才去找工具"，
    // 在没有 Yosys 的机器上会平白产生一堆副作用：
    //   * 创建 inputs/scripts/logs/artifacts/reports 五个目录和 run_yosys.ys；
    //   * 留下一个 Failed 作业和一份诊断报告，面板里不断堆积"什么都没跑"的记录；
    //   * 还提示"目录和脚本已创建成功"，让用户以为综合已经开始了。
    // 正确顺序是"前置条件 → 副作用"：工具不满足就地返回，不产生任何作业状态。
    const wxString yosysExecutable = FindFpgaTool(options.yosysPath, "SIGFLOW_YOSYS", "yosys");
    if (yosysExecutable.IsEmpty()) {
        wxMessageBox(wxString("Yosys was not found. Set fpga.yosys_path in sigflow.project, "
                     "set SIGFLOW_YOSYS, or add ") +
                     sigflow::platform::WithExecutableSuffix("yosys") +
                     " to PATH.\n\nNo synthesis job was created.",
                     "FPGA Synthesis", wxOK | wxICON_WARNING, this);
        return;
    }

    const FpgaYosysRuntimeReport runtimeReport = ValidateYosysRuntime(yosysExecutable);
    if (m_terminalCtrl) {
        m_terminalCtrl->PrintOutput(runtimeReport.FormatForTerminal());
    }
    if (!runtimeReport.valid) {
        wxMessageBox("Yosys runtime preflight failed. The detailed report was printed to the "
                     "terminal.\n\nRestore the required Yosys share files before running "
                     "synthesis.\n\nNo synthesis job was created.",
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    // M2：教育版手动综合经核心 IJobService 提交，与 Agent 共用 Job/报告来源。
    if (m_composer) {
        std::string submitError;
        // SF-09：重试沿用原 Job 落盘的执行参数与绑定元数据，绝不重新冻结输入
        // （否则报告会声称"执行了当前快照"，而实际跑的是旧 Job 记录的输入）。
        const bool retrying = !m_pendingYosysRetryOf.IsEmpty() &&
            m_composer->JobService()
                .get(sigflow::platform::Utf8String(m_pendingYosysRetryOf))
                .has_value();
        std::vector<wxString> executionSources = sourceFiles;
        // 绑定事实只用与 Agent 无关的普通类型跨编译单元传递：
        //   * metadata/pluginId 写进 JobRequest（CoreJobService 在暴露 job_id 前落盘）；
        //   * capability/revision/snapshot 只用于终端提示。
        eda::Json bindingMetadata = eda::Json::object();
        std::string bindingPluginId;
        std::string bindingCapability;
        std::string bindingRevision;
        std::string bindingSnapshotId;
        bool bound = false;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
        eda::agent::HostJobBinding prepared;
#endif
        if (!retrying) {
            // 执行前冻结：已保存 + 已同步 + 当前 revision 的不可变快照。
            // 绑定失败不阻断综合（保住原有可用性），但这份报告不会进入 Agent
            // 报告选择——不把没有指纹的 Job 装扮成可信证据。
            std::string bindingReason;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
            prepared = PrepareHostSynthesisBinding(topModule, bindingReason);
            if (prepared.ok) {
                std::vector<wxString> frozen;
                if (FreezeHostSynthesisInputs(prepared, sourceFiles, frozen)) {
                    executionSources = std::move(frozen);
                    bindingMetadata = prepared.metadata;
                    bindingPluginId = prepared.pluginId;
                    bindingCapability = prepared.capability;
                    bindingRevision = prepared.revision;
                    bindingSnapshotId = prepared.snapshotId;
                    bound = true;
                } else {
                    prepared = eda::agent::HostJobBinding{};
                    bindingReason = "not every source file is part of the frozen snapshot";
                }
            }
#else
            bindingReason = "the educational agent build is disabled";
#endif
            if (!bound && m_terminalCtrl) {
                m_terminalCtrl->PrintOutput(wxString::Format(
                    "[edu-agent] this synthesis report cannot be selected for teaching: %s\n",
                    wxString::FromUTF8(bindingReason.c_str())));
            }
        }
        eda::Json synthParams{
            {"top_module", sigflow::platform::Utf8String(topModule)},
            {"strategy", sigflow::platform::Utf8String(strategyInfo.id)},
            {"target_profile", sigflow::platform::Utf8String(targetProfile.id)},
            {"target_version", sigflow::platform::Utf8String(targetProfile.version)},
            {"yosys_family", sigflow::platform::Utf8String(targetProfile.yosysFamily)},
            {"yosys_path", sigflow::platform::Utf8String(yosysExecutable)},
            {"output_json", sigflow::platform::Utf8String(
                JoinPath(yosysDirectory, topModule + ".json"))}};
        eda::Json sources = eda::Json::array();
        for (const auto& source : executionSources) {
            sources.push_back(sigflow::platform::Utf8String(source));
        }
        synthParams["source_files"] = sources;
        std::string jobId;
        if (retrying) {
            m_composer->JobService().retry(
                sigflow::platform::Utf8String(m_pendingYosysRetryOf), jobId);
        } else {
            jobId = m_composer->SubmitJob(
                "synth", sigflow::platform::Utf8String(m_currentProjectPath), synthParams,
                false, bindingMetadata, bindingPluginId, submitError);
        }
        m_pendingYosysRetryOf.clear();
        if (jobId.empty()) {
            if (submitError.empty()) submitError = "unable to retry synthesis job";
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), "FPGA Synthesis",
                         wxOK | wxICON_ERROR, this);
            return;
        }
#if defined(SIGFLOW_BUILD_EDU_AGENT)
        if (m_agentGateway) {
            // 提交后由 Gateway 重新核验落盘记录（schema/工程/revision/快照/插件/冻结输入），
            // 通过后才登记归属；之后 /jobs、/jobs/{j}/report 与教学报告选择才看得到它。
            std::string attachError;
            const bool attached = retrying
                ? m_agentGateway->RegisterHostJobBindingFromService(jobId, attachError)
                : (bound && m_agentGateway->AttachHostJobBinding(jobId, prepared, attachError));
            if (m_terminalCtrl) {
                if (attached) {
                    m_terminalCtrl->PrintOutput(wxString::Format(
                        "[edu-agent] synthesis job %s bound to %s revision %s snapshot %s\n",
                        wxString::FromUTF8(jobId.c_str()),
                        wxString::FromUTF8(bindingCapability.c_str()),
                        wxString::FromUTF8(bindingRevision.c_str()),
                        wxString::FromUTF8(bindingSnapshotId.c_str())));
                } else if (bound) {
                    m_terminalCtrl->PrintOutput(wxString::Format(
                        "[edu-agent] synthesis job %s was not bound to the current revision: %s\n",
                        wxString::FromUTF8(jobId.c_str()),
                        wxString::FromUTF8(attachError.c_str())));
                } else if (retrying) {
                    m_terminalCtrl->PrintOutput(wxString::Format(
                        "[edu-agent] retried synthesis job %s has no verified report binding: %s\n",
                        wxString::FromUTF8(jobId.c_str()),
                        wxString::FromUTF8(attachError.c_str())));
                }
            }
        }
#endif
        m_activeYosysJobId = wxString::FromUTF8(jobId.c_str());
        if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
            m_fpgaToolWindow->SetProjectContext(m_currentProjectPath, m_activeYosysJobId);
        }
        const wxString projectPath = m_currentProjectPath;
        TrackCoreJob(jobId, [this, projectPath](const eda::JobRecord& record,
                                                 const eda::JobReport& report) {
            m_activeYosysJobId.clear();
            if (m_currentProjectPath != projectPath) return;
            const bool success = record.state == eda::JobState::Succeeded;
            if (m_terminalCtrl) {
                m_terminalCtrl->PrintOutput(wxString::Format(
                    "[synth] job %s: %s\n", wxString::FromUTF8(record.id.c_str()),
                    success ? "completed" : "failed") +
                    (success ? wxString() : wxString::FromUTF8(report.diagnostics.dump().c_str())));
            }
            SetStatusText(success ? "Yosys synthesis completed" : "Yosys synthesis failed");
            if (m_projectTreePanel) m_projectTreePanel->RefreshTree();
            if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
                m_fpgaToolWindow->SetProjectContext(projectPath, wxEmptyString);
            }
        });
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                wxString::Format("[synth] submitted via IJobService: %s\n",
                                 wxString::FromUTF8(jobId.c_str())));
        }
        SetStatusText(wxString::Format("Yosys submitted (job %s)",
                                       wxString::FromUTF8(jobId.c_str())));
        return;
    }

}

void SaveYosysDiagnosticReport(const SynthesisJobPaths& paths, const wxString& jobId,
                               const wxString& status, const wxString& strategy,
                               const wxString& combinedLog, const wxString& artifactPath,
                               int durationMs, const wxString& fallbackMessage)
{
    YosysLogRecord report = FpgaYosysLogParser().Parse(combinedLog);
    report.jobId = jobId;
    report.status = status;
    report.strategy = strategy;
    report.durationMs = durationMs;
    report.combinedLogPath =JoinPath(paths.logs, "yosys.combined.log");
    report.stdoutLogPath =JoinPath(paths.logs, "yosys.stdout.log");
    report.stderrLogPath =JoinPath(paths.logs, "yosys.stderr.log");
    report.artifactPath = artifactPath;
    report.jobManifestPath = paths.manifest;
    report.inputManifestPath =JoinPath(paths.inputs, "file-list.json");
    report.runtimeManifestPath =JoinPath(paths.reports, "runtime-manifest.json");
    report.scriptPath =JoinPath(paths.scripts, "run_yosys.ys");
    if (!fallbackMessage.IsEmpty() && report.rootCause.IsEmpty() && status != "Succeeded") {
        report.rootCause = "YOSYS_PLATFORM_FAILURE";
        report.rootSuggestion = fallbackMessage;
    }
    wxString ignoredError;
    FpgaYosysReport::Save(report,JoinPath(paths.reports, "synthesis.analysis.json"),JoinPath(paths.reports, "synthesis.summary.md"), ignoredError);
}

void SaveNextpnrDiagnosticReport(const wxString& projectPath, int exitCode,
                                  const wxString& combinedLog,
                                  const wxString& fallbackMessage,
                                  const wxString& reportPath = wxEmptyString)
{
    // reportPath 可能来自 Windows 风格（C:\a\b）或 POSIX 风格（/a/b）路径，
    // 不能写死 BeforeLast('\\')——那在 Linux 上会找不到分隔符而返回整串。
    // wxFileName::GetPath() 会按平台正确处理两种分隔符。
    const wxString reportDir = reportPath.IsEmpty()
        ? JoinPath(projectPath, "nextpnr")
        : wxFileName(reportPath).GetPath();
    if (!wxDir::Exists(reportDir)) {
        wxFileName::Mkdir(reportDir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    }

    NextpnrRunRecord record;
    record.exitCode = exitCode;
    record.toolName = "nextpnr-himbaechel";
    record.stdoutRaw = combinedLog;
    record.workingDir = reportDir;

    NextpnrLogParser parser;
    parser.Parse(combinedLog, wxEmptyString, record);

    if (!fallbackMessage.IsEmpty() && record.classifiedErrors.empty()) {
        NextpnrLogEvent fallback;
        fallback.rawLine = fallbackMessage;
        fallback.category = "error";
        fallback.chineseDesc = fallbackMessage;
        record.classifiedErrors.push_back(fallback);
    }

    NextpnrReport report;
    const wxString outputPath = reportPath.IsEmpty()
        ?JoinPath(reportDir, "route.analysis.json")
        : reportPath;
    report.SaveReport(record, outputPath);
}

void MainFrame::DoFpgaCancelSynthesis()
{
    if (m_composer && sigflow::Composer::UseJobService() &&
        !m_activeYosysJobId.IsEmpty()) {
        const std::string jobId = sigflow::platform::Utf8String(m_activeYosysJobId);
        if (m_composer->JobService().cancel(jobId, "User cancelled synthesis.")) {
            SetStatusText("Yosys synthesis cancellation requested");
            return;
        }
    }
    if (!m_yosysExecutor || m_yosysExecutor->GetState() != YosysExecutor::State::Running) {
        wxMessageBox("There is no active Yosys synthesis job to cancel.", "FPGA Synthesis",
                     wxOK | wxICON_INFORMATION, this);
        return;
    }

    m_yosysExecutor->Cancel();
    if (m_terminalCtrl) {
        m_terminalCtrl->AppendProcessOutput("[Yosys] cancellation requested.\n");
    }
    SetStatusText("Yosys synthesis cancellation requested");
}

void MainFrame::DoFpgaShowSynthesisJobs()
{
    ShowFpgaToolWindow(FpgaToolPage::Yosys);
}

void MainFrame::DoFpgaOpenSynthesisReport()
{
    DoFpgaShowSynthesisJobs();
}

void MainFrame::DoFpgaRetrySynthesis()
{
    DoFpgaShowSynthesisJobs();
}

void MainFrame::DoFpgaRoute()
{
    ShowFpgaToolWindow(FpgaToolPage::Nextpnr);
}

void MainFrame::DoFpgaCancelRoute()
{
    if (m_composer && sigflow::Composer::UseJobService() &&
        !m_activeNextpnrJobId.IsEmpty()) {
        const std::string jobId = sigflow::platform::Utf8String(m_activeNextpnrJobId);
        if (m_composer->JobService().cancel(jobId, "User cancelled place and route.")) {
            SetStatusText("nextpnr place and route cancellation requested");
            return;
        }
    }
    if (!m_nextpnrExecutor) {
        wxMessageBox("There is no active nextpnr place and route job to cancel.",
                     "FPGA Place and Route", wxOK | wxICON_INFORMATION, this);
        return;
    }
    if (m_nextpnrExecutor->GetState() == NextpnrExecutor::State::Running) {
        m_nextpnrExecutor->Cancel();
        if (m_terminalCtrl) {
            m_terminalCtrl->AppendProcessOutput("[nextpnr] cancellation requested.\n");
        }
        SetStatusText("nextpnr place and route cancellation requested");
        return;
    }
    // 进程还没启动（Idle）：标记取消，RunFpgaRoute 会检查并中止
    if (m_nextpnrExecutor->GetState() == NextpnrExecutor::State::Idle) {
        m_routeCancelRequested = true;
        SetStatusText("nextpnr place and route cancelled before start");
        return;
    }
    // 进程已结束
    wxMessageBox("The nextpnr process has already completed.",
                 "FPGA Place and Route", wxOK | wxICON_INFORMATION, this);
}

void MainFrame::RunFpgaRoute()
{
    m_routeCancelRequested = false;

    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox("Open a project before running FPGA place and route.", "FPGA Place and Route",
                     wxOK | wxICON_WARNING, this);
        return;
    }

    if (m_nextpnrExecutor && m_nextpnrExecutor->GetState() == NextpnrExecutor::State::Running) {
        wxMessageBox("A nextpnr place and route job is already running.",
                     "FPGA Place and Route", wxOK | wxICON_WARNING, this);
        return;
    }

    const wxString yosysDirectory =JoinPath(m_currentProjectPath, "yosys");
    const wxString nextpnrDirectory =JoinPath(m_currentProjectPath, "nextpnr");
    if (!EnsureDirectory(yosysDirectory) || !EnsureDirectory(nextpnrDirectory)) {
        wxMessageBox("Unable to create the yosys and nextpnr work directories.",
                     "FPGA Place and Route", wxOK | wxICON_ERROR, this);
        return;
    }

    wxString topModule;
    std::vector<wxString> sourceFiles;
    if (!LoadProjectConfig(m_currentProjectPath, topModule, sourceFiles) ||
        !IsValidVerilogIdentifier(topModule)) {
        wxMessageBox("sigflow.project must define a valid build.top_module before place and route.",
                     "FPGA Place and Route", wxOK | wxICON_WARNING, this);
        return;
    }

    const wxString readmePath =JoinPath(nextpnrDirectory, "README.md");
    if (!wxFileExists(readmePath) && !WriteUtf8File(readmePath, BuildNextpnrReadme())) {
        wxMessageBox("Unable to write nextpnr configuration instructions.",
                     "FPGA Place and Route", wxOK | wxICON_ERROR, this);
        return;
    }

    FpgaProjectOptions options;
    wxString optionsError;
    if (!LoadFpgaProjectOptions(m_currentProjectPath, options, optionsError)) {
        wxMessageBox(optionsError, "FPGA Place and Route", wxOK | wxICON_ERROR, this);
        return;
    }

    FpgaTargetProfile targetProfile;
    if (!ResolveFpgaTargetProfile(options.targetProfileId, targetProfile, optionsError)) {
        wxMessageBox(optionsError, "FPGA Place and Route", wxOK | wxICON_ERROR, this);
        return;
    }

    const wxString nextpnrExecutable =
        FindFpgaTool(options.nextpnrPath, "SIGFLOW_NEXTPNR", "nextpnr-himbaechel");
    if (nextpnrExecutable.IsEmpty()) {
        wxMessageBox("nextpnr was not found. Set fpga.nextpnr_path in sigflow.project, "
                     "set SIGFLOW_NEXTPNR, or add the correct nextpnr executable to PATH.",
                     "FPGA Place and Route", wxOK | wxICON_WARNING, this);
        return;
    }

    // ── nextpnr 运行时环境检查 ──
    {
        const wxString exeDir = wxFileName(nextpnrExecutable).GetPath();
        const wxString shareDir =JoinPath(JoinPath(exeDir, ".."), "share");
        NextpnrRuntimeReport rtReport = ValidateNextpnrRuntime(nextpnrExecutable, shareDir);
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(rtReport.FormatForTerminal());
        }
        if (!rtReport.valid) {
            wxMessageBox(rtReport.FormatForTerminal(),
                         "FPGA Place and Route",
                         wxOK | wxICON_ERROR, this);
            return;
        }
    }

    const wxString yosysJson = JoinPath(yosysDirectory, topModule + ".json");
    if (!wxFileExists(yosysJson)) {
        wxMessageBox("The Tang Nano 9K netlist was not found:\n" + yosysJson +
                     "\n\nRun FPGA > Synthesis and wait for Yosys to finish before place and route.",
                     "FPGA Place and Route", wxOK | wxICON_WARNING, this);
        return;
    }

    ArtifactValidator artifactValidator;
    NetlistArtifactReport artifactReport;
    if (!artifactValidator.ValidateYosysJson(yosysJson, topModule, artifactReport)) {
        wxMessageBox("The Yosys JSON netlist is not a valid artifact:\n" +
                         artifactReport.message + "\n\n" + yosysJson,
                     "FPGA Place and Route", wxOK | wxICON_ERROR, this);
        return;
    }

    // ── 提取用户配置的 CST 路径 ──
    wxString configuredCstPath;
    if (!options.nextpnrArgs.empty()) {
        for (const auto& arg : options.nextpnrArgs) {
            if (arg.StartsWith(wxT("cst="))) {
                configuredCstPath = arg.Mid(4);
                break;
            }
        }
    }

    // M2：教育版手动布线经核心 IJobService 提交，与 Agent 共用 Job/报告来源。
    if (m_composer && sigflow::Composer::UseJobService()) {
        std::string submitError;
        eda::Json pnrParams{
            {"top_module", sigflow::platform::Utf8String(topModule)},
            {"netlist", sigflow::platform::Utf8String(yosysJson)},
            {"device", sigflow::platform::Utf8String(targetProfile.device)},
            {"family", sigflow::platform::Utf8String(targetProfile.family)},
            {"cst", sigflow::platform::Utf8String(configuredCstPath)},
            {"nextpnr_path", sigflow::platform::Utf8String(nextpnrExecutable)},
            {"output", sigflow::platform::Utf8String(
                JoinPath(nextpnrDirectory, topModule + ".pnr.json"))}};
        std::string jobId;
        if (!m_pendingNextpnrRetryOf.IsEmpty() &&
            m_composer->JobService().get(sigflow::platform::Utf8String(m_pendingNextpnrRetryOf))) {
            m_composer->JobService().retry(
                sigflow::platform::Utf8String(m_pendingNextpnrRetryOf), jobId);
        } else {
            jobId = m_composer->SubmitJob(
                "pnr", sigflow::platform::Utf8String(m_currentProjectPath), pnrParams,
                false, submitError);
        }
        m_pendingNextpnrRetryOf.clear();
        if (jobId.empty()) {
            if (submitError.empty()) submitError = "unable to retry place-and-route job";
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), "FPGA Place and Route",
                         wxOK | wxICON_ERROR, this);
            return;
        }
        m_activeNextpnrJobId = wxString::FromUTF8(jobId.c_str());
        const wxString projectPath = m_currentProjectPath;
        TrackCoreJob(jobId, [this, projectPath](const eda::JobRecord& record,
                                                 const eda::JobReport& report) {
            m_activeNextpnrJobId.clear();
            if (m_currentProjectPath != projectPath) return;
            const bool success = record.state == eda::JobState::Succeeded;
            if (m_terminalCtrl) {
                m_terminalCtrl->PrintOutput(wxString::Format(
                    "[pnr] job %s: %s\n", wxString::FromUTF8(record.id.c_str()),
                    success ? "completed" : "failed") +
                    (success ? wxString() : wxString::FromUTF8(report.diagnostics.dump().c_str())));
            }
            SetStatusText(success ? "nextpnr completed" : "nextpnr failed");
            if (m_fpgaToolWindow) m_fpgaToolWindow->SetRouteActiveJob(wxEmptyString);
            if (m_projectTreePanel) m_projectTreePanel->RefreshTree();
        });
        if (m_fpgaToolWindow) {
            m_fpgaToolWindow->SetRouteActiveJob(m_activeNextpnrJobId);
        }
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                wxString::Format("[pnr] submitted via IJobService: %s\n",
                                 wxString::FromUTF8(jobId.c_str())));
        }
        SetStatusText(wxString::Format("nextpnr submitted (job %s)",
                                       wxString::FromUTF8(jobId.c_str())));
        return;
    }

}

void MainFrame::DoFpgaProgram()
{
    ShowFpgaToolWindow(FpgaToolPage::Programmer);
}

void MainFrame::RunFpgaPack()
{
    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox("Open a project before building an FPGA bitstream.", "FPGA Build .fs",
                     wxOK | wxICON_WARNING, this);
        return;
    }

    wxString topModule;
    std::vector<wxString> sourceFiles;
    if (!LoadProjectConfig(m_currentProjectPath, topModule, sourceFiles)) {
        wxMessageBox("sigflow.project must define build.top_module and paths.source_files.",
                     "FPGA Build .fs", wxOK | wxICON_WARNING, this);
        return;
    }

    FpgaProjectOptions options;
    wxString optionsError;
    if (!LoadFpgaProjectOptions(m_currentProjectPath, options, optionsError)) {
        wxMessageBox(optionsError, "FPGA Build .fs", wxOK | wxICON_ERROR, this);
        return;
    }

    FpgaTargetProfile targetProfile;
    if (!ResolveFpgaTargetProfile(options.targetProfileId, targetProfile, optionsError)) {
        wxMessageBox(optionsError, "FPGA Build .fs", wxOK | wxICON_ERROR, this);
        return;
    }

    const wxString nextpnrDirectory =JoinPath(m_currentProjectPath, "nextpnr");
    const wxString pnrJsonPath = JoinPath(nextpnrDirectory, topModule + ".pnr.json");
    const wxString bitstreamPath = JoinPath(nextpnrDirectory, topModule + ".fs");
    const wxString manifestPath = JoinPath(nextpnrDirectory, topModule + ".pack.manifest.json");
    FpgaPackService packService;
    if (!packService.ValidateInput(pnrJsonPath, optionsError)) {
        wxMessageBox(optionsError + "\n\nRun FPGA > Place and Route successfully before packing.",
                     "FPGA Build .fs", wxOK | wxICON_WARNING, this);
        return;
    }

    const wxString packExecutable =
        FindFpgaTool(options.gowinPackPath, "SIGFLOW_GOWIN_PACK", "gowin_pack");
    if (packExecutable.IsEmpty()) {
        wxMessageBox("gowin_pack was not found. Set fpga.gowin_pack_path in sigflow.project, "
                     "set SIGFLOW_GOWIN_PACK, install it under "
                     "external/fpga-tools/runtime/apicula/Scripts, or add it to PATH.",
                     "FPGA Build .fs", wxOK | wxICON_WARNING, this);
        return;
    }

    const std::vector<wxString> defaultPackArgs = {
        "-d", "${device}", "-o", "${fs_output}", "${pnr_json}",
    };
    const std::vector<wxString>& configuredArgs =
        options.gowinPackArgs.empty() ? defaultPackArgs : options.gowinPackArgs;
    std::vector<wxString> arguments;
    arguments.reserve(configuredArgs.size() + 5);
    bool includesPnrJson = false;
    bool includesBitstream = false;
    bool includesDevice = false;
    for (wxString argument : configuredArgs) {
        if (argument.Contains("${pnr_json}")) {
            includesPnrJson = true;
            argument.Replace("${pnr_json}", pnrJsonPath);
        }
        if (argument.Contains("${fs_output}")) {
            includesBitstream = true;
            argument.Replace("${fs_output}", bitstreamPath);
        }
        if (argument.Contains("${device}")) {
            includesDevice = true;
            argument.Replace("${device}", targetProfile.family);
        }
        arguments.push_back(argument);
    }
    if (!includesDevice) {
        arguments.insert(arguments.begin(), { "-d", targetProfile.family });
    }
    if (!includesBitstream) {
        arguments.insert(arguments.end(), { "-o", bitstreamPath });
    }
    if (!includesPnrJson) {
        arguments.push_back(pnrJsonPath);
    }

    FpgaPackRequest packRequest;
    packRequest.pnrJsonPath = pnrJsonPath;
    packRequest.bitstreamPath = bitstreamPath;
    packRequest.executablePath = packExecutable;
    packRequest.device = targetProfile.family;

    if (!m_composer) {
        wxMessageBox("Core JobService is not available.", "FPGA Build .fs", wxOK | wxICON_ERROR, this);
        return;
    }
    {
        std::string submitError;
        eda::Json packParams{
            {"pnr_json", sigflow::platform::Utf8String(pnrJsonPath)},
            {"device", sigflow::platform::Utf8String(targetProfile.family)},
            {"output", sigflow::platform::Utf8String(bitstreamPath)},
            {"gowin_pack_path", sigflow::platform::Utf8String(packExecutable)}};
        packParams["arguments"] = eda::Json::array();
        for (const auto& argument : arguments) {
            packParams["arguments"].push_back(sigflow::platform::Utf8String(argument));
        }
        const std::string jobId = m_composer->SubmitJob(
            "pack", sigflow::platform::Utf8String(m_currentProjectPath), packParams, false,
            submitError);
        if (jobId.empty()) {
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), "FPGA Build .fs",
                         wxOK | wxICON_ERROR, this);
            return;
        }
        const wxString projectPath = m_currentProjectPath;
        TrackCoreJob(jobId, [this, projectPath, packRequest, manifestPath]
                            (const eda::JobRecord& record, const eda::JobReport& jobReport) {
            if (m_currentProjectPath != projectPath) return;
            FpgaPackService service;
            FpgaPackReport report;
            service.Finalize(packRequest, jobReport.exitCode, report);
            report.success = record.state == eda::JobState::Succeeded && report.success;
            wxString manifestError;
            const bool manifestWritten = service.WriteManifest(manifestPath, report, manifestError);
            if (m_fpgaToolWindow) {
                m_fpgaToolWindow->SetPackResult(report.bitstreamPath, report.success,
                                                report.message);
            }
            if (m_terminalCtrl) {
                wxString message = "[gowin_pack] " + report.message + "\n";
                if (!manifestWritten) message += "Manifest write failed: " + manifestError + "\n";
                m_terminalCtrl->PrintOutput(message);
            }
            SetStatusText(report.success ? "Apicula .fs bitstream created"
                                         : "Apicula packing failed");
            if (m_projectTreePanel) m_projectTreePanel->RefreshTree();
        });
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                wxString::Format("[pack] submitted via IJobService: %s\n",
                                 wxString::FromUTF8(jobId.c_str())));
        }
        SetStatusText(wxString::Format("Apicula gowin_pack submitted (job %s)",
                                       wxString::FromUTF8(jobId.c_str())));
    }
}

void MainFrame::RunFpgaProgram(
    const wxString& bitstreamPath,
    std::function<void(bool, const wxString&)> completion,
    bool confirmProgramming)
{
    const auto finish = [&completion](bool success, const wxString& message) {
        if (completion) completion(success, message);
    };
    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox("Open a project before programming an FPGA board.", "FPGA Program Board",
                     wxOK | wxICON_WARNING, this);
        finish(false, wxT("未打开 SigFlow 项目。"));
        return;
    }

    FpgaProjectOptions options;
    wxString optionsError;
    if (!LoadFpgaProjectOptions(m_currentProjectPath, options, optionsError)) {
        wxMessageBox(optionsError, "FPGA Program Board", wxOK | wxICON_ERROR, this);
        finish(false, optionsError);
        return;
    }

    FpgaTargetProfile targetProfile;
    if (!ResolveFpgaTargetProfile(options.targetProfileId, targetProfile, optionsError)) {
        wxMessageBox(optionsError, "FPGA Program Board", wxOK | wxICON_ERROR, this);
        finish(false, optionsError);
        return;
    }

    const wxString loaderExecutable = FindFpgaTool(
        options.openFpgaLoaderPath, "SIGFLOW_OPENFPGALOADER", "openFPGALoader");
    if (loaderExecutable.IsEmpty()) {
        wxMessageBox("openFPGALoader was not found. Set fpga.openfpgaloader_path in "
                     "sigflow.project, set SIGFLOW_OPENFPGALOADER, install it under "
                     "external/fpga-tools/runtime/openfpgaloader/bin, or add it to PATH.",
                     "FPGA Program Board", wxOK | wxICON_WARNING, this);
        finish(false, wxT("找不到 openFPGALoader。"));
        return;
    }

    if (bitstreamPath.IsEmpty() || !wxFileExists(bitstreamPath)) {
        wxMessageBox("Select an existing Apicula .fs bitstream before programming.",
                     "FPGA Program Board", wxOK | wxICON_WARNING, this);
        finish(false, wxT("调试位流不存在。"));
        return;
    }
    if (!m_activeDebugSessionId.IsEmpty()) {
        sigflow::debug::BuildPreflightRequest preflightRequest;
        preflightRequest.projectPath = std::string(m_currentProjectPath.ToUTF8().data());
        preflightRequest.sessionId = std::string(m_activeDebugSessionId.ToUTF8().data());
        preflightRequest.bitstreamPath = std::string(bitstreamPath.ToUTF8().data());
        sigflow::debug::BuildPreflightResult preflightResult;
        std::string validationError;
        if (!sigflow::debug::TraceBridgeBuildPreflightService::Run(
                preflightRequest, preflightResult, validationError)) {
            wxMessageBox(wxString::FromUTF8(
                              ("Refusing to program: " + validationError).c_str()),
                          "TraceBridge bitstream validation",
                          wxOK | wxICON_ERROR, this);
            finish(false, wxString::FromUTF8(
                              ("位流校验失败：" + validationError).c_str()));
            return;
        }
    }

    if (confirmProgramming &&
        wxMessageBox(wxT("即将把当前 TraceBridge 调试位流下载到 FPGA。\n"
                         "这会覆盖板上的现有 SRAM 镜像，确认继续吗？"),
                     wxT("确认下载调试位流"), wxYES_NO | wxICON_WARNING, this) != wxYES) {
        SetStatusText(wxT("用户取消 FPGA 下载"));
        finish(false, wxT("用户取消 FPGA 下载。"));
        return;
    }
    // 传 -v：FlashJob 会从输出里读取 Gowin 状态寄存器，判断位流是否真的被 FPGA 接受。
    const std::vector<wxString> defaultLoaderArgs =
        { "-b", targetProfile.programmerBoard, "-v", "${bitstream}" };
    const std::vector<wxString>& configuredArgs =
        options.openFpgaLoaderArgs.empty() ? defaultLoaderArgs : options.openFpgaLoaderArgs;
    std::vector<wxString> arguments;
    arguments.reserve(configuredArgs.size() + 1);
    bool includesBitstream = false;
    for (wxString argument : configuredArgs) {
        if (argument.Contains("${bitstream}")) {
            includesBitstream = true;
            argument.Replace("${bitstream}", bitstreamPath);
        }
        arguments.push_back(argument);
    }
    if (!includesBitstream) {
        arguments.push_back(bitstreamPath);
    }
    // 用户通过 sigflow.project 自定义参数时也要带 -v，否则拿不到状态寄存器。
    if (std::find(arguments.begin(), arguments.end(), wxString(wxS("-v"))) == arguments.end()) {
        arguments.insert(arguments.begin(), wxString(wxS("-v")));
    }

    const wxString programmingProjectPath = m_currentProjectPath;
    const wxString programmingSessionId = m_activeDebugSessionId;

    if (!m_composer) {
        wxMessageBox("Core JobService is not available.", "FPGA Program Board", wxOK | wxICON_ERROR, this);
        finish(false, "Core JobService is not available.");
        return;
    }
    {
        std::string submitError;
        eda::Json flashParams{
            {"bitstream", sigflow::platform::Utf8String(bitstreamPath)},
            {"board", sigflow::platform::Utf8String(targetProfile.programmerBoard)},
            {"openfpgaloader_path", sigflow::platform::Utf8String(loaderExecutable)}};
        flashParams["arguments"] = eda::Json::array();
        for (const auto& argument : arguments) {
            flashParams["arguments"].push_back(sigflow::platform::Utf8String(argument));
        }
        const std::string jobId = m_composer->SubmitJob(
            "flash", sigflow::platform::Utf8String(m_currentProjectPath), flashParams,
            true, submitError);
        if (jobId.empty()) {
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), "FPGA Program Board",
                         wxOK | wxICON_ERROR, this);
            finish(false, wxString::FromUTF8(submitError.c_str()));
            return;
        }
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(
                wxString::Format("[flash] submitted via IJobService: %s\n",
                                 wxString::FromUTF8(jobId.c_str())));
        }
        TrackCoreJob(jobId, [this, programmingProjectPath, programmingSessionId, completion]
                            (const eda::JobRecord& record, const eda::JobReport& report) {
            const bool success = record.state == eda::JobState::Succeeded;
            if (!programmingProjectPath.IsEmpty() && !programmingSessionId.IsEmpty()) {
                std::string ignored;
                sigflow::debug::DebugSessionService().Transition(
                    sigflow::platform::Utf8String(programmingProjectPath),
                    sigflow::platform::Utf8String(programmingSessionId),
                    success ? sigflow::debug::DebugSessionState::Armed
                            : sigflow::debug::DebugSessionState::Failed,
                    success ? "openFPGALoader programming completed."
                            : "openFPGALoader programming failed.",
                    report.exitCode, ignored);
            }
            const wxString message = success ? wxT("openFPGALoader programming completed")
                                             : wxT("openFPGALoader programming failed");
            if (m_terminalCtrl) m_terminalCtrl->PrintOutput("[openFPGALoader] " + message + "\n");
            SetStatusText(message);
            if (completion) completion(success, message);
        });
        SetStatusText(wxString::Format("openFPGALoader submitted (job %s)",
                                       wxString::FromUTF8(jobId.c_str())));
    }
}

void MainFrame::DoFpgaPinBinding()
{
    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox("Open a project before configuring FPGA pin bindings.",
            "FPGA Pin Binding", wxOK | wxICON_WARNING, this);
        return;
    }

    wxString topModule;
    std::vector<wxString> sourceFiles;
    if (!LoadProjectConfig(m_currentProjectPath, topModule, sourceFiles)) {
        wxMessageBox("sigflow.project must define build.top_module and paths.source_files.",
            "FPGA Pin Binding", wxOK | wxICON_WARNING, this);
        return;
    }

    if (m_fpgaPinBindingPanel) {
        m_fpgaPinBindingPanel->LoadProject(m_currentProjectPath, topModule);
    }

    // 切换到引脚绑定标签页
    wxAuiNotebook* rightNotebook = dynamic_cast<wxAuiNotebook*>(
        m_fpgaPinBindingPanel->GetParent());
    if (rightNotebook) {
        for (size_t i = 0; i < rightNotebook->GetPageCount(); ++i) {
            if (rightNotebook->GetPage(i) == m_fpgaPinBindingPanel) {
                rightNotebook->SetSelection(i);
                break;
            }
        }
    }
}

// ==================== 忙碌指示器 ====================

