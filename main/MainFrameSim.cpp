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

void MainFrame::LayoutBusyIndicator()
{
    if (!m_busyIndicator || !GetStatusBar()) return;
    wxRect rect;
    GetStatusBar()->GetFieldRect(0, rect);
    int h = rect.height - 4;
    m_busyIndicator->SetSize(rect.x + 4, rect.y + 2, h, h);
}

void MainFrame::ShowBusyIndicator(const wxString& text)
{
    if (!m_busyIndicator) return;
    LayoutBusyIndicator();
    m_busyIndicator->Start();
    m_busyIndicator->Show();
    if (!text.IsEmpty()) {
        int indicatorWidth = m_busyIndicator->GetSize().GetWidth() + 8;
        int spaceWidth = GetStatusBar()->GetTextExtent(" ").GetWidth();
        int numSpaces = (spaceWidth > 0) ? (indicatorWidth / spaceWidth + 1) : 6;
        SetStatusText(wxString(' ', numSpaces) + text, 0);
    }
    GetStatusBar()->Update();
    wxYield();
}

void MainFrame::HideBusyIndicator(const wxString& text)
{
    if (!m_busyIndicator) return;
    m_busyIndicator->Stop();
    m_busyIndicator->Hide();
    SetStatusText(text, 0);
}

// ==================== 仿真 ====================

void MainFrame::DoSimCompile()
{
    SIGFLOW_LOG("=== DoSimCompile ENTER ===\n");

    const wxString projectPath = m_currentProjectPath;
    if (projectPath.IsEmpty()) {
        wxMessageBox(wxT("请先打开项目"), wxT("编译仿真"), wxOK | wxICON_WARNING);
        return;
    }

    wxString topModule;
    std::vector<wxString> verilogFiles;
    if (!LoadProjectConfig(projectPath, topModule, verilogFiles)) {
        SIGFLOW_LOG("Failed to load project config, falling back to manual mode\n");
        wxString srcDir =JoinPath(projectPath, "src");
        wxString libDir =JoinPath(projectPath, "lib");
        if (wxDir::Exists(srcDir)) {
            wxDir dir;
            if (dir.Open(srcDir)) {
                wxString filename;
                bool hasFile = dir.GetFirst(&filename, "*.v", wxDIR_FILES);
                while (hasFile) {
                    verilogFiles.push_back(JoinPath(srcDir, filename));
                    hasFile = dir.GetNext(&filename);
                }
            }
        }
        if (wxDir::Exists(libDir)) {
            wxDir dir;
            if (dir.Open(libDir)) {
                wxString filename;
                bool hasFile = dir.GetFirst(&filename, "*.v", wxDIR_FILES);
                while (hasFile) {
                    verilogFiles.push_back(JoinPath(libDir, filename));
                    hasFile = dir.GetNext(&filename);
                }
            }
        }
        if (verilogFiles.empty()) {
            wxMessageBox(wxT("项目中没有找到 Verilog 文件\n请确保项目包含 src/ 或 lib/ 目录"),
                         wxT("编译仿真"), wxOK | wxICON_WARNING);
            return;
        }
        wxFileName projectFn(projectPath);
        wxString defaultTopModule = projectFn.GetFullName();
        wxString prompt;
        prompt.Printf(wxT("找到 %u 个 Verilog 文件\n请输入顶层模块名称:"), (unsigned)verilogFiles.size());
        wxTextEntryDialog dialog(NULL, prompt, wxT("编译仿真"), defaultTopModule);
        if (dialog.ShowModal() != wxID_OK) return;
        topModule = dialog.GetValue();
        if (topModule.IsEmpty()) {
            wxMessageBox(wxT("顶层模块名称不能为空"), wxT("编译仿真"), wxOK | wxICON_WARNING);
            return;
        }
    } else {
        wxString confirmMsg = wxT("从 sigflow.project 读取的配置:\n顶层模块: ");
        confirmMsg += topModule;
        confirmMsg += wxT("\n源文件数: ");
        confirmMsg += wxString::Format(wxT("%u"), (unsigned)verilogFiles.size());
        confirmMsg += wxT("\n\n确认编译?");
        
        int result = wxMessageBox(confirmMsg, wxT("编译仿真"), wxYES_NO | wxICON_QUESTION);
        if (result != wxYES) {
            return;
        }
    }
    if (topModule.IsEmpty()) {
        wxMessageBox(wxT("顶层模块名称不能为空"), wxT("编译仿真"), wxOK | wxICON_WARNING);
        return;
    }

    if (!m_simEngine) {
        m_simEngine = std::make_shared<SimulationEngine>();
    }
    const std::shared_ptr<SimulationEngine> engine = m_simEngine;
    engine->SetProjectRoot(projectPath);
    engine->SetCompileOutputCallback([](const wxString& line, bool isError) {
        SIGFLOW_LOG(isError ? "[ERR] " : "[OUT] ");
        SIGFLOW_LOG(line.ToUTF8().data());
        SIGFLOW_LOG("\n");
    });

    auto* menuBar = static_cast<MainMenuBar*>(GetMenuBar());
    menuBar->SetSimulationBusy(true);
    ShowBusyIndicator(wxT("正在编译仿真模型..."));

    if (!m_composer) {
        HideBusyIndicator(wxT("编译失败"));
        menuBar->SetSimulationBusy(false);
        wxMessageBox(wxT("Core JobService 不可用"), wxT("编译失败"), wxOK | wxICON_ERROR, this);
        return;
    }
    {
        EnsureGuiSimProviders();
        eda::Json params{{"top_module", sigflow::platform::Utf8String(topModule)}};
        params["source_files"] = eda::Json::array();
        for (const auto& file : verilogFiles)
            params["source_files"].push_back(sigflow::platform::Utf8String(file));
        std::string submitError;
        const std::string jobId = m_composer->SubmitJob(
            "sim.gui.build", sigflow::platform::Utf8String(projectPath), params,
            false, submitError);
        if (jobId.empty()) {
            HideBusyIndicator(wxT("编译失败"));
            menuBar->SetSimulationBusy(false);
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), wxT("编译失败"),
                         wxOK | wxICON_ERROR, this);
            return;
        }
        m_activeCoreSimJobId = jobId;
        const wxString jobsRoot = wxString::FromUTF8(m_composer->JobServiceRoot().c_str());
        TrackCoreJob(jobId, [this, engine, projectPath, jobsRoot]
                            (const eda::JobRecord& record, const eda::JobReport& report) {
            if (m_activeCoreSimJobId == record.id) m_activeCoreSimJobId.clear();
            if (m_currentProjectPath != projectPath) return;
            const bool success = record.state == eda::JobState::Succeeded;
            auto* bar = static_cast<MainMenuBar*>(GetMenuBar());
            if (bar) bar->SetSimulationBusy(false);
            HideBusyIndicator(success ? wxT("编译完成") : wxT("编译失败"));
            if (success) {
                const wxString reportPath = JoinPath(JoinPath(JoinPath(
                    jobsRoot, "sim.gui.build"), wxString::FromUTF8(record.id.c_str())),
                    "reports/job-report.json");
                wxMessageBox(wxT("编译成功!\nDLL路径: ") +
                    engine->GetLastCompileResult().dllPath + wxT("\nJob 报告: ") + reportPath,
                    wxT("编译完成"), wxOK | wxICON_INFORMATION, this);
            } else {
                wxMessageBox(wxT("编译失败\n\n") +
                    wxString::FromUTF8(report.diagnostics.dump().c_str()),
                    wxT("编译失败"), wxOK | wxICON_ERROR, this);
            }
        });
    }
}

void MainFrame::DoSimRun()
{
    // 1. 确保项目已打开
    if (m_currentProjectPath.IsEmpty()) {
        wxMessageBox(wxT("请先打开项目"), wxT("运行仿真"), wxOK | wxICON_WARNING);
        return;
    }

    // 2. 初始化仿真引擎（如果尚未初始化）
    if (!m_simEngine) {
        m_simEngine = std::make_shared<SimulationEngine>();
    }
    const std::shared_ptr<SimulationEngine> engine = m_simEngine;
    const wxString projectPath = m_currentProjectPath;
    engine->SetProjectRoot(projectPath);

    // 3. 读取配置获取顶层模块名
    wxString topModule;
    std::vector<wxString> verilogFiles;
    if (!LoadProjectConfig(projectPath, topModule, verilogFiles)) {
        wxMessageBox(wxT("无法读取项目配置"), wxT("运行仿真"), wxOK | wxICON_WARNING);
        return;
    }

    // 4. 设置顶层模块名并检查 DLL 是否存在
    engine->SetTopModule(topModule);
    if (!engine->IsCompiled(topModule)) {
        wxMessageBox(wxT("没有可用的编译结果，请先编译"), wxT("运行仿真"), wxOK | wxICON_WARNING);
        return;
    }

    // 5. 设置编译输出回调
    engine->SetCompileOutputCallback([](const wxString& line, bool isError) {
        SIGFLOW_LOG(isError ? "[SIM-ERR] " : "[SIM-OUT] ");
        SIGFLOW_LOG(line.ToUTF8().data());
        SIGFLOW_LOG("\n");
    });

    // 6. 运行仿真（走 SimJob：VCD 产物登记 + manifest + 报告）
    auto* menuBar = static_cast<MainMenuBar*>(GetMenuBar());
    menuBar->SetSimulationBusy(true);
    ShowBusyIndicator(wxT("正在运行仿真..."));

    const wxString vcdPath = JoinPath(JoinPath(JoinPath(JoinPath(JoinPath(projectPath, ".sigflow"), "sim"), topModule), "waveform"), "wave.vcd");
    if (!m_composer) {
        HideBusyIndicator(wxT("仿真失败"));
        menuBar->SetSimulationBusy(false);
        wxMessageBox(wxT("Core JobService 不可用"), wxT("仿真错误"), wxOK | wxICON_ERROR, this);
        return;
    }
    {
        EnsureGuiSimProviders();
        const eda::Json params{{"top_module", sigflow::platform::Utf8String(topModule)},
                               {"output_vcd", sigflow::platform::Utf8String(vcdPath)}};
        std::string submitError;
        const std::string jobId = m_composer->SubmitJob(
            "sim.gui.run", sigflow::platform::Utf8String(projectPath), params,
            false, submitError);
        if (jobId.empty()) {
            HideBusyIndicator(wxT("仿真失败"));
            menuBar->SetSimulationBusy(false);
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), wxT("仿真错误"),
                         wxOK | wxICON_ERROR, this);
            return;
        }
        m_activeCoreSimJobId = jobId;
        const wxString jobsRoot = wxString::FromUTF8(m_composer->JobServiceRoot().c_str());
        TrackCoreJob(jobId, [this, projectPath, vcdPath, jobsRoot]
                            (const eda::JobRecord& record, const eda::JobReport& report) {
            if (m_activeCoreSimJobId == record.id) m_activeCoreSimJobId.clear();
            if (m_currentProjectPath != projectPath) return;
            const bool success = record.state == eda::JobState::Succeeded;
            auto* bar = static_cast<MainMenuBar*>(GetMenuBar());
            if (bar) bar->SetSimulationBusy(false);
            HideBusyIndicator(success ? wxT("就绪") : wxT("仿真失败"));
            if (success) {
                const wxString reportPath = JoinPath(JoinPath(JoinPath(
                    jobsRoot, "sim.gui.run"), wxString::FromUTF8(record.id.c_str())),
                    "reports/job-report.json");
                wxString message = wxT("仿真完成!\n波形文件: ") + vcdPath;
                message += wxT("\nJob 报告: ") + reportPath;
                if (m_wavePanel && !m_wavePanel->OpenTrace(
                        std::string(vcdPath.ToUTF8().data()))) {
                    message += wxT("\n波形面板加载失败，请检查 VCD 文件。");
                }
                wxMessageBox(message, wxT("仿真完成"), wxOK | wxICON_INFORMATION, this);
            } else {
                wxMessageBox(wxT("仿真失败!\n") +
                    wxString::FromUTF8(report.diagnostics.dump().c_str()),
                    wxT("仿真错误"), wxOK | wxICON_ERROR, this);
            }
        });
    }
}

void MainFrame::DoSimCancel()
{
    if (!m_activeCoreSimJobId.empty() && m_composer) {
        m_composer->JobService().cancel(m_activeCoreSimJobId,
                                        "User cancelled GUI simulation.");
        if (m_terminalCtrl)
            m_terminalCtrl->AppendProcessOutput("[sim] cancellation requested.\n");
        SetStatusText(wxT("仿真取消请求已发送"));
        return;
    }
    if (!m_simEngine || !m_simEngine->HasActiveJob()) {
        SetStatusText(wxT("没有正在运行的仿真作业"));
        return;
    }
    m_simEngine->CancelCompile();
    if (m_terminalCtrl) {
        m_terminalCtrl->AppendProcessOutput("[sim] cancellation requested.\n");
    }
    SetStatusText(wxT("仿真取消请求已发送"));
}

void MainFrame::DoSimClean()
{
    if (!m_simEngine) {
        wxMessageBox(wxT("没有仿真缓存需要清理"), wxT("清理缓存"), wxOK | wxICON_INFORMATION);
        return;
    }

    wxString topModule = wxGetTextFromUser(
        wxT("请输入要清理的顶层模块名称 (留空清理所有):"),
        wxT("清理仿真缓存"),
        wxT(""),
        this
    );

    if (topModule.IsEmpty()) {
        // 询问是否清理所有
        int result = wxMessageBox(
            wxT("确定要清理所有仿真缓存吗?"),
            wxT("确认清理"),
            wxYES_NO | wxICON_QUESTION
        );
        if (result != wxYES) {
            return;
        }
    }

    if (m_simEngine->CleanCache(topModule)) {
        wxMessageBox(wxT("缓存清理完成"), wxT("清理完成"), wxOK | wxICON_INFORMATION);
    } else {
        wxMessageBox(wxT("缓存清理失败"), wxT("错误"), wxOK | wxICON_ERROR);
    }
}

wxString MainFrame::GetTopModuleName()
{
    // 1. 先检查项目是否打开
    if (m_currentProjectPath.IsEmpty()) return wxEmptyString;

    // 2. 复用你已有的 LoadProjectConfig 函数读配置
    wxString topModule;
    std::vector<wxString> dummyFiles;
    if (LoadProjectConfig(m_currentProjectPath, topModule, dummyFiles)) {
        return topModule;
    }

    // 3. 配置读不到就弹窗让用户输入
    wxTextEntryDialog dlg(this,
        wxT("未找到顶层模块配置，请手动输入:"),
        wxT("顶层模块名称"),
        wxFileName(m_currentProjectPath).GetFullName()); // 默认值=项目名

    
    if (dlg.ShowModal() == wxID_OK) {
        return dlg.GetValue(); // 返回 wxString
    }
    else {
        return wxString(wxEmptyString); // 显式转为 wxString
    }
}
