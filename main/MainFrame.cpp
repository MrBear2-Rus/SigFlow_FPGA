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

namespace sigflow_mainframe_detail {

std::string MakeEphemeralGatewayToken() {
    // 令牌只保留在本进程内，未来 sidecar 通过受限启动通道接收；绝不写入工程、URL 或日志。
    static constexpr char kHex[] = "0123456789abcdef";
    std::random_device random;
    std::string token;
    token.reserve(64);
    for (int i = 0; i < 64; ++i) token.push_back(kHex[random() & 0x0f]);
    return token;
}
std::string ClampUtf8ForAgent(const std::string& value, std::size_t maxBytes,
                              bool& truncated) {
    // 单一口径：裁剪逻辑归 AgentSelectionContext（同一条 64 KiB / UTF-8 边界规则），
    // 这里只保留本地别名，避免宿主和选择证据层各写一份边界处理。
    return agent::gui::selection::ClampUtf8(value, maxBytes, truncated);
}


wxString NormalizeProjectDirectoryPath(const wxString& value)
{
    if (value.IsEmpty()) return value;
    wxFileName path(value);
    if (path.GetFullName().Lower() == wxT("sigflow.project")) return path.GetPath();
    return value;
}

bool IsValidVerilogIdentifier(const wxString& value)
{
    if (value.IsEmpty()) {
        return false;
    }

    const wxChar first = value[0];
    if (!(wxIsalpha(first) || first == '_')) {
        return false;
    }

    for (const wxChar character : value) {
        if (!(wxIsalnum(character) || character == '_' || character == '$')) {
            return false;
        }
    }
    return true;
}

bool EnsureDirectory(const wxString& path)
{
    return wxDirExists(path) || wxFileName::Mkdir(path, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
}

bool WriteUtf8File(const wxString& path, const wxString& content)
{
    wxFile file(path, wxFile::write);
    if (!file.IsOpened()) {
        return false;
    }

    const wxScopedCharBuffer utf8 = content.ToUTF8();
    const char* data = utf8.data();
    const size_t length = data ? std::strlen(data) : 0;
    const bool written = file.Write(data, length) == static_cast<wxFileOffset>(length);
    file.Close();
    return written;
}

class FpgaToolProcess final : public wxProcess {
public:
    using CompletionCallback = std::function<void(int exitCode, const wxString& fullOutput)>;

    FpgaToolProcess(TerminalCtrl* terminal, const wxString& toolName,
                    std::function<void(int)> onTerminate = nullptr,
                    CompletionCallback onComplete = nullptr)
        : m_terminal(terminal), m_toolName(toolName),
          m_onTerminate(std::move(onTerminate)),
          m_onComplete(std::move(onComplete))
    {
        Redirect();
        m_outputTimer.SetOwner(this);
        Bind(wxEVT_TIMER, &FpgaToolProcess::OnOutputTimer, this);
    }

    void StartOutputPump()
    {
        m_outputTimer.Start(75);
    }

    void OnTerminate(int pid, int status) override
    {
        m_outputTimer.Stop();
        DrainOutput(true);
        if (TerminalCtrl* terminal = m_terminal.get()) {
            const wxString result = status == 0
                ? "[" + m_toolName + "] completed successfully (PID " +
                      wxString::Format("%d", pid) + ")."
                : "[" + m_toolName + "] failed with exit code " +
                      wxString::Format("%d", status) + " (PID " +
                      wxString::Format("%d", pid) + ").";
            terminal->FinishProcessOutput(result);
        }
        if (m_onTerminate) {
            m_onTerminate(status);
        }
        // Fire log-analysis callback so callers can parse the output
        if (m_onComplete) {
            m_onComplete(status, m_outputBuffer);
        }
        delete this;
    }

private:
    void OnOutputTimer(wxTimerEvent&)
    {
        DrainOutput();
    }

    void DrainOutput(bool drainAll = false)
    {
        DrainStream(GetInputStream(), false, drainAll);
        DrainStream(GetErrorStream(), true, drainAll);
    }

    void DrainStream(wxInputStream* stream, bool isErrorStream, bool drainAll)
    {
        constexpr size_t kMaxChunksPerTimerEvent = 64;
        char buffer[4096];
        size_t chunksRead = 0;
        while (m_terminal && stream &&
               (isErrorStream ? IsErrorAvailable() : IsInputAvailable()) &&
               (drainAll || chunksRead < kMaxChunksPerTimerEvent)) {
            stream->Read(buffer, sizeof(buffer));
            const size_t bytesRead = stream->LastRead();
            if (bytesRead == 0) {
                break;
            }
            m_terminal->AppendProcessOutput(wxString::FromUTF8(buffer, bytesRead));
            m_outputBuffer += wxString::FromUTF8(buffer, bytesRead);
            ++chunksRead;
        }
    }

    wxWeakRef<TerminalCtrl> m_terminal;
    wxString m_toolName;
    std::function<void(int)> m_onTerminate;
    wxString m_outputBuffer;            // 累积全部输出供回调解析
    CompletionCallback m_onComplete;
    wxTimer m_outputTimer;
};

bool LoadFpgaProjectOptions(const wxString& projectPath, FpgaProjectOptions& options,
                            wxString& errorMessage)
{
    const wxString configPath =JoinPath(NormalizeProjectDirectoryPath(projectPath), "sigflow.project");
    wxFile file(configPath, wxFile::read);
    if (!file.IsOpened()) {
        errorMessage = "Unable to open sigflow.project.";
        return false;
    }

    wxString jsonContent;
    file.ReadAll(&jsonContent);
    file.Close();

    const wxScopedCharBuffer utf8 = jsonContent.ToUTF8();
    Json::Value root;
    Json::CharReaderBuilder builder;
    std::string errors;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    const char* data = utf8.data();
    if (!data || !reader->parse(data, data + std::strlen(data), &root, &errors)) {
        errorMessage = "Unable to parse sigflow.project: " + wxString::FromUTF8(errors);
        return false;
    }

    const Json::Value& fpga = root["fpga"];
    if (!fpga.isObject()) {
        return true;
    }

    if (fpga["target_profile"].isString()) {
        options.targetProfileId = wxString::FromUTF8(fpga["target_profile"].asString());
    }
    if (fpga["yosys_path"].isString()) {
        options.yosysPath = wxString::FromUTF8(fpga["yosys_path"].asString());
    }
    if (fpga["yosys_strategy"].isString()) {
        options.yosysStrategy = wxString::FromUTF8(fpga["yosys_strategy"].asString());
    }
    const auto readYosysLimit = [&fpga, &errorMessage](const char* name, size_t multiplier,
                                                        size_t maximum, size_t& destination) {
        const Json::Value& value = fpga[name];
        if (value.isNull()) {
            return true;
        }
        if (!value.isUInt64() || value.asUInt64() > maximum / multiplier) {
            errorMessage = "fpga." + wxString::FromUTF8(name) +
                           " must be a non-negative integer in range.";
            return false;
        }
        destination = static_cast<size_t>(value.asUInt64()) * multiplier;
        return true;
    };
    size_t yosysTimeLimit = 0;
    if (!readYosysLimit("yosys_time_limit_sec", 1, static_cast<size_t>((std::numeric_limits<int>::max)()),
                        yosysTimeLimit) ||
        !readYosysLimit("yosys_memory_limit_mib", 1024U * 1024U,
                        (std::numeric_limits<size_t>::max)(), options.yosysMemoryLimitBytes) ||
        !readYosysLimit("yosys_log_limit_kib", 1024U,
                        (std::numeric_limits<size_t>::max)(), options.yosysLogLimitBytes)) {
        return false;
    }
    options.yosysTimeLimitSec = static_cast<int>(yosysTimeLimit);
    if (fpga["nextpnr_path"].isString()) {
        options.nextpnrPath = wxString::FromUTF8(fpga["nextpnr_path"].asString());
    }
    if (fpga["nextpnr_args"].isArray()) {
        for (const Json::Value& argument : fpga["nextpnr_args"]) {
            if (argument.isString()) {
                options.nextpnrArgs.push_back(wxString::FromUTF8(argument.asString()));
            }
        }
    }
    if (fpga["gowin_pack_path"].isString()) {
        options.gowinPackPath = wxString::FromUTF8(fpga["gowin_pack_path"].asString());
    }
    if (fpga["gowin_pack_args"].isArray()) {
        for (const Json::Value& argument : fpga["gowin_pack_args"]) {
            if (argument.isString()) {
                options.gowinPackArgs.push_back(wxString::FromUTF8(argument.asString()));
            }
        }
    }
    if (fpga["openfpgaloader_path"].isString()) {
        options.openFpgaLoaderPath =
            wxString::FromUTF8(fpga["openfpgaloader_path"].asString());
    }
    if (fpga["openfpgaloader_args"].isArray()) {
        for (const Json::Value& argument : fpga["openfpgaloader_args"]) {
            if (argument.isString()) {
                options.openFpgaLoaderArgs.push_back(wxString::FromUTF8(argument.asString()));
            }
        }
    }
    return true;
}

wxString FindFpgaTool(const wxString& configuredPath, const wxString& environmentVariable,
                      const wxString& executableName)
{
    // P0-6：工具发现链三合一（配置 → 随包 runtime → 环境变量 → PATH）统一由 eda::DefaultToolchain 实现。
    eda::ToolQuery query;
    query.name = sigflow::platform::Utf8String(executableName);
    if (!configuredPath.IsEmpty()) {
        query.configuredPath = sigflow::platform::Utf8String(configuredPath);
    }
    if (!environmentVariable.IsEmpty()) {
        query.environmentVariables.push_back(sigflow::platform::Utf8String(environmentVariable));
    }
    query.searchPath = true;

    const wxString runtimeRoot = sigflow::platform::FpgaToolRuntimeRoot();
    if (!runtimeRoot.IsEmpty()) {
        query.bundledRoots.push_back(sigflow::platform::Utf8Path(runtimeRoot));
        query.bundledSubdirectories = {
            std::filesystem::path("yosys") / "bin",
            std::filesystem::path("nextpnr") / "bin",
            std::filesystem::path("apicula") / "Scripts",
            std::filesystem::path("apicula") / "bin",
            std::filesystem::path("openfpgaloader") / "bin",
        };
    }

    eda::DefaultToolchain toolchain;
    const eda::ToolResolution resolution = toolchain.Resolve(query);
    if (resolution.found) {
        return wxString::FromUTF8(sigflow::platform::PathToUtf8(resolution.path).c_str());
    }
    // 保持原有契约：找不到返回空串（调用方检查 IsEmpty）。
    return wxString();
}

wxString FindGowinShell()
{
    const wxString configured = wxGetenv(wxT("SIGFLOW_GOWIN_SH"));
    if (!configured.IsEmpty() && wxFileExists(configured)) return configured;
    const std::vector<wxString> homes = {
        wxGetenv(wxT("SIGFLOW_GOWIN")),
        wxGetenv(wxT("GOWIN_HOME")),
        wxT("D:/Program Files/Gowin/Gowin_V1.9.11.03_Education_x64")
    };
    for (const wxString& home : homes) {
        if (home.IsEmpty()) continue;
        const wxString candidate = JoinPath(JoinPath(home, "IDE"), "bin/gw_sh.exe");
        if (wxFileExists(candidate)) return candidate;
    }
    return wxString();
}

wxString FindTraceBridgeDebugRtl(const wxString& projectPath)
{
    const wxString executableDirectory =
        wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath();
    const std::vector<wxString> startDirectories = {
        projectPath, wxGetCwd(), executableDirectory
    };
    for (const wxString& startDirectory : startDirectories) {
        if (startDirectory.IsEmpty()) continue;
        // 旧实现在 RemoveLastDir() **之后**才判断"路径是否没变"，但断言恰恰就发生在
        // 那一次 RemoveLastDir() 里（空目录列表 → RemoveAt(SIZE_MAX)）；
        // 判断必须在调用之前，所以改用 WalkUpDirectories。
        const wxString debugRtl = sigflow::platform::WalkUpDirectories(
            startDirectory, 10, [](const wxString& directory) -> wxString {
                const wxString candidate = JoinPath(JoinPath(directory, "rtl"), "debug");
                const bool common = wxDirExists(candidate) &&
                    wxFileExists(JoinPath(candidate, "sf_micro_ila.sv"));
                const bool uart = common &&
                    wxFileExists(JoinPath(candidate, "sf_uart_link.sv")) &&
                    wxFileExists(JoinPath(candidate, "sf_debug_link.sv"));
                const bool jtag = common &&
                    wxFileExists(JoinPath(candidate, "sf_gowin_jtag_register.sv")) &&
                    wxFileExists(JoinPath(candidate, "sf_jtag_debug_link.sv"));
                if (uart || jtag) {
                    return candidate;
                }
                return wxString();
            });
        if (!debugRtl.IsEmpty()) {
            return debugRtl;
        }
    }
    return wxString();
}

long LaunchFpgaTool(const wxString& executable, const std::vector<wxString>& arguments,
                    const wxString& workingDirectory, TerminalCtrl* terminal,
                    const wxString& toolName,
                    std::function<void(int)> onTerminate,
                    FpgaToolProcess::CompletionCallback onComplete)
{
    std::vector<wxString> commandLine;
    commandLine.reserve(arguments.size() + 1);
    commandLine.push_back(executable);
    commandLine.insert(commandLine.end(), arguments.begin(), arguments.end());

    std::vector<const wchar_t*> argv;
    argv.reserve(commandLine.size() + 1);
    for (const wxString& argument : commandLine) {
        argv.push_back(argument.wc_str());
    }
    argv.push_back(nullptr);

    wxExecuteEnv environment;
    environment.cwd = workingDirectory;
    FpgaToolProcess* process = new FpgaToolProcess(terminal, toolName,
        std::move(onTerminate), std::move(onComplete));
    const long processId = wxExecute(argv.data(), wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE, process, &environment);
    if (processId == 0) {
        delete process;
        return 0;
    }

    if (terminal) {
        wxString command = "[" + toolName + "] started (PID " +
            wxString::Format("%ld", processId) + ")\nCommand: " + executable;
        for (const wxString& argument : arguments) {
            command += " \"" + argument + "\"";
        }
        terminal->BeginProcessOutput(command + "\nWorking directory: " + workingDirectory + "\n");
    }
    process->StartOutputPump();
    return processId;
}

wxString BuildNextpnrReadme()
{
#if defined(_WIN32)
    const wxString yosysPath = "C:/tools/yosys/yosys.exe";
    const wxString nextpnrPath = "C:/tools/nextpnr/nextpnr-himbaechel.exe";
    const wxString gowinPackPath = "C:/tools/apicula/Scripts/gowin_pack.exe";
    const wxString openFpgaLoaderPath = "C:/tools/openfpgaloader/openFPGALoader.exe";
#else
    const wxString yosysPath = "/usr/local/bin/yosys";
    const wxString nextpnrPath = "/usr/local/bin/nextpnr-himbaechel";
    const wxString gowinPackPath = "/usr/local/bin/gowin_pack";
    const wxString openFpgaLoaderPath = "/usr/local/bin/openFPGALoader";
#endif
    return
        "# nextpnr work directory\n\n"
        "The default target is the Sipeed Tang Nano 9K: GW1NR-LV9QN88PC6/I5 (GW1N-9C).\n\n"
        "```json\n"
        "{\n"
        "  \"fpga\": {\n"
        "    \"yosys_path\": \"" + yosysPath + "\",\n"
        "    \"yosys_strategy\": \"baseline\",\n"
        "    \"nextpnr_path\": \"" + nextpnrPath + "\",\n"
        "    \"nextpnr_args\": [\n"
        "      \"--device\", \"GW1NR-LV9QN88PC6/I5\",\n"
        "      \"--vopt\", \"family=GW1N-9C\",\n"
        "      \"--json\", \"${yosys_json}\",\n"
        "      \"--write\", \"${nextpnr_dir}/top.pnr.json\"\n"
        "    ],\n"
        "    \"gowin_pack_path\": \"" + gowinPackPath + "\",\n"
        "    \"gowin_pack_args\": [\"-d\", \"${device}\", \"-o\", \"${fs_output}\", \"${pnr_json}\"],\n"
        "    \"openfpgaloader_path\": \"" + openFpgaLoaderPath + "\",\n"
        "    \"openfpgaloader_args\": [\"-b\", \"tangnano9k\", \"${bitstream}\"]\n"
        "  }\n"
        "}\n"
        "```\n\n"
        "`${yosys_json}`, `${nextpnr_dir}`, `${pnr_json}`, `${fs_output}` and `${device}` are "
        "replaced by SigFlow at launch. Add a `--vopt` "
        "`cst=<constraints.cst>` argument when a board constraint file is available. Run Apicula "
        "`gowin_pack -d GW1N-9C` on the PnR JSON to create a downloadable `.fs` bitstream.\n";
}

} // namespace sigflow_mainframe_detail
using namespace sigflow_mainframe_detail;

void SaveYosysDiagnosticReport(const SynthesisJobPaths& paths, const wxString& jobId,
                               const wxString& status, const wxString& strategy,
                               const wxString& combinedLog, const wxString& artifactPath,
                               int durationMs, const wxString& fallbackMessage);

wxDEFINE_EVENT(EVT_SFTREE_NODE_ACTIVATED, wxCommandEvent);
wxDEFINE_EVENT(EVT_SIGFLOWNODE_ADD, wxCommandEvent);
wxDEFINE_EVENT(EVT_SIGFLOWNODE_DEL, wxCommandEvent);
wxDEFINE_EVENT(EVT_SIGFLOWNODE_CHANGED, wxCommandEvent);

wxBEGIN_EVENT_TABLE(MainFrame, wxFrame)
EVT_MENU(wxID_ABOUT, MainFrame::OnAbout)
EVT_MENU(wxID_EXIT, MainFrame::OnQuit)
EVT_MENU(wxID_HIGHEST + 900, MainFrame::OnToolboxElement)
EVT_MENU(wxID_HIGHEST + 901, MainFrame::OnToolSelected)
wxEND_EVENT_TABLE()


MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, "SigFlow"),
    snap_version(0),               // 初始化
    m_isModified(false),
    m_verilogEditor(nullptr),       // 先置空
    m_projectTreePanel(nullptr),
    sigTree(nullptr),
    m_toolbox(nullptr),
    m_sigFlowTreePanel(nullptr),
    m_sfnPropertyPanel(nullptr),
    m_fpgaPinBindingPanel(nullptr),
    m_fpgaToolWindow(nullptr),
    m_traceBridgeWindow(nullptr),
    m_debugContractConfigWindow(nullptr),
    m_terminalCtrl(nullptr),
    m_composer(nullptr)
{
    // SVG 图标由 wxBitmapBundle 解析，PNG 解码器由应用入口注册。
    wxBitmapBundle svgIcon = wxBitmapBundle::FromSVGFile(sigflow::platform::ResourcePath("res/svg_icons/icon.svg"), wxSize(24, 24));
    wxIcon icon = svgIcon.IsOk() ? svgIcon.GetIconFor(this) : wxNullIcon;
    if (icon.IsOk()) SetIcon(icon);

    // DES-014：工具栏图标基准 14 DIP（原 12 DIP 在高 DPI 下过小 —— 2026-10-10 用户实测反馈）
    wxSize tbIconSize = FromDIP(wxSize(UiTheme::Skeleton::ToolIconSize,
                                       UiTheme::Skeleton::ToolIconSize));
    // 标题
    SetTitle("SigFlow [no project]");

    // 元件模型库（随 exe 分发，构建时拷到 exe 旁；用 exe 目录定位，避免依赖 CWD）
    wxString jsonPath = wxFileName(sigflow::platform::ExecutableDir(), "canvas_elements.json").GetFullPath();
    MyLog("MainFrame: JSON full path = [%s]\n", jsonPath.ToUTF8().data());
    g_elements = LoadSecondElements(jsonPath);


    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::OnClose, this);
    m_coreJobTimer.SetOwner(this);
    Bind(wxEVT_TIMER, &MainFrame::OnCoreJobTimer, this, m_coreJobTimer.GetId());

    // 构造SigTree
    sigTree = new SigFlowTree(this);
    this->Bind(EVT_SIGFLOWNODE_ADD, &MainFrame::OnSFNodeAdded, this);
    this->Bind(EVT_SIGFLOWNODE_DEL, &MainFrame::OnSFNodeDeleted, this);
    this->Bind(EVT_SIGFLOWNODE_CHANGED, &MainFrame::OnSFNodeChanged, this);

    /* 面板加载 */
    m_auiMgr.SetManagedWindow(this);

    // 页面底：整窗先铺一层 160° 冷灰渐变。AUI 只画它自己的 dock 区域，窗口上未被覆盖的
    // 部分（例如窗口底缘、重排间隙）会露出未绘制的黑/白色块 —— 由这一层兜底填满。
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_ERASE_BACKGROUND, [this](wxEraseEvent& event) {
        wxDC* dc = event.GetDC();
        if (dc == nullptr) { event.Skip(); return; }
        dc->SetBackground(wxBrush(UiTheme::Palette().bgWindow));
        dc->Clear();
        UiTheme::PaintPageGradient(*dc, GetClientSize(), wxPoint(0, 0), GetClientRect());
    });
    // 兜底补全：wxBG_STYLE_PAINT 下，未被任何 pane 覆盖的窗口区域（例如左下角
    // 侧栏底缘、重排间隙）有时走 WM_PAINT 而非 WM_ERASEBKGND。只绑 ERASE 的话
    // 这里就没有任何绘制 → 直接露出未初始化的纯黑块（用户实测：左下角黑框）。
    // 同时处理 PAINT，并用基色整块铺底，保证任何裸露区域都不会是黑的。
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(UiTheme::Palette().bgWindow));
        dc.Clear();
        UiTheme::PaintPageGradient(dc, GetClientSize(), wxPoint(0, 0), GetClientRect());
    });

    /* 菜单栏*/
    m_mainMenuBar = new MainMenuBar(this);
    SetMenuBar(m_mainMenuBar);
#ifdef __WXMSW__
    // 方案 B：原生菜单条在 MSW 上没有窗口句柄、属系统非客户区，wx 无法改高度/内边距/颜色。
    // 这里保留 wxMenuBar 对象（GetMenuBar()、菜单事件/勾选/动态重建全部不变），只把它从
    // 非客户区摘掉；「File Edit …」这一行改由自绘 UiMenuBar 呈现（见下方 menuBar pane），
    // 被摘掉的 30 条 \tCtrl+… 加速键由 InstallMenuAccelerators() 用 wxAcceleratorTable 补齐。
    DetachNativeMenuBar();
#endif
    // T-340：状态栏改为 5 字段（SPEC CMP-070）
    //   0 = 左：状态灯 + 当前操作（既有业务文本继续写字段 0，SAFE-005 不动）
    //   1 = 坐标   2 = Grid   3 = Zoom   4 = 工具链版本（CMP-072 / CMP-073）
    //   旧实现声明 4 字段但只写字段 0，右侧 1–3 永远是空白（GAP-B9）
    CreateStatusBar(1);
    int widths[] = { -6, FromDIP(120), FromDIP(80), FromDIP(90), FromDIP(170) };
    int style[] = { wxSB_NORMAL, wxSB_NORMAL, wxSB_NORMAL, wxSB_NORMAL, wxSB_NORMAL };
    GetStatusBar()->SetFieldsCount(5, widths);
    GetStatusBar()->SetStatusStyles(5, style);
    // CMP-072: 12 DIP status text (app.html spec: 12px / tabular-nums).
    GetStatusBar()->SetFont(UiTheme::UiFont(GetStatusBar(), UiTheme::TextSize::P12, UiTheme::Weight::Normal));

    m_busyIndicator = new wxActivityIndicator(GetStatusBar(), wxID_ANY);
    m_busyIndicator->Hide();
    GetStatusBar()->Bind(wxEVT_SIZE, [this](wxSizeEvent& evt) {
        evt.Skip();
        LayoutBusyIndicator();
    });


    // 画布
    m_canvas = new CanvasNoteBook(this, sigTree, wxID_ANY, FromDIP(1123), FromDIP(794));

#if defined(SIGFLOW_BUILD_EDU_AGENT)
    // 画布只把不可变选择/修改事实交给 Agent Gateway；Gateway 自己负责裁剪、去重和
    // revision 绑定，UI 线程不直接拼 HTTP 或证据 JSON。
    m_canvas->Bind(wxEVT_CANVAS_MODIFIED, [this](wxCommandEvent& evt) {
        MarkAgentContextDirty();
        evt.Skip();
    });
#endif

    // T-340：状态栏右区随"当前画布页"联动（坐标 / Grid / Zoom；CMP-072）
    m_canvas->Bind(wxEVT_AUINOTEBOOK_PAGE_CHANGED, [this](wxAuiNotebookEvent& evt) {
        evt.Skip();
        SyncActiveCanvas();
    });
    m_canvas->Bind(wxEVT_AUINOTEBOOK_PAGE_CLOSED, [this](wxAuiNotebookEvent& evt) {
        evt.Skip();
        SyncActiveCanvas();
    });


    // 元件库
    m_toolbox = new ToolboxPanel(this);
    // 构造树面板
    m_sigFlowTreePanel = new SigFlowTreePanel(this, sigTree);

    // SigTreeNode属性栏
    m_sfnPropertyPanel = new SFNPropertyPanel(this, sigTree);

    // FPGA引脚绑定面板
    m_fpgaPinBindingPanel = new FpgaPinBindingPanel(this, this);
    this->Bind(EVT_SFTREE_NODE_ACTIVATED, &MainFrame::OnSFNodeActivated, this);

    // 文本编辑面板
    m_parser = ts_parser_new();
    ts_parser_set_language(m_parser, tree_sitter_verilog());
    m_editorChrome = new EditorChrome(this);
    m_verilogEditor = new SigTextEditor(m_editorChrome);
    m_editorChrome->SetEditor(m_verilogEditor);
    m_verilogEditor->SetHeaderStateCallback([this](const wxString& path, const wxString& language, bool validated) {
        if (m_editorChrome) m_editorChrome->SetDocument(path, language, validated);
    });
    m_verilogMgr = new VerilogManager(m_verilogEditor, sigTree, m_parser);
    m_fpgaToolWindow = new FpgaToolWindow(this);
    m_virtualController = std::make_shared<sigflow::virtual_lab::VirtualSessionController>();
    m_fpgaToolWindow->SetOpenVirtualBoardHandler([this]{OpenVirtualBoard();});
    m_fpgaToolWindow->SetOpenFileHandler([this](const wxString& path, long line) {
        wxFileName fn(path);
        wxString ext = fn.GetExt().Lower();
        if (ext == "log" || ext == "json" || ext == "analysis" || ext == "rpt" || ext == "txt") {
            wxLaunchDefaultApplication(path);
        } else {
            DoFileOpen(path);
            if (line > 0 && m_verilogEditor) {
                m_verilogEditor->GotoLine(line - 1);
                m_verilogEditor->SetFocus();
            }
        }
    });
    m_fpgaToolWindow->SetSynthesisStartHandler([this]() { RunFpgaSynthesis(); });
    m_fpgaToolWindow->SetSynthesisCancelHandler([this]() { DoFpgaCancelSynthesis(); });
    m_fpgaToolWindow->SetSynthesisRetryHandler([this](const wxString& jobId) {
        m_pendingYosysRetryOf = jobId;
        RunFpgaSynthesis();
    });
    m_fpgaToolWindow->SetRouteStartHandler([this]() { RunFpgaRoute(); });
    m_fpgaToolWindow->SetRouteCancelHandler([this]() { DoFpgaCancelRoute(); });
    m_fpgaToolWindow->SetRouteRetryHandler([this](const wxString& jobId) {
        m_pendingNextpnrRetryOf = jobId;
        RunFpgaRoute();
    });
    m_fpgaToolWindow->SetPackStartHandler([this]() { RunFpgaPack(); });
    m_fpgaToolWindow->SetProgramStartHandler([this](const wxString& bitstreamPath) {
        RunFpgaProgram(bitstreamPath);
    });
    m_traceBridgeWindow = new TraceBridgeWindow(this);
    m_traceBridgeWindow->SetCaptureStartHandler(
        [this](const TraceBridgeCaptureRequest& request) { RunTraceBridgeCapture(request); });
    m_traceBridgeWindow->SetDebugBuildStartHandler(
        [this](const TraceBridgeDebugBuildRequest& request) { RunTraceBridgeDebugBuild(request); });
    m_traceBridgeWindow->SetOpenVcdHandler([this](const wxString& path) {
        if (!m_wavePanel) return;
        m_wavePanel->OpenTrace(std::string(path.ToUTF8().data()));
        if (auto* notebook = dynamic_cast<wxAuiNotebook*>(m_wavePanel->GetParent())) {
            const size_t page = notebook->GetPageIndex(m_wavePanel);
            if (page != wxNOT_FOUND) notebook->SetSelection(page);
        }
    });
    m_debugContractConfigWindow = new DebugContractConfigWindow(this);
    m_debugContractConfigWindow->SetSavedHandler([this](const wxString&) {
        if (m_traceBridgeWindow) m_traceBridgeWindow->ReloadContract();
    });

    // 项目树面板
    m_projectTreePanel = new ProjectTreePanel(this);
    // 监听项目加载事件，及时把路径传给插件
    this->Bind(EVT_PROJECT_LOADED, [this](wxCommandEvent& evt) {
        wxString projectPath = evt.GetString();

        // 传给 WavePanel 与 DebugContractConfigWindow
        if (m_wavePanel) {
            m_wavePanel->SetProjectPath(std::string(projectPath.ToUTF8().data()));
            m_wavePanel->SetSessionDir(JoinPath(JoinPath(std::string(projectPath.ToUTF8().data()), ".sigflow"), "wave"));
        }
        if (m_debugContractConfigWindow) {
            m_debugContractConfigWindow->SetProjectContext(projectPath);
        }
        });
    this->Bind(wxEVT_MENU, &MainFrame::OnOpenFileFromTree, this, ID_OPEN_FILE_FROM_TREE);

    // 侧边工具栏（LAY-004：必须允许 tooltip —— 原实现带 wxAUI_TB_NO_TOOLTIPS 导致三键提示永不显示）
    auto* sideNavHost = new UiRegionHost(this);
    sideNavHost->SetRadius(UiTheme::Radius::MD);
    sideNavHost->SetContentInset(UiTheme::Spacing::S1);
    wxAuiToolBar* sideBar = new wxAuiToolBar(sideNavHost, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxAUI_TB_VERTICAL);
    sideBar->SetBackgroundColour(UiTheme::Palette().surfaceOnWindow);
 
    // 终端
    m_terminalCtrl = new TerminalCtrl(this);
    m_wavePanel = new sigflow::wave::TraceViewPanel(this);
    auto navigateTrace = [this](const std::string& signalName,
                                               const std::string& sourcePath,
                                               int sourceLine,
                                               sigflow::trace::TimeValue) {
        bool treeFound = false;
        if (m_sigFlowTreePanel && m_sigFlowTreePanel->tree) {
            std::function<void(const wxTreeItemId&)> visit =
                [&](const wxTreeItemId& item) {
                    if (!item.IsOk() || treeFound) return;
                    auto* data = dynamic_cast<SigTreeItemData*>(
                        m_sigFlowTreePanel->tree->GetItemData(item));
                    if (data && data->node) {
                        const std::string name = data->node->GetName();
                        const std::size_t dot = signalName.find_last_of("./");
                        const std::string leaf = dot == std::string::npos
                            ? signalName : signalName.substr(dot + 1);
                        if (name == signalName || name == leaf) {
                            m_sigFlowTreePanel->tree->SelectItem(item);
                            m_sigFlowTreePanel->tree->EnsureVisible(item);
                            if (m_sfnPropertyPanel) m_sfnPropertyPanel->LoadNode(data->node);
                            treeFound = true;
                            return;
                        }
                    }
                    wxTreeItemIdValue cookie;
                    wxTreeItemId child = m_sigFlowTreePanel->tree->GetFirstChild(item, cookie);
                    while (child.IsOk() && !treeFound) {
                        visit(child);
                        child = m_sigFlowTreePanel->tree->GetNextChild(item, cookie);
                    }
                };
            visit(m_sigFlowTreePanel->tree->GetRootItem());
        }

        bool canvasFound = false;
        if (m_canvas) {
            const std::size_t pageCount = m_canvas->cvses.size();
            for (std::size_t page = 0; page < pageCount && !canvasFound; ++page) {
                CanvasPanel* panel = m_canvas->cvses[page];
                if (!panel) continue;
                const auto& elements = panel->GetSecond();
                for (std::size_t element = 0; element < elements.size(); ++element) {
                    const std::string name = sigflow::platform::Utf8String(elements[element].GetIdentifier());
                    if (name == signalName || name == signalName.substr(signalName.find_last_of("./") + 1)) {
                        m_canvas->SetSelection(static_cast<int>(page));
                        panel->UpdateSelection({}, {static_cast<int>(element)}, {});
                        panel->Refresh();
                        canvasFound = true;
                        break;
                    }
                }
            }
        }

        if (!sourcePath.empty() && sourceLine > 0) {
            DoFileOpen(wxString::FromUTF8(sourcePath.c_str()));
            if (m_verilogEditor) {
                m_verilogEditor->GotoLine(sourceLine - 1);
                m_verilogEditor->SetFocus();
            }
        }
        wxString status = wxString::Format("Trace navigation: %s", signalName);
        if (!treeFound) status += " (SFTree not found)";
        if (!canvasFound) status += " (canvas element not found)";
        if (sourceLine <= 0) status += " (RTL source line unavailable)";
        SetStatusText(status, 0);
    };
    m_wavePanel->SetNavigationCallback(navigateTrace);
    m_traceBridgeWindow->SetNavigationCallback(navigateTrace);
    if (!m_currentProjectPath.IsEmpty()) {
        m_wavePanel->SetProjectPath(std::string(m_currentProjectPath.ToUTF8().data()));
        m_wavePanel->SetSessionDir(JoinPath(JoinPath(std::string(m_currentProjectPath.ToUTF8().data()), ".sigflow"), "wave"));
    }

    auto GetIcon = [&](const wxString& path) {
        wxBitmapBundle bundle = wxBitmapBundle::FromSVGFile(sigflow::platform::ResourcePath(path), wxSize(24, 24));
        return bundle.GetBitmap(FromDIP((tbIconSize, tbIconSize)));
        };

    sideBar->AddTool(ID_PROJ, wxEmptyString, GetIcon("res\\ui_icons\\folder.svg"), "Project Manager", wxITEM_CHECK);
    sideBar->AddTool(ID_FLOW, wxEmptyString, GetIcon("res\\ui_icons\\tree.svg"), "SigFlow Tree", wxITEM_CHECK);
    sideBar->AddTool(ID_TBOX, wxEmptyString, GetIcon("res\\ui_icons\\components.svg"), "Component Library", wxITEM_CHECK);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    // AGUI-T07 / user direction: the fourth activity entry opens the whole-page
    // SigFlow-Edu-Agent workspace; the three business entries bring the workbench
    // back unchanged.
    sideBar->AddTool(ID_AGENT, wxEmptyString, GetIcon("res\\ui_icons\\agent.svg"),
                     "Teaching Agent", wxITEM_CHECK);
    m_agentRail = sideBar;
    m_lastWorkbenchRailId = ID_PROJ;  // the entry restored by leaving the page
#endif
    sideBar->ToggleTool(ID_PROJ, 1);
    // T-230：活动栏改用 token 化 chip 绘制（原 MyCustomToolBarArt 只处理 checked 态）
    // T-620：art 指针保留给键盘焦点环（A11Y-001；所有权仍属 wxAuiToolBar，THE-032）
    m_railArt = new UiToolBarArt();
    sideBar->SetArtProvider(m_railArt);
    sideNavHost->SetContent(sideBar);


    // 插件加载（P0-8：交由 Composer 组合器统一发现/加载/诊断）
    m_composer = new sigflow::Composer();

    // 1. 获取当前 main.exe 的绝对路径
    wxString exePath = wxStandardPaths::Get().GetExecutablePath();
    // 2. 提取 exe 所在的目录
    wxString exeDir = wxFileName(exePath).GetPath();
    // 3. 拼接出 plugins 文件夹的绝对路径
    wxString pluginDir = exeDir + wxFileName::GetPathSeparator() + "plugins";

    // 打印出来确认一下（可选）
    m_terminalCtrl->PrintOutput("Plugin Directory: " + pluginDir);

    // 4. 加载插件（legacy ISigPlugin + 新契约 IPluginInteraction），输出诊断报告
    const std::string composerReport = m_composer->LoadPlugins(
        sigflow::platform::Utf8String(pluginDir),
        sigflow::platform::Utf8String(exeDir),
        sigflow::platform::Utf8String(m_currentProjectPath));
    m_terminalCtrl->PrintOutput(wxString::FromUTF8(composerReport));

#if defined(SIGFLOW_BUILD_EDU_AGENT)
    // 教育版 Agent EDA Gateway + Python sidecar：两类 token 都只留在进程内。
    // sidecar 仅从 stdin bootstrap 获得其所需的 Agent→EDA/UI→Agent token，绝不放进
    // 命令行、URL、工程文件或终端日志。
    {
        eda::agent::GatewayConfig gatewayConfig;
        gatewayConfig.instanceId = "inst-" + MakeEphemeralGatewayToken().substr(0, 32);
        gatewayConfig.edition = "edu";
        gatewayConfig.port = 0;
        const std::string gatewayToken = MakeEphemeralGatewayToken();
        gatewayConfig.token = gatewayToken;
        gatewayConfig.uiToken = MakeEphemeralGatewayToken();
        sigflow::Composer* composer = m_composer;
        m_agentGateway = std::make_unique<eda::agent::GatewayServer>(
            gatewayConfig, [composer]() {
                std::vector<eda::agent::ReadyPlugin> ready;
                if (composer == nullptr) return ready;
                for (const auto& plugin : composer->ReadyPlugins()) {
                    eda::agent::ReadyPlugin entry;
                    entry.id = plugin.id;
                    entry.version = plugin.version;
                    entry.capabilities = plugin.capabilities;
                    // AD-12：把"插件在册但工具不可用"如实转给 Gateway，
                    // 让它把对应能力报成 ready=false + 可读原因。
                    entry.ready = plugin.ready;
                    entry.reason = plugin.reason;
                    ready.push_back(std::move(entry));
                }
                return ready;
            });
        m_agentGateway->SetJobServiceProvider([composer]() -> eda::IJobService* {
            return composer == nullptr ? nullptr : &composer->JobService();
        });
        // The Gateway owns no wx/trace objects.  It opens only trusted VCD
        // artifacts registered from a JobReport, using the wx-free backend.
        // FST/LXT remain explicitly unavailable until a matching backend is
        // supplied; they are never parsed as text or passed wholesale to Agent.
        m_agentGateway->SetWaveformBackendFactory([]() -> std::shared_ptr<eda::IWaveformBackend> {
            return std::make_shared<eda::wave::VcdWaveformBackend>();
        });
#ifndef SIGFLOW_CORE_BUILD
        m_agentRtlSimService = std::make_shared<eda::agent::RtlSimGatewayService>();
        m_agentRtlSimService->SetNetlistProvider(
            [](const eda::rtl::RtlProjectModel& model, const std::string& topModule,
               eda::Json& netlistOut, std::string& error) {
                if (topModule.empty() || topModule.find_first_of("/\\:") != std::string::npos ||
                    topModule == "." || topModule == "..") {
                    error = "active top module cannot be used as a netlist artifact name";
                    return false;
                }
                const std::filesystem::path root = eda::platform::PathFromUtf8(model.rootDir);
                const std::filesystem::path netlistPath = root / "yosys" /
                    eda::platform::PathFromUtf8(topModule + ".json");
                const std::filesystem::path provenancePath =
                    eda::platform::PathFromUtf8(netlistPath.string() + ".sigflow.json");
                std::ifstream provenanceFile(provenancePath, std::ios::binary);
                if (!provenanceFile) {
                    error = "no current-revision Yosys netlist is registered; run synthesis first";
                    return false;
                }
                std::string provenanceText((std::istreambuf_iterator<char>(provenanceFile)),
                                           std::istreambuf_iterator<char>());
                eda::Json provenance;
                try {
                    provenance = eda::Json::parse(provenanceText);
                } catch (...) {
                    error = "Yosys netlist provenance is invalid";
                    return false;
                }
                eda::rtl::RtlProjectService currentProject;
                std::string projectError;
                const std::filesystem::path projectFile = root / "sigflow.project";
                if (!currentProject.OpenProject(eda::platform::PathToUtf8(projectFile), projectError) ||
                    provenance.value("schema", std::string()) != "sigflow.rtl-netlist-provenance/1" ||
                    provenance.value("top_module", std::string()) != topModule ||
                    provenance.value("snapshot_fingerprint", std::string()) != currentProject.SnapshotFingerprint()) {
                    error = "Yosys netlist does not match the current RTL project revision";
                    return false;
                }
                const std::string expectedNetlistHash =
                    provenance.value("netlist_sha256", std::string());
                const std::string actualNetlistHash =
                    eda::platform::Sha256FileHex(netlistPath);
                if (expectedNetlistHash.empty() || actualNetlistHash.empty() ||
                    expectedNetlistHash != actualNetlistHash) {
                    error = "Yosys netlist artifact changed after its provenance was recorded";
                    return false;
                }
                std::ifstream netlistFile(netlistPath, std::ios::binary);
                if (!netlistFile) {
                    error = "current Yosys netlist artifact is unavailable";
                    return false;
                }
                std::string netlistText((std::istreambuf_iterator<char>(netlistFile)),
                                        std::istreambuf_iterator<char>());
                try {
                    netlistOut = eda::Json::parse(netlistText);
                } catch (...) {
                    error = "current Yosys netlist is not valid JSON";
                    return false;
                }
                return netlistOut.is_object() && netlistOut.contains("modules") &&
                       netlistOut["modules"].is_object();
            });
        m_agentGateway->SetRtlSimService(m_agentRtlSimService);
#endif
        std::string gatewayError;
        if (m_agentGateway->Start(gatewayError)) {
            m_agentGateway->RunAsync();
            m_agentEventTimer.SetOwner(this);
            Bind(wxEVT_TIMER, &MainFrame::OnAgentEventTimer, this, m_agentEventTimer.GetId());
            m_agentEventTimer.Start(500);
            m_terminalCtrl->PrintOutput(wxString::Format(
                "[edu-agent] EDA Gateway listening on 127.0.0.1:%d (instance %s)\n",
                m_agentGateway->Port(),
                wxString::FromUTF8(gatewayConfig.instanceId.c_str())));

            AgentServiceController::Config sidecarConfig;
            m_agentModelSettings = agent::AgentModelSettings::Load(eda::platform::AppDataRoot());
            sidecarConfig.modelApiKey = m_agentModelSettings.apiKey;
            sidecarConfig.modelName = m_agentModelSettings.model;
            sidecarConfig.modelBaseUrl = m_agentModelSettings.baseUrl;
            sidecarConfig.arguments.push_back("--u2-teaching-if-available");
            const std::string configuredSidecar =
                eda::platform::EnvUtf8("SIGFLOW_EDU_AGENT_EXECUTABLE");
            sidecarConfig.executable = AgentServiceController::DiscoverExecutable(
                wxString::FromUTF8(configuredSidecar.c_str()), exeDir);
            sidecarConfig.instanceId = gatewayConfig.instanceId;
            sidecarConfig.gatewayUrl = "http://127.0.0.1:" +
                std::to_string(m_agentGateway->Port());
            sidecarConfig.gatewayToken = gatewayToken;
            sidecarConfig.agentUiToken = MakeEphemeralGatewayToken();
            sidecarConfig.dataDirectory = wxString::FromUTF8(
                eda::platform::PathToUtf8(eda::platform::AppDataRoot() / "sigflow-edu-agent" /
                                          "local").c_str());
            sidecarConfig.workingDirectory = sidecarConfig.dataDirectory;
            m_teachingSession = std::make_unique<TeachingSessionController>(
                [this](const TeachingSessionController::Result& result) {
                    HandleAgentResult(result);
                    if (m_terminalCtrl == nullptr || result.recordsOnly) return;
                    if (result.state == TeachingSessionController::Result::State::Cancelled) {
                        m_terminalCtrl->PrintOutput("[edu-agent] teaching request cancelled\n");
                        return;
                    }
                    if (result.state == TeachingSessionController::Result::State::Failed) {
                        m_terminalCtrl->PrintOutput(
                            "[edu-agent] teaching request failed: " +
                            wxString::FromUTF8(result.errorCode.c_str()) + " " +
                            wxString::FromUTF8(result.errorMessage.c_str()) + "\n");
                        return;
                    }
                    const Json::Value cards = result.data["cards"];
                    std::string firstCardTitle;
                    std::size_t firstEvidenceCount = 0;
                    if (cards.isArray() && !cards.empty() && cards[0].isObject()) {
                        firstCardTitle = cards[0].get("title", "").asString();
                        const Json::Value evidence = cards[0]["evidence"];
                        firstEvidenceCount = evidence.isArray() ? evidence.size() : 0;
                    }
                    m_terminalCtrl->PrintOutput(wxString::Format(
                        "[edu-agent] teaching %s: %llu card(s), evidence=%llu, %s, project=%s revision=%s\n",
                        result.state == TeachingSessionController::Result::State::Degraded
                            ? "degraded" : result.state == TeachingSessionController::Result::State::Waiting
                                ? "waiting" : result.state == TeachingSessionController::Result::State::Pending
                                    ? "pending" : "succeeded",
                        static_cast<unsigned long long>(cards.isArray() ? cards.size() : 0),
                        static_cast<unsigned long long>(firstEvidenceCount),
                        wxString::FromUTF8(firstCardTitle.c_str()),
                        wxString::FromUTF8(result.projectId.c_str()),
                        wxString::FromUTF8(result.revision.c_str())));
                });
            sidecarConfig.onStatus = [this, agentInstanceId = gatewayConfig.instanceId](
                                         const AgentServiceController::Status& status) {
                if (m_teachingSession && status.generation != m_agentClientGeneration) {
                    m_agentClientGeneration = status.generation;
                    m_agentApiClient.reset();
                    m_agentCapabilities = Json::Value();
                    m_agentCapabilitiesNext = {};
                    m_teachingSession->InvalidateGeneration(status.generation);
                    if (m_agentWorkspace) {
                        m_agentWorkspace->Model().SetGeneration(status.generation);
                        m_agentWorkspace->SetWorkflowActions(false, false, false, false, {});
                        m_agentWorkspace->SetExternalBusy(false);
                        if (m_agentPendingSubmission)
                            m_agentWorkspace->NotifySubmissionFinished(m_agentPendingSubmission, false,
                                wxString::FromUTF8("教学服务已重启，请重新提交。"));
                    }
                    m_agentPendingSubmission = 0;
                }
                if (status.state != AgentServiceController::State::Ready) {
                    m_agentApiClient.reset();
                    m_agentCapabilities = Json::Value();
                }
                if (status.state == AgentServiceController::State::Ready && m_agentSidecar) {
                    if (!m_agentApiClient || m_agentClientGeneration != status.generation) {
                        AgentApiClient::Config clientConfig;
                        clientConfig.port = status.port;
                        clientConfig.token = m_agentSidecar->uiToken();
                        clientConfig.instanceId = agentInstanceId;
                        m_agentApiClient = std::make_shared<const AgentApiClient>(
                            std::move(clientConfig));
                        m_agentClientGeneration = status.generation;
                    }
                }
                if (m_terminalCtrl == nullptr) return;
                const char* state = "stopped";
                switch (status.state) {
                case AgentServiceController::State::Disabled: state = "disabled"; break;
                case AgentServiceController::State::Starting: state = "starting"; break;
                case AgentServiceController::State::Ready: state = "ready"; break;
                case AgentServiceController::State::BackingOff: state = "backing-off"; break;
                case AgentServiceController::State::Failed: state = "failed"; break;
                case AgentServiceController::State::Stopped: break;
                }
                m_terminalCtrl->PrintOutput(wxString::Format(
                    "[edu-agent] sidecar %s: %s\n", wxString::FromUTF8(state),
                    wxString::FromUTF8(status.message.c_str())));
            };
            m_agentSidecar = std::make_unique<AgentServiceController>(std::move(sidecarConfig));
            m_agentSidecar->Start();
        } else {
            m_terminalCtrl->PrintOutput(wxString::Format(
                "[edu-agent] EDA Gateway disabled: %s\n",
                wxString::FromUTF8(gatewayError.c_str())));
            m_agentGateway.reset();
        }
    }
    if (m_verilogEditor) {
        m_verilogEditor->Bind(wxEVT_STC_MODIFIED, [this](wxStyledTextEvent& event) {
            const int modification = event.GetModificationType();
            if (!m_verilogEditor->m_isLoading &&
                (modification & (wxSTC_MOD_INSERTTEXT | wxSTC_MOD_DELETETEXT)) != 0 &&
                m_agentGateway && !m_agentProjectId.empty()) {
                m_agentGateway->MarkProjectDirty(m_agentProjectId, true);
            }
            if (!m_verilogEditor->m_isLoading) MarkAgentContextDirty();
            event.Skip();
        });
        m_verilogEditor->Bind(wxEVT_STC_UPDATEUI, [this](wxStyledTextEvent& event) {
            // UPDATEUI covers caret/selection movement without reading Scintilla from a
            // Gateway worker.  The 500 ms Agent timer performs the bounded snapshot.
            MarkAgentContextDirty();
            event.Skip();
        });
    }
#endif

    auto* leftRegionHost = new UiRegionHost(this);
    wxSimplebook* leftSideNotebook = new wxSimplebook(leftRegionHost, wxID_ANY,
        wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    m_agentWorkbenchBook = leftSideNotebook;
#endif
    leftRegionHost->SetContentInset(UiTheme::Spacing::S1);
    leftRegionHost->SetContent(leftSideNotebook);

    m_projectTreePanel->Reparent(leftSideNotebook);
    m_sigFlowTreePanel->Reparent(leftSideNotebook);
    m_toolbox->Reparent(leftSideNotebook);
    leftSideNotebook->AddPage(m_projectTreePanel, "Project Manager");
    leftSideNotebook->AddPage(m_sigFlowTreePanel, "SigFlow Tree");
    leftSideNotebook->AddPage(m_toolbox, "Component Library");

    auto onRailTool = [=, this](wxCommandEvent& e) {
        int clickedId = e.GetId();
        wxAuiPaneInfo& pane = m_auiMgr.GetPane("left_sidebar");
        // 1. 实现互斥选中（就像 Notebook 切换标签一样）
        sideBar->ToggleTool(ID_PROJ, clickedId == ID_PROJ);
        sideBar->ToggleTool(ID_FLOW, clickedId == ID_FLOW);
        sideBar->ToggleTool(ID_TBOX, clickedId == ID_TBOX);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
        sideBar->ToggleTool(ID_AGENT, clickedId == ID_AGENT);
        if (clickedId == ID_AGENT) {
            // Whole page becomes the education Agent page: business docks hidden,
            // canvas/editor and their panes preserved underneath.
            ShowAgentWorkspace(true);
            sideBar->Refresh();
            return;
        }
        // A business entry always returns to the workbench first (from any form),
        // then switches the left book, so leaving is never a separate step.
        if (m_agentForms && m_agentForms->IsFullPage()) {
            SetAgentForm(agent::gui::AgentForm::None);
        }
        m_lastWorkbenchRailId = clickedId;
#endif

        // 2. 刷新工具栏视觉状态
        sideBar->Refresh();

        // 3. 切换右侧面板（假设你用了 wxSimplebook）
        if (clickedId == ID_PROJ) {
            leftSideNotebook->SetSelection(0);
            pane.Caption("Project Manager");
        }
        else if (clickedId == ID_FLOW) {
            leftSideNotebook->SetSelection(1);
            pane.Caption("SigFlow Tree");
        }
        else if (clickedId == ID_TBOX) {
            leftSideNotebook->SetSelection(2);
            pane.Caption("Component Library");
        }
        m_auiMgr.Update();
        };
    Bind(wxEVT_TOOL, onRailTool, ID_PROJ, ID_TBOX);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    Bind(wxEVT_TOOL, onRailTool, ID_AGENT, ID_AGENT);
#endif
    sideBar->Realize();

    // 顶端工具栏
    // D-002 修复：加入 wxAUI_TB_HORZ_TEXT（= TEXT | HORZ_LAYOUT）。
    // 此前样式里没有 TEXT 位，工具栏的 GetToolSize 就**不会为文字预留宽度**；
    // 而 AddTool 的 label 一直是有的（"New"/"Open"/"Save"/"Reclaim"/"Start"/"Stop"），
    // 自绘 Art 一画文字就会溢出并压到相邻按钮上（用户实测："组件太小、容不下文字"）。
    // T-520 缺陷 B 修复：加入 wxAUI_TB_OVERFLOW —— 窄屏放不下的工具项会被停放进溢出 chevron
    // （可点、可键盘到达），而不是被压成 0 宽。SPEC LAY-019 的"工具栏横向滚动"在 wxAUI 中的
    // 等价可达性手段就是溢出停放（A11Y-010 亦允许"横向滚动工具条"）。
    wxAuiToolBar* topBar = new wxAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxAUI_TB_HORIZONTAL | wxAUI_TB_PLAIN_BACKGROUND | wxAUI_TB_HORZ_TEXT | wxAUI_TB_OVERFLOW);

    topBar->SetToolBitmapSize(tbIconSize);

    // --- 左侧：项目与控制组 ---
    topBar->AddTool(ID_TB_NEW, "New", GetIcon("res\\ui_icons\\new.svg"), "New Project");
    topBar->AddTool(ID_TB_OPEN, "Open", GetIcon("res\\ui_icons\\open.svg"), "Open Project");
    topBar->AddTool(ID_TB_SAVE, "Save", GetIcon("res\\ui_icons\\save.svg"), "Save All");
    topBar->AddSeparator();

    topBar->AddTool(ID_TB_RECLAIM, "Reclaim", GetIcon("res\\ui_icons\\reclaim.svg"), "Reclaim Memory");
    topBar->AddSeparator();

    topBar->AddTool(ID_TB_START, "Start", GetIcon("res\\ui_icons\\start.svg"), "Start Simulation");
    topBar->AddTool(ID_TB_STOP, "Stop", GetIcon("res\\ui_icons\\stop.svg"), "Stop Simulation");

    // DEC-12：按 GUI 设计增加唯一玻璃 CTA，原六项/快捷键保持。
    topBar->AddSeparator();
    // T-520 缺陷 B：内嵌控件（AddControl）无法进入 AUI 溢出停放，窄屏放不下时会被压成 0 宽，
    // 因此保存句柄，交由 ApplyResponsiveLayout() 按真实布局决定显隐。
    m_synthesizeCta = UiToolBarArt::CreateSynthesizeButton(topBar, ID_TB_SYNTHESIZE);
    topBar->AddControl(m_synthesizeCta);
    Bind(wxEVT_TOOL, [this](wxCommandEvent&) { DoFpgaSynthesis(); }, ID_TB_SYNTHESIZE);

    // DEC-05: native title bar retained; its three layout switches live in the
    // existing toolbar and share the exact same state as Window and Quick Pick.
    topBar->AddStretchSpacer();
    m_layoutControls = new wxControl(topBar,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxBORDER_NONE);
    auto* layoutButtons = new wxBoxSizer(wxHORIZONTAL);
    const UiTheme::Visibility targets[] = {UiTheme::Visibility::Left,UiTheme::Visibility::Bottom,UiTheme::Visibility::Right};
    const char* labels[] = {"Side Bar","Panel","Side Panel"};
    for(int i=0;i<3;++i) {
        m_layoutButtons[i]=new UiLayoutChoice(m_layoutControls,labels[i],[this,target=targets[i]] {TogglePanelVisibility(target);},{},true);
        layoutButtons->Add(m_layoutButtons[i],0,wxALIGN_CENTER_VERTICAL|wxRIGHT,FromDIP(2));
    }
    auto* pickerButton=new UiLayoutChoice(m_layoutControls,"Layout...",[this] {ShowLayoutPicker();},{},true);
    layoutButtons->Add(pickerButton,0,wxALIGN_CENTER_VERTICAL);
    m_layoutControls->SetSizerAndFit(layoutButtons);
    topBar->AddControl(m_layoutControls);
    // T-620 / KEY-007：CHAR_HOOK 负责「输入来源记录 + 工具栏方向键路由」；
    // 本处理器只记录与路由，绝不消费 Tab / Ctrl+Tab / Esc / 编辑器按键。
    // 绑定顺序：后绑定的先执行 → 先绑 OnLayoutKey，保证 OnKeyboardCharHook 先跑（它只会 Skip）。
    Bind(wxEVT_CHAR_HOOK,&MainFrame::OnLayoutKey,this);
    Bind(wxEVT_CHAR_HOOK,&MainFrame::OnKeyboardCharHook,this);
    // 方案 B：Alt+<字母> / F10 打开自绘菜单条（原生条已摘除，助记符需自行接住）。
    // CHAR_HOOK 后绑定者先执行 → 本处理器最先看到按键，命中才消费，否则 Skip。
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& event) {
        if (HandleMenuBarKeyboard(event)) return;
        event.Skip();
    });


    // T-230 / GAP-C3：顶部工具栏此前使用**默认 Art**（与活动栏外观不一致），改为同一套 chip Art。
    // ⚠️ 必须在 Realize() **之前**安装：Realize 会按当前 Art 的 GetToolSize 计算每个项的尺寸，
    //    晚一步就会沿用默认 Art 算出的（偏小）尺寸，从而画不下图标+文字。
    m_topBarArt = new UiToolBarArt();
    topBar->SetArtProvider(m_topBarArt);
    topBar->Realize();
    // T-620 / A11Y-002：普通 AUI tool item 自绘，聚焦时必须可见且可键盘激活。
    m_topBarKeyboard = std::make_unique<UiToolBarKeyboard>(topBar, m_topBarArt);
    m_railKeyboard = std::make_unique<UiToolBarKeyboard>(sideBar, m_railArt);
    // 绑定顶端工具栏按钮事件：将工具栏按钮的点击映射到 MainFrame 的业务函数
    Bind(wxEVT_TOOL, [this](wxCommandEvent& e) {
        switch (e.GetId()) {
        case ID_TB_NEW:
            DoFileNew();
            break;
        case ID_TB_OPEN:
            DoFileOpen();
            break;
        case ID_TB_SAVE:
            DoFileSave();
            break;
        case ID_TB_RECLAIM:
            DoSimClean(); // 复用清理接口作为回收占位行为
            break;
        case ID_TB_START:
            DoSimRun();
            break;
        case ID_TB_STOP:
            DoSimCancel();
            break;
        default:
            break;
        }
    }, ID_TB_NEW, ID_TB_STOP);
    
    auto* rightRegionHost = new UiRegionHost(this);
    wxAuiNotebook* rightNotebook = new wxAuiNotebook(rightRegionHost, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxAUI_NB_TOP | wxAUI_NB_TAB_MOVE | wxAUI_NB_TAB_EXTERNAL_MOVE | wxAUI_NB_TAB_SPLIT |
        wxBORDER_NONE);
    rightRegionHost->SetContentInset(UiTheme::Spacing::S1);
    rightRegionHost->SetContent(rightNotebook);
    // 确保页签用 UiTabArt（纯白底 + 下端绿线）；否则落回默认 Art，选中页签会被画成黑底白字。
    rightNotebook->SetArtProvider(new UiTabArt());

    m_sfnPropertyPanel->Reparent(rightNotebook);
    rightNotebook->AddPage(m_sfnPropertyPanel, "Property");
    m_fpgaPinBindingPanel->Reparent(rightNotebook);
    rightNotebook->AddPage(m_fpgaPinBindingPanel, "Pin Binding");

    auto* centerRegionHost = new UiRegionHost(this);
    wxWindow* workbenchParent = centerRegionHost;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    m_agentWorkspaceHost = new agent::gui::AgentWorkspaceHost(centerRegionHost);
    workbenchParent = m_agentWorkspaceHost;
#endif
    auto* mainSplitter = new UiWorkspaceSplitter(workbenchParent, wxID_ANY,
        wxDefaultPosition, wxDefaultSize,
        wxSP_LIVE_UPDATE | wxSP_3DSASH | wxBORDER_NONE);
    centerRegionHost->SetContentInset(UiTheme::Spacing::S1);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    m_agentWorkspaceHost->SetWorkbench(mainSplitter);
    centerRegionHost->SetContent(m_agentWorkspaceHost);
    // AGUI-T08: presentation coordinator for Center/Dock/Float/Pet. It creates
    // only the overlay card and the standby bubble; panes stay MainFrame's.
    m_agentForms = std::make_unique<agent::gui::AgentFormCoordinator>(
        m_agentWorkspaceHost);
    m_agentForms->SetFormObserver([this](agent::gui::AgentForm) {
        ApplyAgentFormState();
    });
#else
    centerRegionHost->SetContent(mainSplitter);
#endif
    m_editorChrome->Reparent(mainSplitter);
    m_designBoardTabs = new wxAuiNotebook(mainSplitter,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxAUI_NB_TOP|wxBORDER_NONE);
    m_designBoardTabs->SetArtProvider(new UiTabArt());
    m_canvas->Reparent(m_designBoardTabs);
    m_designBoardTabs->AddPage(m_canvas,wxString::FromUTF8("设计画布"));
    m_virtualBoardPanel = new sigflow::virtual_lab::VirtualBoardPanel(m_designBoardTabs,m_virtualController);
    m_designBoardTabs->AddPage(m_virtualBoardPanel,wxString::FromUTF8("虚拟实验箱"));
    m_virtualBoardPanel->SetProjectProvider([this]{
        if(m_currentProjectPath.IsEmpty())throw std::runtime_error("请先打开工程，或使用 M0 参考实验入口。");
        auto root=std::filesystem::u8path(m_currentProjectPath.ToStdString(wxConvUTF8));
        if(!std::filesystem::is_directory(root))root=root.parent_path();
        auto descriptor=root/"virtual.project.json";if(!std::filesystem::exists(descriptor))throw std::runtime_error("E_VIRTUAL_PROJECT_REQUIRED: 工程根目录需要 virtual.project.json，显式声明时钟、CST 与输入角色。");
        auto project=sigflow::virtual_lab::VirtualProjectSessionBuilder::ReadProject(descriptor);wxString top;std::vector<wxString> files;
        if(LoadProjectConfig(m_currentProjectPath,top,files)){project["top_module"]=top.ToStdString(wxConvUTF8);project["source_files"]=eda::Json::array();for(const auto& file:files)project["source_files"].push_back(file.ToStdString(wxConvUTF8));}return project;
    });
    // 拖出独立浮动窗口：只迁移视图宿主，绝不销毁共享会话控制器（SPEC §4.4）。
    m_virtualBoardPanel->SetFloatOutHandler([this]{PopOutVirtualBoard();});
    m_virtualController->SetDiagnosticHandler([this](const eda::Json& d){
        const auto& result=m_virtualController->BuildResult();if(result.contains("validation"))m_fpgaPinBindingPanel->InstallVirtualValidation(result.at("validation"));
        m_fpgaPinBindingPanel->FocusPortBit(d.value("port_ref",std::string()));auto* tabs=dynamic_cast<wxAuiNotebook*>(m_fpgaPinBindingPanel->GetParent());
        if(tabs)for(size_t i=0;i<tabs->GetPageCount();++i)if(tabs->GetPage(i)==m_fpgaPinBindingPanel)tabs->SetSelection(i);
    });
    // LAY-010：画布 / 编辑器默认 62% / 38%，拖拽范围 25%–80%
    // 此处先给一个占位高度；真实比例在客户区尺寸确定后统一设置（见构造函数末尾的骨架尺寸段）
    mainSplitter->SplitHorizontally(m_designBoardTabs, m_editorChrome, FromDIP(430));
    mainSplitter->SetMinimumPaneSize(FromDIP(UiTheme::Skeleton::SplitMinPx)); // 防止某个窗口被缩成 0 找不到了
    mainSplitter->EnableAccessibleSash();
    // T-620 / KEY-008：sash 聚焦时 ←/→ 每次 12 DIP 调整侧栏宽度；
    // 最小/最大保护（LAY-006 主侧栏 210–460、DEC-04 辅助侧栏 210–520）由主窗按
    // AUI pane 自身的 MinSize/MaxSize 执行，见 StepPrimarySideBarWidth()。
    mainSplitter->SetSideBarStepHandler([this](int step) { StepPrimarySideBarWidth(step); });



    m_bottomHost = new UiRegionHost(this);
    wxAuiNotebook* bottomNotebook = new wxAuiNotebook(m_bottomHost, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxAUI_NB_TOP | wxAUI_NB_TAB_MOVE | wxAUI_NB_TAB_EXTERNAL_MOVE | wxAUI_NB_TAB_SPLIT |
        wxBORDER_NONE);
    m_bottomNotebook = bottomNotebook;
    m_bottomHost->SetContentInset(UiTheme::Spacing::S1);   // 与其它栏统一间距，且减小与中部画布的空隙
    m_bottomHost->SetContent(bottomNotebook);
    bottomNotebook->SetArtProvider(new UiTabArt());   // 同上：避免默认 Art 的黑色选中页签

    m_terminalCtrl->Reparent(bottomNotebook);
    m_wavePanel->Reparent(bottomNotebook);
    bottomNotebook->AddPage(m_terminalCtrl, "Terminal");
    bottomNotebook->AddPage(m_wavePanel, "Waveform");
    m_faultInjectionPanel = new sigflow::virtual_lab::FaultInjectionPanel(bottomNotebook,m_virtualController);
    bottomNotebook->AddPage(m_faultInjectionPanel,wxString::FromUTF8("实验故障"));
    m_virtualUartPanel=new sigflow::virtual_lab::VirtualUartPanel(bottomNotebook,m_virtualController);
    bottomNotebook->AddPage(m_virtualUartPanel,wxString::FromUTF8("虚拟串口"));
    m_virtualTeachingPanel=new sigflow::virtual_lab::VirtualTeachingPanel(bottomNotebook,m_virtualController,m_virtualBoardPanel,m_wavePanel);bottomNotebook->AddPage(m_virtualTeachingPanel,wxString::FromUTF8("教学与虚拟 TraceBridge"));
#ifndef SIGFLOW_CORE_BUILD
    // P5-04: Verification Center -- a read-only view over the verification artifacts
    // (tests, latest results, coverage, failure debug links). It reads the stable view
    // model, so the panel and the headless CI report show the same numbers.
    m_verificationCenterPanel = new sigflow::verification::VerificationCenterPanel(bottomNotebook);
    // A failure in the Verification Center opens the waveform at the failure time: the
    // panel asks, the host decides which wave panel to use.
    m_verificationCenterPanel->SetArtifactHook(
        [this](const std::string& manifestPath) {
            // The VEM documents become gateway artifacts, so an agent reads them through
            // the same authorized route as every other artifact (revision + sha256).
            if (!m_agentGateway) return;
            sigflow::verification::VemManifest manifest;
            std::string error;
            if (!sigflow::verification::ReadVemManifest(manifestPath, manifest, error)) return;
            for (const auto& record : sigflow::verification::BuildArtifactRecords(manifest)) {
                m_agentGateway->RegisterArtifact(record);
            }
        });
    m_verificationCenterPanel->SetWaveJump(
        [this](const std::string& path, std::uint64_t tick) -> bool {
            if (!m_wavePanel) return false;
            if (!path.empty() && !m_wavePanel->OpenTrace(path)) return false;
            return m_wavePanel->JumpToTime(static_cast<sigflow::trace::TimeValue>(tick));
        });
    bottomNotebook->AddPage(m_verificationCenterPanel, wxString::FromUTF8("验证中心"));
#endif
    // 教学 Agent 联动：脱敏证据经既有 edu-agent 通道提交；助教不接触
    // faults.private.json，判分仍由可信侧 teaching.grade.submit 裁决。
    m_virtualTeachingPanel->SetAgentBridge([this](const eda::Json& evidence){
        auto question=std::string("学生正在虚拟 FPGA 实验中盲测排障。以下为脱敏证据快照（双端 Probe 读数、"
            "波形首个分歧与提示记录）。请给出自然语言排查解释与下一步测量建议，不要猜测或列举秘密故障：\n")
            +evidence.dump(2);
        StartTeachingRequest(question,"virtual-evidence");
        return eda::Json{{"status","submitted"},{"channel","eda-agent-gateway"}};
    });
    m_virtualWaveSubscription = m_virtualController->Subscribe([this]{
        if(auto source=m_virtualController->Source()){
            m_wavePanel->FollowLiveTrace(source);
            m_virtualSourceSeen=source;
        }
    });


    // 1. 先最大化窗口，确保尺寸基准正确
    this->Maximize(true);
    this->Layout(); // 让基础布局先跑一遍

    // 2. 骨架尺寸：统一取自 UiTheme::Skeleton（DIP）
    //    规范：LAY-001/LAY-002(rail 46) · LAY-006(主侧栏 282，210–460) · DEC-04(辅助侧 264，210–520) · LAY-009(底部 174)
    //    旧实现为 dcSize.x*0.1 / dcSize.y*0.1 的硬编码比例，且注释与实现不符（GAP-B2）
    const int leftW   = FromDIP(UiTheme::Skeleton::LeftW);
    const int rightW  = FromDIP(UiTheme::Skeleton::RightW);
    const int bottomH = FromDIP(UiTheme::Skeleton::BottomH);

    // 3. 配置 Pane
#ifdef __WXMSW__
    // 方案 B：自绘菜单条（原生条已在构造开头从非客户区摘除）。
    // Layer 11 让它成为最外层顶部行 —— 横跨整窗、压在活动栏（Layer 10）之上，
    // 位置与设计稿的菜单条一致。
    m_menuBarPanel = new UiMenuBar(this, m_mainMenuBar);
    m_auiMgr.AddPane(m_menuBarPanel, wxAuiPaneInfo()
        .Name("menuBar")
        .Top()
        .Layer(13)          // 最高层：菜单行在最上面，横跨整窗
        .MinSize(-1, FromDIP(UiTheme::Skeleton::MenuBarH))
        .BestSize(-1, FromDIP(UiTheme::Skeleton::MenuBarH))
        .CaptionVisible(false)
        .CloseButton(false)
        .Gripper(false)
        .PaneBorder(false)
        .Fixed()
        .Movable(false));
    InstallMenuAccelerators();
#endif
    m_auiMgr.AddPane(topBar, wxAuiPaneInfo()
        .Name("topBar")
        .Top()
        .Layer(12)          // 高于活动栏(10)：工具栏自成一行、在菜单行之下铺满整宽
        .MinSize(-1, FromDIP(UiTheme::Skeleton::ToolBarH))
        .BestSize(-1, FromDIP(UiTheme::Skeleton::ToolBarH))
        .CaptionVisible(false)
        .CloseButton(false)
        .Gripper(false)
        .Fixed()
        .PaneBorder(true) // 移除 AUI 管理的边框
        .Movable(false)    // 固定位置，防止用户拖动导致 UI 错位
    );

    m_auiMgr.AddPane(sideNavHost, wxAuiPaneInfo()
        .Name("sideNav")
        .Left()
        .Layer(10)               // 高 Layer 值保证它在最左侧“长条”显示
        .CaptionVisible(false)
        .CloseButton(false)
        .PinButton(false)
        .Gripper(false)
        .PaneBorder(true)       // 尝试使用 PaneBorder
        .Fixed()
        .MinSize(FromDIP(UiTheme::Skeleton::RailW), -1)
        .BestSize(FromDIP(UiTheme::Skeleton::RailW), -1));

    m_auiMgr.AddPane(leftRegionHost, wxAuiPaneInfo()
        .Name("left_sidebar").Caption("Project Manager").Left().Layer(9)
        .BestSize(leftW, -1)
        .MinSize(FromDIP(UiTheme::Skeleton::LeftMinW), -1)
        .MaxSize(FromDIP(UiTheme::Skeleton::LeftMaxW), -1)
        .FloatingSize(leftW, 600) // 诱导 AUI 记录这个宽度
        .PaneBorder(true)
        .Floatable(true)          // LAY-033：工具 pane 统一可浮动（原为 false，与右/底不一致）
        // ⚠️ 恢复（合并回归修复）：caption 必须可见 —— wxAUI 只能**由 caption 起拖**
        //    （`wxAuiManager::OnLeftDown` 要求命中 `typeCaption` part）。
        //    合并后的 GUI 重设计为"顶部齐平"把 caption 隐掉，导致左/右栏**没有任何拖放把手**，
        //    用户报"类似 VSCode 的可拖放页面机制没了"。
        //    `.PinButton(true)`：caption 右端给出**看得见、点得着**的图钉按钮 ——
        //    点一下即浮动、再点收回（wxAUI 的 pin 语义），用户不必"猜哪里能拖"。
        .CaptionVisible(true).CloseButton(false).MaximizeButton(true).PinButton(true));

    m_auiMgr.AddPane(rightRegionHost, wxAuiPaneInfo()
        .Name("right_sidebar").Caption("Side Panel").Right().Layer(8)
        .BestSize(rightW, -1)
        .MinSize(FromDIP(UiTheme::Skeleton::RightMinW), -1)
        .MaxSize(FromDIP(UiTheme::Skeleton::RightMaxW), -1)
        .FloatingSize(rightW, 600)
        .Floatable(true)
        // ⚠️ 恢复（同左栏）：caption 是 wxAUI 唯一的拖放把手，隐掉就等于禁用了拖放/浮动。
        //    Pin 按钮 = caption 右端的可点击"浮动/收回"入口。
        .CaptionVisible(true)
        .MaximizeButton(true)
        .PinButton(true)
        .CloseButton(false));

    m_auiMgr.AddPane(m_bottomHost, wxAuiPaneInfo()
        .Name("bottom_tabs").Caption("Console").Bottom().Layer(7)   // 内侧停靠：终端只在左/右栏之间，左栏延伸到最底（消除左下角黑块）
        .BestSize(-1, bottomH)
        .MinSize(-1, FromDIP(80))
        .FloatingSize(800, bottomH)
        .Floatable(true)
        .MaximizeButton(true)
        .PinButton(true)        // 与左/右栏一致：caption 上的图钉按钮 = 浮动/收回
        .CloseButton(false));

    m_auiMgr.AddPane(centerRegionHost, wxAuiPaneInfo()
        .Name("center_area")
        .CenterPane()       // 设为中心区域
        .PaneBorder(true));

    // --- 4. 暴力修正方案：手动干预 Sash 位置 ---
    m_auiMgr.Update();

    // 如果 Update 后还是没变，这是因为 AUI 的内部状态已经锁定。
    // 我们尝试手动修改 PaneInfo 里的 dock_size 并再次强制 Update。
    this->CallAfter([this]() {
        if (m_canvas) {
            m_canvas->AdjustScaleToFit(); // 你自定义的强制适配函数
        }
        });
    m_auiMgr.GetPane("left_sidebar").BestSize(leftW, -1);
    m_auiMgr.GetPane("right_sidebar").BestSize(rightW, -1);
    m_auiMgr.GetPane("bottom_tabs").BestSize(-1, bottomH);

    m_auiMgr.Update();

    // --- 5. 中区分栏的初始比例与拖拽范围（LAY-010；客户区尺寸此时已确定）---
    if (mainSplitter != nullptr && mainSplitter->IsSplit()) {
        const int clientH = mainSplitter->GetClientSize().y;
        if (clientH > 0) {
            const int minPane = mainSplitter->GetMinimumPaneSize();
            int sash = static_cast<int>(clientH * UiTheme::Skeleton::SplitRatio);
            sash = std::max(minPane, std::min(sash, clientH - minPane));
            mainSplitter->SetSashPosition(sash);
        }
        mainSplitter->SetSashGravity(UiTheme::Skeleton::SplitRatio); // 缩放窗口时保持 62/38

        // 拖拽范围限制为 25%–80%（超出时纠正）
        mainSplitter->Bind(wxEVT_SPLITTER_SASH_POS_CHANGING, [mainSplitter](wxSplitterEvent& evt) {
            const int total = mainSplitter->GetClientSize().y;
            if (total <= 0) {
                evt.Skip();
                return;
            }
            const int minPos = total * 25 / 100;
            const int maxPos = total * 80 / 100;
            const int pos = evt.GetSashPosition();
            const int clamped = std::max(minPos, std::min(maxPos, pos));
            if (clamped != pos) {
                evt.SetSashPosition(clamped);
            }
            evt.Skip();
            });
    }

   


    m_auiMgr.SetFlags(m_auiMgr.GetFlags() |
        wxAUI_MGR_ALLOW_ACTIVE_PANE |
        wxAUI_MGR_ALLOW_FLOATING |    // 允许浮动
        wxAUI_MGR_LIVE_RESIZE);       // 实时调整大小，体验更好
    UiDockArt* mda = new UiDockArt();
    m_auiMgr.SetArtProvider(mda);
    mda->UpdateMetrics(this);

    // T-660（PLT-009 / PLT-010 / THE-033）：DPI / 显示器 / 系统配色三类事件统一走全量重算。
    // THE-033 要求类型安全获取 Art（dynamic_cast），并补上此前 0 命中的 wxEVT_SYS_COLOUR_CHANGED。
    Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent& evt) {
        evt.Skip();
        OnDpiOrDisplayChanged("DPI");
    });
    Bind(wxEVT_DISPLAY_CHANGED, [this](wxDisplayChangedEvent& evt) {
        evt.Skip();
        OnDpiOrDisplayChanged("display");
    });
    Bind(wxEVT_SYS_COLOUR_CHANGED, [this](wxSysColourChangedEvent& evt) {
        evt.Skip();
        // 系统配色变化：跟随系统时才真正改变；DEC-11 期间有效档恒为浅色，但回调必须存在且安全
        ApplyTheme();
    });

    m_auiMgr.Update();

    // --- 6. 布局持久化：捕获默认 perspective 并尝试恢复用户配置（LAY-031 / LAY-032）---
    RestoreLayoutState();

    // --- 7. 主题：订阅变更并首次应用（T-120；SPEC THE-028 / THE-030）---
    m_themeSubscription = UiTheme::Subscribe([this]() { ApplyTheme(); });
    ApplyTheme();

    // --- 8. 状态栏右区首次填充（T-340；CMP-070…CMP-073）---
    SyncActiveCanvas();

    // --- 9. Tab 顺序 = 视觉顺序（T-620；KEY-007 / A11Y-003）---
    //     放在 RestoreLayoutState() 之后：恢复的 perspective 若把某个 pane 变成浮动窗，
    //     它的父窗口就不再是本帧，SetupTabOrder() 会按 GetParent() 判断并跳过（避免 wxCHECK_RET 断言）。
    m_tabOrder[0] = topBar;
    // Pane wrappers are the direct MainFrame children after RV-T03. Keep the
    // chain anchored at those hosts; CollectTabStops() still descends into the
    // original toolbar/notebook/splitter content.
    m_tabOrder[1] = sideNavHost;
    m_tabOrder[2] = leftRegionHost;
    m_tabOrder[3] = centerRegionHost;
    m_tabOrder[4] = rightRegionHost;
    m_tabOrder[5] = m_bottomHost;
    SetupTabOrder();
}

namespace {
/// 版本名（编译期宏；未定义时回退 unknown）
wxString EditionName()
{
#if defined(SIGFLOW_EDITION)
    return wxString::FromUTF8(SIGFLOW_EDITION);
#else
    return wxS("unknown");
#endif
}

/// 布局作用域键（LAY-031）：`Ui/Layout/v2/<edition>/<mode>`；本轮只使用 workspace 模式
wxString LayoutScope()
{
    return UiTheme::LayoutStore::ScopeKey(EditionName(), wxS("workspace"));
}
}  // namespace

// T-250：恢复布局（仅 AUI perspective 与状态读取；六栏显隐的应用由 T-510 的布局引擎消费）
void MainFrame::RestoreLayoutState()
{
    // 先捕获本版本默认 perspective：任何恢复失败都可以回退到它
    m_defaultPerspective = m_auiMgr.SavePerspective();

    m_layoutState = UiTheme::LayoutState::Defaults();

    wxConfigBase* cfg = wxConfigBase::Get(false);
    if (cfg == nullptr) {
        return;  // 配置后端不可用（只读环境回退 wxMemoryConfig 等）→ 保持默认
    }

    const wxString scope = LayoutScope();
    wxString note;
    m_layoutState = UiTheme::LayoutStore::Load(cfg, scope, &note);
    if (!note.empty()) {
        // LAY-032：坏配置已按默认/边界修正，给出可读反馈但不阻塞启动
        SetStatusText(note, 0);
    }

    const wxString savedPerspective = UiTheme::LayoutStore::LoadPerspective(cfg, scope);
    if (!savedPerspective.empty()) {
        if (!m_auiMgr.LoadPerspective(savedPerspective)) {
            // 恢复失败：回退到本版本默认布局，不留下半加载状态
            m_auiMgr.LoadPerspective(m_defaultPerspective);
            SetStatusText(wxS("布局恢复失败，已回到默认布局"), 0);
        }
        m_auiMgr.Update();
    }

    // T-510：perspective 恢复之后再施加六栏显隐，确保用户显隐状态优先于 perspective 中的 pane 可见性
    ApplyLayoutVisibility();

    // T-520：最小窗口尺寸（PLT-006：640×480 下不得出现横向滚动条、不得控件截断）
    SetMinSize(FromDIP(UiTheme::MinimumFrameSize()));

    // T-520：窄屏断点联动（LAY-019）。客户区宽度变化时重算 dock clamp 与辅助侧栏自动隐藏。
    Bind(wxEVT_SIZE, [this](wxSizeEvent& evt) {
        evt.Skip();
        ApplyResponsiveLayout();
    });
    ApplyResponsiveLayout();

    // T-660 / PLT-010：几何恢复后必须校验目标工作区 —— 副屏被拔掉时，
    // perspective 里的 floatx/floaty 或主窗位置可能把窗口丢在屏幕外。
    EnsureWindowsOnScreen();
}

// T-120：主题切换入口（菜单/后续工具栏按钮共用）
// UiTheme::SetMode 负责持久化到 wxConfig 键 `Ui/Theme/Mode` 并通知订阅者，
// 本窗口的订阅回调即 ApplyTheme()（SPEC THE-006/THE-008/THE-028）。
void MainFrame::SetThemeMode(UiTheme::Mode mode)
{
    UiTheme::SetMode(mode);

    // 菜单单选态与主题保持一致（菜单可能由 RebuildWindowMenu 重建过）
    if (auto* bar = dynamic_cast<MainMenuBar*>(GetMenuBar())) {
        bar->UpdateThemeMenuChecks();
    }
}

// T-120：把当前主题应用到主窗口、AUI 外壳、全部 pane 与状态栏（SPEC THE-030 的刷新范围）
void MainFrame::ApplyTheme()
{
    const UiTheme::Colours& colours = UiTheme::Palette();

    SetBackgroundColour(colours.bgWindow);
    if (m_layoutControls) m_layoutControls->SetBackgroundColour(colours.surfaceOnWindow);

    // AUI pane 背景：外壳类用 surfaceOnWindow，工具面板类用 bgPanel（THE-022 同基准原则）
    const struct
    {
        const char* pane;
        const wxColour* colour;
    } paneColours[] = {
        { "topBar", &colours.surfaceOnWindow },
        { "sideNav", &colours.surfaceOnWindow },
        { "left_sidebar", &colours.bgPanel },
        { "right_sidebar", &colours.bgPanel },
        { "bottom_tabs", &colours.bgPanel },
        // T-719 / V9 修复：**第 6 个 pane（center_area）原先不在表内** —— 主题刷新根本不覆盖它，
        // 实测其底色停留在原生默认 #F0F0F0（哨兵存活）。按 THE-022 的"外壳类用 surfaceOnWindow"补上。
        { "center_area", &colours.bgWindow },
    };
    for (const auto& entry : paneColours) {
        wxAuiPaneInfo& pane = m_auiMgr.GetPane(wxString::FromUTF8(entry.pane));
        if (pane.IsOk() && pane.window != nullptr) {
            pane.window->SetBackgroundColour(*entry.colour);
            pane.window->Refresh();
        }
    }

    if (GetStatusBar() != nullptr) {
        GetStatusBar()->SetBackgroundColour(wxColour(255, 255, 255));
        GetStatusBar()->Refresh();
    }

    // AUI 外壳（caption / sash / 边框）：类型安全获取，避免替换 Art 后的错误强转（GAP-E2）
    if (auto* art = dynamic_cast<UiDockArt*>(m_auiMgr.GetArtProvider())) {
        art->ApplyThemeColours();
        art->UpdateMetrics(this);
    }

    // 三个 wxAuiNotebook 的页签外观（T-130；THE-031）。
    // 首次安装 UiTabArt，之后只做主题重取色（provider 所有权归笔记本，THE-032）。
    auto paneContent = [](wxWindow* pane) -> wxWindow* {
        if (auto* host = dynamic_cast<UiRegionHost*>(pane)) {
            return host->Content();
        }
        return pane;
    };
    auto applyTabArt = [](wxAuiNotebook* book) {
        if (book == nullptr) {
            return;
        }
        if (auto* tabArt = dynamic_cast<UiTabArt*>(book->GetArtProvider())) {
            tabArt->ApplyTheme();
        } else {
            book->SetArtProvider(new UiTabArt());
        }
        book->Refresh();
    };
    applyTabArt(dynamic_cast<wxAuiNotebook*>(m_canvas));  // 画布多标签
    applyTabArt(dynamic_cast<wxAuiNotebook*>(paneContent(m_auiMgr.GetPane("right_sidebar").window)));
    applyTabArt(m_bottomNotebook);
    applyTabArt(m_designBoardTabs);

    // ---------------------------------------------------------------------
    // T-140 / THE-030 缺口修复：**已注册面板的刷新遍历**（T-719 夹具实测 reached=0/8）
    //
    // 原先本函数只覆盖 pane 背景 + 状态栏 + DockArt + 两个 TabArt + 两个 ToolBarArt，
    // 而三个笔记本的**页面**（Right 3 / Bottom 2 / Left 3 = 8 页）不在遍历内。
    //   · 在**绘制期取色**的 token 化控件：这里递归 `Refresh(false)` 即会按新调色板重绘；
    //   · 在**构造期一次性 Set*Colour** 的面板：由它们各自的 `UiTheme::Subscribe` 负责重施
    //     （见 `_evidence/T140-panel-refresh-map.md`）。
    // `Refresh(false)` 只标脏、不立即重绘，由事件循环合并 → 不会引入 PERF-003 的重绘自激。
    // ---------------------------------------------------------------------
    auto refreshSubtree = [](wxWindow* root) {
        if (root == nullptr) {
            return;
        }
        std::vector<wxWindow*> stack{ root };
        while (!stack.empty()) {
            wxWindow* current = stack.back();
            stack.pop_back();
            if (current == nullptr) {
                continue;
            }
            current->Refresh(false);
            for (wxWindow* child : current->GetChildren()) {
                stack.push_back(child);
            }
        }
    };
    refreshSubtree(m_canvas);                                    // 画布页（中心区）
    refreshSubtree(m_auiMgr.GetPane("left_sidebar").window);     // 主侧栏三页
    refreshSubtree(m_auiMgr.GetPane("right_sidebar").window);    // 辅助侧栏三页
    refreshSubtree(m_bottomNotebook);                            // 底部两页

    // 有公开"重施主题"入口的面板直接调用（其余面板走各自订阅）
    if (m_terminalCtrl != nullptr) {
        m_terminalCtrl->ReapplyStyle();   // termBg + 等宽字体 + 语义样式表
    }
    if (m_verilogEditor != nullptr) {
        m_verilogEditor->SetVerilogStyle();  // 等宽 P13 + 语法色（只写样式，不动文档）
    }

    // ---------------------------------------------------------------------
    // T-140 夹具 F-140-03 修复：**跨档 token 重映射**。
    // 大量**原生控件**的前景色是构造期一次性写入的（`SetForegroundColour(Palette().textN)`），
    // 主题切换后不会更新 → 深色档实测主壳仅 53/134 个文字为深档色，其余 81 处仍是浅档
    // `#565A66`/`#1D1D1F` 画在 `#0A0B0E` 上（几乎不可读）。
    // 这里对**整棵窗口树**（含四个容器的子树）做一次方向无关的重映射：把"仍等于另一档
    // token 值"的前景/背景改成当前档的同名 token。它幂等、开销只在主题切换时发生。
    // ---------------------------------------------------------------------
    const unsigned remapped = UiTheme::RemapStaleTokenColours(this);
    if (remapped > 0) {
        // 便于事后核对（不写状态栏，避免覆盖用户可见信息）
        wxLogTrace(wxTRACE_Messages, "ApplyTheme: remapped %u stale token controls", remapped);
    }

    // ---------------------------------------------------------------------
    // T-719 v2 / THE-030：**页面容器自身**也必须按档设底色。
    //
    // 实测缺口（V9 夹具 v2 的 5 项失败）：这些"页面容器"只设置了**内部子控件**的颜色，
    // 自己从未 `SetBackgroundColour`，于是停在系统默认色：
    //   · 左栏三页（Project Manager / SigFlow Tree / Component Library）= 系统 `COLOR_BTNFACE` `#F0F0F0`
    //   · 底部 Waveform 页（TraceViewPanel）同样 `#F0F0F0`
    //   · 右栏 DeepSeek Assistant 页被**插件硬编码** `#F5F5F5`（Plugin_DeepSeek/Plug_DeepSeek.cpp:926）
    // → 深色档下出现"深壳浅面板"。
    // 由**宿主**统一给每一页设当档面板底是唯一能覆盖插件页的做法；页面内部子控件仍由各自逻辑负责。
    // ---------------------------------------------------------------------
    auto applyPageBackgrounds = [&colours](wxWindow* container) {
        if (container == nullptr) {
            return;
        }
        if (auto* book = dynamic_cast<wxAuiNotebook*>(container)) {
            for (size_t i = 0; i < book->GetPageCount(); ++i) {
                if (wxWindow* page = book->GetPage(i)) {
                    page->SetBackgroundColour(wxColour(255, 255, 255));  // 纯白（用户要求：右/左栏去掉灰底）
                }
            }
            return;
        }
        // 非笔记本容器（左侧栏是 wxSimplebook）：直接给其页面子窗设底
        for (wxWindow* child : container->GetChildren()) {
            child->SetBackgroundColour(wxColour(255, 255, 255));  // 纯白
        }
    };
    applyPageBackgrounds(paneContent(m_auiMgr.GetPane("left_sidebar").window));
    applyPageBackgrounds(paneContent(m_auiMgr.GetPane("right_sidebar").window));
    applyPageBackgrounds(m_bottomNotebook);

    // 两个工具栏的 chip 外观（T-230；GAP-C3：活动栏与顶部工具栏共用一套 Art）
    auto applyToolArt = [](wxAuiToolBar* bar) {
        if (bar == nullptr) {
            return;
        }
        if (auto* toolArt = dynamic_cast<UiToolBarArt*>(bar->GetArtProvider())) {
            toolArt->ApplyTheme();
        } else {
            bar->SetArtProvider(new UiToolBarArt());
        }
        bar->Refresh();
    };
    applyToolArt(dynamic_cast<wxAuiToolBar*>(paneContent(m_auiMgr.GetPane("sideNav").window)));
    applyToolArt(dynamic_cast<wxAuiToolBar*>(m_auiMgr.GetPane("topBar").window));

    m_auiMgr.Update();
    Layout();
    Refresh();
}

// T-510：六栏显隐引擎（SPEC LAY-020…LAY-024 / KEY-002 / INT-020）
// 说明：AUI pane 的显隐由 wxAuiManager 负责；菜单栏与状态栏是 wxFrame 自带的子窗口。
//       本组方法与 Window › Panels 菜单项（带 `\t` 加速键）共用同一入口，因此菜单与快捷键语义一致。
void MainFrame::SetPaneVisible(const char* paneName, bool visible)
{
    wxAuiPaneInfo& pane = m_auiMgr.GetPane(wxString::FromUTF8(paneName));
    if (pane.IsOk()) {
        pane.Show(visible);
    }
}

// T-720 / F-720-01：菜单栏显隐（平台配对实现，PLT-011）。
//
// ⚠️ Windows 上 `wxMenuBar::Show()` 是**空操作**：菜单栏没有窗口句柄（`Create()` 只建 HMENU），
//    而 `wxWindowMSW::Show()` 在 `GetHwnd() == NULL` 时跳过 `ShowWindow`
//    （3rd/wxWidgets-src/src/msw/window.cpp:651-658）。实测后果：`Ctrl+Shift+M` 后
//    `IsShown()==false` 成立，但截图与基线**整图 0 差异**（T-720 夹具 F-720-01，菜单条带 0/77460 px）。
//    ⇒ Windows 必须直接调用 Win32 的 `SetMenu`/`DrawMenuBar`；其它平台原生 `Show()` 即可。
void MainFrame::ApplyMenuBarVisibility(bool visible)
{
#ifdef __WXMSW__
    // 方案 B：菜单条是自绘 pane（"menuBar"），显隐 = 显示/隐藏这个 pane。
    // 原生 wxMenuBar 对象始终保留（GetMenuBar() 可用、菜单项事件/勾选/重建都不变），
    // 但从构造期起就**永不**挂到非客户区，所以这里不再需要动 Win32 的 SetMenu。
    if (wxMenuBar* bar = GetMenuBar()) {
        bar->Show(visible);  // 维持 IsShown() 与 m_layoutState.menubar 一致（ApplyLayoutVisibility 依赖）
    }
    if (m_menuBarPanel != nullptr) {
        m_auiMgr.GetPane("menuBar").Show(visible);
        m_auiMgr.Update();
    }
#else
    // 非 Windows：仍是原生菜单条，保持原行为。
    wxMenuBar* bar = GetMenuBar();
    if (bar == nullptr) {
        return;
    }
    bar->Show(visible);
#endif
}

#ifdef __WXMSW__
void MainFrame::DetachNativeMenuBar()
{
    if (HWND hwnd = static_cast<HWND>(GetHandle())) {
        ::SetMenu(hwnd, nullptr);
        ::DrawMenuBar(hwnd);
        // 仅 SetMenu/DrawMenuBar 不足以让非客户区重排 —— 必须 SWP_FRAMECHANGED 触发
        // WM_NCCALCSIZE，客户区才会按"无菜单条"重新计算并重绘（T-720 探针实证）。
        ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}
#endif

namespace {

// 把菜单标签里 "\t…" 的加速键文本（"Ctrl+Shift+W" / "F6" / "Del"）解析成键码。
bool FindKeyCode(const wxString& token, int& keyCode)
{
    if (token.length() == 1) {
        const wxChar c = wxToupper(token[0]);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) { keyCode = c; return true; }
    }
    const wxString up = token.Upper();
    if (up.length() >= 2 && up[0] == 'F') {
        long n = 0;
        if (up.Mid(1).ToLong(&n) && n >= 1 && n <= 24) {
            keyCode = WXK_F1 + static_cast<int>(n) - 1;
            return true;
        }
    }
    static const std::map<wxString, int> named = {
        { "DEL", WXK_DELETE }, { "DELETE", WXK_DELETE }, { "INS", WXK_INSERT },
        { "INSERT", WXK_INSERT }, { "HOME", WXK_HOME }, { "END", WXK_END },
        { "PGUP", WXK_PAGEUP }, { "PGDN", WXK_PAGEDOWN }, { "ENTER", WXK_RETURN },
        { "RETURN", WXK_RETURN }, { "ESC", WXK_ESCAPE }, { "SPACE", WXK_SPACE },
        { "TAB", WXK_TAB }, { "BACK", WXK_BACK }, { "LEFT", WXK_LEFT },
        { "RIGHT", WXK_RIGHT }, { "UP", WXK_UP }, { "DOWN", WXK_DOWN },
        { "PLUS", '+' }, { "MINUS", '-' },
    };
    const auto it = named.find(up);
    if (it != named.end()) { keyCode = it->second; return true; }
    return false;
}

// 递归（含子菜单）收集所有带加速键文本的菜单项，供 wxAcceleratorTable 使用。
// 原生菜单条被摘除后，这些键必须由加速表补回来（红线：快捷键语义全保留）。
void CollectAccelerators(wxMenu* menu, std::vector<wxAcceleratorEntry>& out)
{
    if (menu == nullptr) return;
    for (wxMenuItem* item : menu->GetMenuItems()) {
        if (item == nullptr || item->IsSeparator()) continue;
        if (wxMenu* sub = item->GetSubMenu()) { CollectAccelerators(sub, out); continue; }
        if (item->GetId() == wxID_ANY) continue;

        const wxString label = item->GetItemLabel();  // 形如 "&Save\tCtrl+S"
        const int tab = label.Find('\t');
        if (tab == wxNOT_FOUND) continue;

        int flags = 0;
        wxString keys;
        wxString token;
        const wxString spec = label.Mid(tab + 1);
        for (size_t i = 0; i <= spec.length(); ++i) {
            if (i == spec.length() || spec[i] == '+') {
                if (!token.IsEmpty()) {
                    const wxString up = token.Upper();
                    if (up == "CTRL" || up == "CONTROL")      flags |= wxACCEL_CTRL;
                    else if (up == "ALT")                     flags |= wxACCEL_ALT;
                    else if (up == "SHIFT")                   flags |= wxACCEL_SHIFT;
                    else                                      keys = token;
                }
                token.clear();
            } else {
                token += spec[i];
            }
        }
        if (keys.IsEmpty()) continue;
        int code = 0;
        if (!FindKeyCode(keys, code)) continue;
        out.emplace_back(flags, code, item->GetId());
    }
}

}  // namespace

void MainFrame::InstallMenuAccelerators()
{
    std::vector<wxAcceleratorEntry> entries;
    if (wxMenuBar* bar = GetMenuBar()) {
        for (size_t i = 0; i < bar->GetMenuCount(); ++i) {
            CollectAccelerators(bar->GetMenu(i), entries);
        }
    }
    if (entries.empty()) return;
    m_menuAccel = wxAcceleratorTable(static_cast<int>(entries.size()), entries.data());
    SetAcceleratorTable(m_menuAccel);
    MyLog("MainFrame: menu accelerators installed = %d\n", static_cast<int>(entries.size()));
}

bool MainFrame::HandleMenuBarKeyboard(wxKeyEvent& event)
{
#ifdef __WXMSW__
    if (m_menuBarPanel == nullptr || !m_layoutState.menubar) return false;
    if (event.GetKeyCode() == WXK_F10 && !event.AltDown()) {
        m_menuBarPanel->FocusFromKeyboard();
        return true;
    }
    if (event.AltDown() && !event.ControlDown()) {
        const int code = event.GetKeyCode();
        if ((code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z')) {
            return m_menuBarPanel->ActivateMnemonic(static_cast<wxChar>(code));
        }
    }
#endif
    return false;
}

// T-730：显式浮动/收回（Window 菜单入口）——不依赖 caption 拖拽
void MainFrame::TogglePaneFloating(const char* paneName)
{
    wxAuiPaneInfo& pane = m_auiMgr.GetPane(wxString::FromUTF8(paneName));
    if (!pane.IsOk()) {
        return;
    }
    if (pane.IsFloating()) {
        pane.Dock();
        SetStatusText(wxString::Format(wxS("%s docked"), wxString::FromUTF8(paneName)), 0);
    } else {
        // 浮动窗给一个不遮住主体的初始位置/尺寸
        const wxRect client = GetClientRect();
        const int w = FromDIP(560);
        const int h = FromDIP(520);
        pane.Float()
            .FloatingPosition(wxPoint(client.x + FromDIP(80), client.y + FromDIP(120)))
            .FloatingSize(w, h);
        SetStatusText(wxString::Format(wxS("%s floated (drag its title bar anywhere)"),
                                       wxString::FromUTF8(paneName)),
                      0);
    }
    m_auiMgr.Update();
}

void MainFrame::SyncPanelMenuChecks()
{
    if (auto* bar = dynamic_cast<MainMenuBar*>(GetMenuBar())) {
        bar->UpdatePanelMenuChecks();
    }
    const UiTheme::Visibility targets[] = {UiTheme::Visibility::Left,UiTheme::Visibility::Bottom,UiTheme::Visibility::Right};
    for(int i=0;i<3;++i) if(m_layoutButtons[i]) m_layoutButtons[i]->SetSelected(UiTheme::GetVisibility(m_layoutState,targets[i]));
    if(m_layoutPicker) m_layoutPicker->Synchronize();
}

void MainFrame::ShowLayoutPicker()
{
    if(m_layoutPicker && m_layoutPicker->IsShown()) {m_layoutPicker->Dismiss();return;}
    if(!m_layoutPicker) {
        m_layoutPicker=new UiLayoutPicker(this,[this]() -> const UiTheme::LayoutState& {return m_layoutState;},
            [this](LayoutAction action,int value) {
                switch(action) {
                    case LayoutAction::Preset:ApplyLayoutPreset(UiTheme::PresetIds()[value]);break;
                    case LayoutAction::Visibility:TogglePanelVisibility(static_cast<UiTheme::Visibility>(value));break;
                    case LayoutAction::Side:SetPrimarySide(static_cast<UiTheme::Side>(value));break;
                    case LayoutAction::Balance:SetPanelAlignment(static_cast<UiTheme::Balance>(value));break;
                    case LayoutAction::Position:SetPanelPosition(static_cast<UiTheme::PanelPos>(value));break;
                }
            });
    }
    const wxPoint anchor=m_layoutControls->ClientToScreen(wxPoint(m_layoutControls->GetClientSize().x,m_layoutControls->GetClientSize().y+FromDIP(8)));
    m_layoutPicker->OpenAt(anchor);
}

void MainFrame::OnLayoutKey(wxKeyEvent& event)
{
    wxWindow* focus=wxWindow::FindFocus();
    if(!focus || wxGetTopLevelParent(focus)!=this || !event.ControlDown() || event.MetaDown()) {event.Skip();return;}
    const int key=event.GetKeyCode();
    UiTheme::Visibility which;
    if(key=='B' && !event.ShiftDown()) which=event.AltDown()?UiTheme::Visibility::Right:UiTheme::Visibility::Left;
    else if(key=='J' && !event.ShiftDown() && !event.AltDown()) which=UiTheme::Visibility::Bottom;
    else if(key=='M' && event.ShiftDown() && !event.AltDown()) which=UiTheme::Visibility::Menubar;
    else if(key=='A' && event.ShiftDown() && !event.AltDown()) which=UiTheme::Visibility::Rail;
    else {event.Skip();return;}
    if(!event.IsAutoRepeat()) TogglePanelVisibility(which);
}

// T-620 / KEY-007 / A11Y-001…A11Y-003 / KEY-009 / INT-019
//
// CHAR_HOOK 在 MSW 上由全局键盘钩子送到顶层窗口（src/msw/window.cpp:7211-7231），
// 早于窗口预处理与派发，因此这里既能记录「输入来自键盘」，又能在不新增原生子类的前提下
// 拿到工具栏里的方向键（方向键在预处理阶段就会被对话框导航吃掉）。
//
// 硬约束（不得违反）：
//   * 本处理器只 **记录**（UiFocusTrace::NoteKeyboard）、**路由**（工具栏方向键/Space）
//     与 **Tab 显式走位**（见 AdvanceKeyboardFocus）；其余按键一律 event.Skip()；
//     Tab / Shift+Tab 只会被「移动焦点」消费，Ctrl+Tab / Alt+Tab / Esc 永不消费
//     （KEY-007 不得出现 Tab 陷阱、INT-019）；
//   * 焦点在编辑器 / 输入框时不做任何消费，空格、Tab、Esc 语义保持在其内部（KEY-009）。
void MainFrame::OnKeyboardCharHook(wxKeyEvent& event)
{
    UiFocusTrace::NoteKeyboard();
    if (!event.ControlDown() && !event.AltDown() && !event.MetaDown()) {
        if (m_topBarKeyboard != nullptr && m_topBarKeyboard->HandleKey(event)) return;  // 已消费
        if (m_railKeyboard != nullptr && m_railKeyboard->HandleKey(event)) return;      // 已消费
        if (event.GetKeyCode() == WXK_TAB && AdvanceKeyboardFocus(event.ShiftDown())) return;
    }
    event.Skip();
}

namespace {

// 该控件是否「自己要 Tab」——绝不能把它的 Tab 抢走（KEY-009 / 编辑器按键语义不可改）。
// MSW 上直接问平台（WM_GETDLGCODE）而不是猜类名：Scintilla（代码编辑器）会返回
// DLGC_WANTALLKEYS，多行输入框返回 DLGC_WANTTAB，因此它们的 Tab 语义原样保留。
bool WindowWantsTabKey(wxWindow* window)
{
    if (window == nullptr) return false;
    wxWindow* native = window->GetMainWindowOfCompositeControl();
    if (native == nullptr) native = window;
#ifdef __WXMSW__
    if (native->GetHandle() != nullptr) {
        const LONG code = ::SendMessage(static_cast<HWND>(native->GetHandle()), WM_GETDLGCODE, 0, 0);
        if ((code & (DLGC_WANTTAB | DLGC_WANTALLKEYS)) != 0) return true;
    }
#endif
    // 非 MSW 回退：按类型判断（代码编辑器与显式声明 Tab 处理的文本输入）。
    if (wxDynamicCast(native, wxStyledTextCtrl) != nullptr) return true;
#ifndef __WXMSW__
    // ⚠️ V10 / D1 修复（blocker）：**样式位回退只允许在非 MSW 使用**。
    //    MSW 上 `wxTE_PROCESS_TAB == 0x40 == wxAUI_TB_HORZ_LAYOUT (1 << 6)`（wx/aui/auibar.h:38），
    //    而顶栏带 `wxAUI_TB_HORZ_TEXT`（= TEXT | HORZ_LAYOUT）→ 会被误判成"自己要 Tab"，
    //    使 Tab 从链首（工具栏）就停住不前进（V10 夹具实测 `topBar style=0x2001d1`、
    //    `CHAINPAIR 0 topBar --Tab--> topBar consumed=0`）。MSW 的正确判据是上面的 `WM_GETDLGCODE`。
    if ((native->GetWindowStyleFlag() & wxTE_PROCESS_TAB) != 0) return true;
#endif
    return false;
}

// 按**当前子窗顺序**（＝各层 MoveAfterInTabOrder 设定后的视觉顺序）收集可键盘聚焦的链。
// 纯容器（有子窗但当前没有可聚焦子控件）不作为站点本身，避免出现「停在面板上」的空站；
// 例外：带逐项键盘焦点的工具栏（UiToolBarKeyboard）自身也是一站，因为它的 tool item
// 是自绘的，只有工具栏自己持有焦点时才能用方向键/Space 操作（A11Y-002）。
void CollectTabStops(wxWindow* window, std::vector<wxWindow*>& stops)
{
    for (wxWindow* child : window->GetChildren()) {
        if (child == nullptr || !child->IsShownOnScreen()) continue;
        if (child->IsTopLevel()) continue;  // 独立子窗口有自己的焦点链（与 wx 容器遍历一致）
        if (!child->AcceptsFocusFromKeyboard()) continue;
        std::vector<wxWindow*> nested;
        CollectTabStops(child, nested);
        if (!nested.empty()) {
            if (UiToolBarKeyboard::IsKeyboardToolBar(child)) stops.push_back(child);
            stops.insert(stops.end(), nested.begin(), nested.end());
        } else if (child->GetChildren().IsEmpty()) {
            stops.push_back(child);
        }
    }
}

}  // namespace

// T-620 / KEY-007 / A11Y-003：显式 Tab 走位（「等效手段」）
//
// 为什么必须显式做：MSW 上 wx 的 Tab 遍历由 wxNavigationEnabled 容器提供
// （src/common/containr.cpp:HandleOnNavigationKey），走到本帧时没有任何容器能接管，
// 于是会**在同一个面板内回绕**——单独靠 MoveAfterInTabOrder 无法让 Tab 跨 pane 前进。
// 这里用同一份子窗顺序（SetupTabOrder() 建立）铺平成一条链，Tab/Shift+Tab 线性前进并回绕，
// 因此既实现了「Tab 顺序＝视觉顺序」，也保证不会出现死角。
//
// 返回 true 表示已消费 Tab 并移动了焦点；返回 false 时调用方 event.Skip()，行为与原来一致。
bool MainFrame::AdvanceKeyboardFocus(bool backward)
{
    wxWindow* focus = wxWindow::FindFocus();
    if (focus == nullptr) return false;
    if (wxGetTopLevelParent(focus) != this) return false;  // 焦点在子窗口/浮层：不进主窗链
    if (WindowWantsTabKey(focus)) return false;            // 编辑器等自己要 Tab：原样放行

    std::vector<wxWindow*> stops;
    CollectTabStops(this, stops);
    if (stops.size() < 2) return false;

    // 当前焦点可能落在某个条目内部（例如笔记本里的页），按祖先关系定位。
    size_t position = stops.size();
    for (size_t i = 0; i < stops.size(); ++i) {
        if (stops[i] == focus || stops[i]->IsDescendant(focus)) { position = i; break; }
    }
    if (position == stops.size()) position = backward ? 0 : stops.size() - 1;  // 找不到就从头/尾接入
    const size_t next = backward ? (position + stops.size() - 1) % stops.size()
                                 : (position + 1) % stops.size();
    stops[next]->SetFocusFromKbd();
    return true;
}


// T-620 / KEY-007 / A11Y-003：Tab 顺序 = 视觉顺序
//   菜单（MSW 上原生菜单栏不参与焦点链，F10/Alt 走系统路径）
//   → 工具栏 topBar → 活动栏 sideNav → 主侧栏 left_sidebar → 中区（画布 → 编辑器）
//   → 辅助侧栏 right_sidebar → 底部面板 bottom_tabs → 状态栏
// 只用 MoveAfterInTabOrder 重排同级 wxWindowList 顺序：wx 自己的 Tab 遍历按该顺序取
// 下一个「可接受焦点」的窗口（src/common/containr.cpp:329-352 与 538-560），
// 因此不改变任何几何、显隐或 AUI pane 状态。
void MainFrame::SetupTabOrder()
{
    // 视觉顺序：主侧栏在左时它在中区之前；主侧栏移到右侧时它在中区之后（LAY-028 的同一形态）。
    const bool primaryRight = m_layoutState.side == UiTheme::Side::Right;
    wxWindow* chain[6] = {};
    chain[0] = m_tabOrder[0];  // 工具栏
    chain[1] = m_tabOrder[1];  // 活动栏
    chain[2] = primaryRight ? m_tabOrder[3] : m_tabOrder[2];
    chain[3] = primaryRight ? m_tabOrder[2] : m_tabOrder[3];
    chain[4] = m_tabOrder[4];  // 辅助侧栏
    chain[5] = m_tabOrder[5];  // 底部面板

    wxWindow* previous = nullptr;
    for (wxWindow* window : chain) {
        if (window == nullptr) continue;
        if (window->GetParent() != this) continue;  // 浮动 pane 不是同级；跳过以免触发 wx 断言
        if (previous != nullptr) window->MoveAfterInTabOrder(previous);
        previous = window;
    }
    if (wxStatusBar* bar = GetStatusBar(); bar != nullptr && previous != nullptr && bar->GetParent() == this) {
        bar->MoveAfterInTabOrder(previous);
    }
    // 中区：画布在编辑器之前（视觉顺序 画布→编辑器）。两者同为中区分栏的子窗。
    if (m_canvas != nullptr && m_editorChrome != nullptr &&
        m_canvas->GetParent() != nullptr && m_canvas->GetParent() == m_editorChrome->GetParent()) {
        m_editorChrome->MoveAfterInTabOrder(m_canvas);
    }
}

// T-620 / KEY-008：侧栏宽度键盘步进（每次 12 DIP）
//
// ⚠️ 与 T-520 owner 的边界约定（收到父 agent 补充约束后调整）：本函数**不写** dock 的
//    BestSize/MinSize/MaxSize/DockFixed，也不改 ApplyResponsiveLayout()。
//    原因（已核实 wx 3.2.9 src/aui/framemanager.cpp:2196）：`dock.size` 只在
//    `dock.size == 0`（新建 dock）时按 pane 的 best_size 重算，普通可拖拽 dock 对
//    `BestSize()+Update()` 永不重算 —— 键盘步进直接写 BestSize 既越界又无效。
//
// 因此本函数只做三件事（都不碰 dock 几何）：
//   1) 只读当前真实宽度，用 pane 自身 MinSize/MaxSize（窄屏 clamp 后的真实值）算出目标宽度；
//   2) 写回 LAY-020 的单一状态源 `m_layoutState.leftWidth/rightWidth`（DIP，
//      LAY-006 210–460 / DEC-04 210–520 范围内），供持久化（LAY-031）与
//      T-520 的 ClampDockWidths() 消费；
//   3) 状态栏反馈（INT-020）。
// dock 尺寸的实际重算由 T-520 的 dock-recalc 路径统一负责（DockFixed 临时切换那套）；
// 该路径落地后，只要在状态写入后请求一次应用，←/→ 步进即视觉生效。
// 详见 docs/GUI-CHUGAO/_evidence/T620-keyboard-a11y-map.md §4 与 §7-9。
void MainFrame::StepPrimarySideBarWidth(int step)
{
    if (step == 0) return;
    wxAuiPaneInfo& primary = m_auiMgr.GetPane("left_sidebar");
    wxAuiPaneInfo& auxiliary = m_auiMgr.GetPane("right_sidebar");
    const bool usePrimary = primary.IsOk() && primary.window != nullptr && primary.IsShown();
    wxAuiPaneInfo& pane = usePrimary ? primary : auxiliary;
    if (pane.IsOk() == false || pane.window == nullptr || !pane.IsShown()) return;

    const bool onRight = usePrimary ? (m_layoutState.side == UiTheme::Side::Right)
                                    : true;  // 辅助侧栏固定在右侧（LAY-028）
    const int fallbackMin = usePrimary ? UiTheme::Skeleton::LeftMinW : UiTheme::Skeleton::RightMinW;
    const int fallbackMax = usePrimary ? UiTheme::Skeleton::LeftMaxW : UiTheme::Skeleton::RightMaxW;
    const int minDip = pane.min_size.x > 0 ? ToDIP(pane.min_size.x) : fallbackMin;
    const int maxDip = pane.max_size.x > 0 ? ToDIP(pane.max_size.x) : fallbackMax;

    const int deltaDip = 12;  // KEY-008：每次 12 DIP
    const int current = ToDIP(pane.window->GetSize().x);  // 只读：以用户看到的宽度为基准
    const int grow = onRight ? (step < 0 ? 1 : -1) : (step > 0 ? 1 : -1);
    const int next = std::clamp(current + grow * deltaDip, minDip, std::max(minDip, maxDip));
    if (next == current) return;  // 已到边界：不做无意义更新

    if (usePrimary) {
        m_layoutState.leftWidth = next;
    } else {
        m_layoutState.rightWidth = next;
    }
    m_layoutState.ClampToValidRanges();  // 不写出规范外的值（LAY-006 / DEC-04）

    SetStatusText(wxString::Format(wxS("%s: %d DIP"),
                                   usePrimary ? wxS("Primary side bar") : wxS("Side Panel"),
                                   usePrimary ? m_layoutState.leftWidth : m_layoutState.rightWidth),
                  0);

    // T-520 接线（KEY-008 侧栏宽度"视觉生效"）：状态已写入 LAY-020 单一状态源，这里请求一次 dock 重算。
    // 复用 ApplyResponsiveLayout()：把上次宽度置 -1 以跳过它的防重入早退，它会按当前断点从
    // m_layoutState 重算 dock 宽度（宽屏＝用户新宽度；窄屏仍以 LAY-019 的 clamp 为准）。
    // 说明：不直接写 dock 几何 —— wxAuiManager 只在 dock.size==0 时按 best_size 重算
    // （framemanager.cpp:2196），普通可拖拽 dock 直接 BestSize 是空操作（T-520 缺陷 A）。
    m_lastResponsiveWidthDip = -1;
    ApplyResponsiveLayout();
}

void MainFrame::SetPrimarySide(UiTheme::Side side)
{
    m_layoutState.side=side; ApplyLayoutGeometry(); SyncPanelMenuChecks();
    SetStatusText(side==UiTheme::Side::Right?"Primary side bar: Right":"Primary side bar: Left",0);
}

void MainFrame::SetPanelAlignment(UiTheme::Balance balance)
{
    m_layoutState.bal=balance; ApplyLayoutGeometry(); SyncPanelMenuChecks();
    const char* labels[]={"Left","Right","Center","Justify"};
    SetStatusText(wxString("Panel alignment: ")+labels[static_cast<int>(balance)],0);
}

void MainFrame::SetPanelPosition(UiTheme::PanelPos position)
{
    m_layoutState.pos=position; ApplyLayoutGeometry(); SyncPanelMenuChecks();
    SetStatusText(position==UiTheme::PanelPos::Top?"Panel position: Top":"Panel position: Bottom",0);
}

void MainFrame::ApplyLayoutGeometry()
{
    // ⚠️ PERF-005 性能闸门：本函数每次都做一次全量 AUI 重排（`Update()+Layout()`）并重排 Tab 顺序，
    //    而**纯显隐变化不改几何** —— 一个布局预设若只切显隐，多出的这次重排会把
    //    「≤150ms」预算顶爆（T-510 夹具实测：不改几何的预设 135ms，改显隐的 277–298ms ≈ 两次重排）。
    //    签名只含真正会改几何的三个量；`side` 必须在内，因为它同时决定 Tab 顺序（A11Y-003）。
    //    显隐变化不需要在此重排 Tab：T-620 的 Tab 链是每次按键时按 `IsShownOnScreen()` 动态收集的。
    const int geometrySignature = (static_cast<int>(m_layoutState.side) << 4) |
                                  (static_cast<int>(m_layoutState.pos) << 2) |
                                  static_cast<int>(m_layoutState.bal);
    if (geometrySignature == m_lastGeometrySignature) {
        return;  // 几何未变：省掉一次全量重排
    }
    m_lastGeometrySignature = geometrySignature;

    auto& primary=m_auiMgr.GetPane("left_sidebar");
    auto& secondary=m_auiMgr.GetPane("right_sidebar");
    const bool right=m_layoutState.side==UiTheme::Side::Right;
    if(primary.IsOk()) primary.Direction(right?wxAUI_DOCK_RIGHT:wxAUI_DOCK_LEFT).Layer(right?7:9).Position(0).Resizable(!right);
    // Both adjacent sashes disappear in right-primary mode (LAY-028).
    if(secondary.IsOk()) secondary.Right().Layer(8).Resizable(!right);
    auto& panel=m_auiMgr.GetPane("bottom_tabs");
    if(panel.IsOk()) panel.Direction(m_layoutState.pos==UiTheme::PanelPos::Top?wxAUI_DOCK_TOP:wxAUI_DOCK_BOTTOM)
        .Layer(m_layoutState.pos==UiTheme::PanelPos::Top?7:8).Row(0).Position(0);
    if(m_bottomHost) m_bottomHost->SetBalance(m_layoutState.bal);
    m_auiMgr.Update(); Layout();
    // T-620 / A11Y-003：主侧栏左右切换后，Tab 顺序必须跟随视觉顺序重新排一次。
    SetupTabOrder();
}

void MainFrame::ShowComponentLibrary()
{
    SetPanelVisibility(UiTheme::Visibility::Left,true,false);
    wxCommandEvent event(wxEVT_TOOL,ID_TBOX);
    GetEventHandler()->ProcessEvent(event); // 沿用 rail 与 Simplebook 的既有联动。
    if (m_toolbox) m_toolbox->GetTree()->SetFocus();
}

void MainFrame::SetPanelVisibility(UiTheme::Visibility which, bool visible, bool announce)
{
    switch (which) {
        case UiTheme::Visibility::Menubar:
            ApplyMenuBarVisibility(visible);
            break;
        case UiTheme::Visibility::Rail:
            SetPaneVisible("sideNav", visible);
            break;
        case UiTheme::Visibility::Left:
            SetPaneVisible("left_sidebar", visible);
            break;
        case UiTheme::Visibility::Right:
            // T-520：窄屏自动隐藏期间，用户显式打开辅助侧栏即视为用户意图优先（LAY-019 让位于用户）
            if (visible && UiTheme::ShouldAutoHideRight(ToDIP(GetClientSize().x))) {
                m_rightNarrowOverride = true;
            }
            SetPaneVisible("right_sidebar", visible);
            break;
        case UiTheme::Visibility::Bottom:
            SetPaneVisible("bottom_tabs", visible);
            break;
        case UiTheme::Visibility::Statusbar:
            if (wxStatusBar* bar = GetStatusBar()) {
                bar->Show(visible);
            }
            break;
    }

    UiTheme::SetVisibility(m_layoutState, which, visible);

    m_auiMgr.Update();
    SendSizeEvent();  // 菜单栏 / 状态栏显隐后重排客户区，避免空洞（LAY-022）
    Layout();
    Refresh();

    if (announce) {
        // LAY-023：每次显隐都给状态栏反馈（语言遵循 SAFE-014：与既有状态文本一致用英文）
        SetStatusText(wxString(visible ? wxS("Shown: ") : wxS("Hidden: ")) +
                          UiTheme::VisibilityLabel(which),
                      0);
    }
    SyncPanelMenuChecks();
}

void MainFrame::TogglePanelVisibility(UiTheme::Visibility which)
{
    SetPanelVisibility(which, !UiTheme::GetVisibility(m_layoutState, which), true);
}

bool MainFrame::IsPanelVisible(UiTheme::Visibility which)
{
    return UiTheme::GetVisibility(m_layoutState, which);
}

// T-510：应用布局预设（LAY-025；由 Window › Layout Presets 调用）
void MainFrame::ApplyLayoutPreset(const wxString& presetId)
{
    if (!UiTheme::ApplyPreset(m_layoutState, presetId)) {
        return;  // 未知预设：不修改状态
    }

    // Apply all shape fields together; geometry, menu, toolbar and picker agree.
    ApplyLayoutVisibility();

    // DEC-06：本轮不做跨显示器拖出，'Chat 分离' 退化为"仅隐藏辅助侧边栏"（已在 T-510 记录）
    SetStatusText(wxString::Format(wxS("Layout preset: %s"), UiTheme::PresetLabelEn(presetId)), 0);

    if (auto* bar = dynamic_cast<MainMenuBar*>(GetMenuBar())) {
        bar->UpdatePanelMenuChecks();
    }
}

// T-250：立即保存布局（LAY-031；Window › Save Layout）
void MainFrame::SaveLayoutNow()
{
    SaveLayoutState();
}

// T-250：恢复默认布局（LAY-032；Window › Reset Layout）
// 严格按 SPEC：只重置布局（pane perspective / 六栏显隐 / 尺寸），
// **不重建业务对象、不清空 Job、不重启 Agent、不动项目状态**。
void MainFrame::ResetLayout()
{
    if (wxConfigBase* cfg = wxConfigBase::Get(false)) {
        UiTheme::LayoutStore::Clear(cfg, LayoutScope());  // 只删 Ui/Layout 子树（不触碰 MRU/主题）
    }

    m_layoutState = UiTheme::LayoutState::Defaults();

    // 回到本版本默认 perspective（构造期已捕获）
    if (!m_defaultPerspective.empty()) {
        m_auiMgr.LoadPerspective(m_defaultPerspective);
    }
    ApplyLayoutVisibility();

    SetStatusText(wxS("Layout reset to defaults"), 0);

    if (auto* bar = dynamic_cast<MainMenuBar*>(GetMenuBar())) {
        bar->UpdatePanelMenuChecks();
    }
}

void MainFrame::ApplyLayoutVisibility()
{
    // A saved AUI perspective contains capability flags as well as geometry.
    // Old pro layouts hid the sidebar captions, so LoadPerspective() can remove
    // the drag handle even after the constructor enables it. Restore current
    // pane capabilities without resetting the user's dock/floating geometry.
    for (const char* name : { "left_sidebar", "right_sidebar", "bottom_tabs" }) {
        wxAuiPaneInfo& pane = m_auiMgr.GetPane(name);
        if (pane.IsOk()) {
            pane.CaptionVisible(true).Floatable(true).Movable(true)
                .PinButton(true).MaximizeButton(true);
        }
    }
    // Batch presets/restores: set all shape fields before one AUI reflow. Six
    // individual SetPanelVisibility calls would redraw the entire frame six times.
    if(auto* bar=GetMenuBar(); bar && bar->IsShown()!=m_layoutState.menubar) ApplyMenuBarVisibility(m_layoutState.menubar);
    if(auto* bar=GetStatusBar(); bar && bar->IsShown()!=m_layoutState.statusbar) bar->Show(m_layoutState.statusbar);
    // 方案 B：menuBar 是新增 pane，而 wxAuiManager::LoadPerspective 会先隐藏所有 pane、
    // 只显示 perspective 里出现过的项 —— 旧存档里没有 "menuBar"，不在这里补一次就会永久消失。
    SetPaneVisible("menuBar", m_layoutState.menubar);
    SetPaneVisible("sideNav",m_layoutState.rail);
    SetPaneVisible("left_sidebar",m_layoutState.left);
    SetPaneVisible("right_sidebar",m_layoutState.right);
    SetPaneVisible("bottom_tabs",m_layoutState.bottom);
    ApplyLayoutGeometry();
    SendSizeEvent();
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    // Full-page Agent mode owns the content area: layout/menu restores must not
    // resurrect the docks underneath it. The saved state above stays untouched.
    if (m_agentPageActive) SetAgentPagePanesHidden(true);
#endif
    SyncPanelMenuChecks();
}

// T-520：窄屏断点与最小窗口（LAY-019 / PLT-006 / TEST-020 / A11Y-010）
//
// 设计依据：<1024 两 dock 宽度用 clamp（右栏 clamp(108,14vw,240)，app.html:1529-1530）；
//           <760 辅助侧边栏自动隐藏、工具栏走溢出滚动；全程不得出现横向滚动条。
// 关键约束：自动隐藏**不改写** m_layoutState.right（用户偏好必须保留），
//           回到宽屏即恢复；窄屏下用户显式打开则记为覆盖（m_rightNarrowOverride）。
void MainFrame::ApplyResponsiveLayout()
{
    const int widthDip = ToDIP(GetClientSize().x);
    const UiTheme::Breakpoint breakpoint = UiTheme::ForWidth(widthDip);

    // 回到宽屏：清除"窄屏下用户显式打开辅助侧栏"的覆盖，让自动隐藏规则重新生效
    if (breakpoint != UiTheme::Breakpoint::Narrow) {
        m_rightNarrowOverride = false;
    }

    const UiTheme::DockWidths widths = UiTheme::ClampDockWidths(widthDip, m_layoutState);
    const bool autoHidden = UiTheme::ShouldAutoHideRight(widthDip) && !m_rightNarrowOverride;

    // ⚠️ 性能闸门（修复 T-520 引入的回归）：本函数下半段的 dock 重算与内嵌控件探测每次都要
    //    多次 `m_auiMgr.Update()`（全量 AUI 重排）。若对每个像素/每个事件都重做，会把 T-510 的
    //    「预设应用 ≤150ms」预算顶爆（实测 4 个预设全部超时）。因此只在**会改变布局结果的量**
    //    发生变化时才继续；同断点、同 clamp 宽度、同自动隐藏结果且宽度未变时直接返回。
    const bool sameResult = (breakpoint == m_lastBreakpoint) &&
                            (widths.left == m_lastClampedLeft) &&
                            (widths.right == m_lastClampedRight) &&
                            (autoHidden == m_lastAutoHidden);
    if (sameResult && widthDip == m_lastResponsiveWidthDip) {
        return;  // 防重入 + 免做无谓的 AUI 重排
    }
    m_lastResponsiveWidthDip = widthDip;
    m_lastBreakpoint = breakpoint;
    m_lastClampedLeft = widths.left;
    m_lastClampedRight = widths.right;
    m_lastAutoHidden = autoHidden;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    // Full-page Agent mode has no docks to clamp; touching them here would both
    // re-show the right sidebar and re-dock floating panes behind the page.
    if (m_agentPageActive) {
        return;
    }
#endif

    // <760：辅助侧边栏自动隐藏（LAY-019）
    const bool wantRight =
        UiTheme::GetVisibility(m_layoutState, UiTheme::Visibility::Right) && !autoHidden;
    // ⚠️ 同上：右栏若已被用户拖成**浮动**，窄屏自动隐藏不得把它藏掉（否则"放出去就消失"）。
    {
        wxAuiPaneInfo& rightPane = m_auiMgr.GetPane("right_sidebar");
        const bool rightFloating = rightPane.IsOk() && rightPane.IsFloating();
        if (!rightFloating) {
            SetPaneVisible("right_sidebar", wantRight);
        }
    }

    // ⚠️ T-520 缺陷 A 修复（已定位到 wx 源码）：wxAuiManager 只在 `dock.size == 0` 时才按 pane 的
    //   `best_size` 重算 dock 尺寸（3rd/wxWidgets-src/src/aui/framemanager.cpp:2196），而普通可拖拽
    //   dock 一旦有尺寸就**永不重算** —— 所以「BestSize() + Update()」对已停靠 pane 是空操作
    //   （T-520 夹具探针实测：best=315px，before=423 after=423）。只有**固定 dock** 每次 Update 都会
    //   把 dock.size 归零重算（同文件 2125 行注释）。⇒ 采用「临时 DockFixed(true) → 按 best_size 重算
    //   → 立刻 DockFixed(false) 恢复用户可拖拽」。另：dock.min_size 来自 pane.min_size（2266-2296），
    //   窄屏必须把 Min/Max 收到 clamp 值，否则右栏 min 210 > clamp 108 会把宽度顶回去。
    const bool clampDocks = (breakpoint != UiTheme::Breakpoint::Wide);
    auto pinDockWidth = [this, clampDocks](const char* paneName, int targetDip, int minDip,
                                           int maxDip) {
        wxAuiPaneInfo& pane = m_auiMgr.GetPane(paneName);
        if (!pane.IsOk()) {
            return;
        }
        // ⚠️ 回归修复（用户报"右侧那块整体不能像 Terminal 那样到处放"）：
        //    本函数会在**窗口尺寸事件**里被调用，而下面的 `DockFixed(true)+BestSize+Update()`
        //    会把已经浮动的 pane **重新拉回停靠位** —— 于是"一拖就被拽回去"。
        //    只有左/右栏经过这里（底部 Console 不经过）⇒ 现象正好是"右栏放不动、底部能放"。
        //    用户一旦把它拖成浮动，就不再压制它；拖回停靠后本逻辑自动恢复。
        if (pane.IsFloating()) {
            return;
        }
        // ⚠️ wxAuiPaneInfo 的尺寸单位是**像素**，必须 FromDIP。
        //    T-520 夹具实测：漏掉 FromDIP 会把 210 DIP 当成 210px（=140 DIP），dock 反而变窄。
        pane.DockFixed(true)
            .MinSize(FromDIP(clampDocks ? targetDip : minDip), -1)
            .MaxSize(FromDIP(clampDocks ? targetDip : maxDip), -1)
            .BestSize(FromDIP(targetDip), -1);
        m_auiMgr.Update();
        // 恢复可拖拽；尺寸已按 best_size 落定，之后 Update 不再重置 dock.size
        pane.DockFixed(false);
    };
    pinDockWidth("left_sidebar", widths.left, UiTheme::Skeleton::LeftMinW,
                 UiTheme::Skeleton::LeftMaxW);
    pinDockWidth("right_sidebar", widths.right, UiTheme::Skeleton::RightMinW,
                 UiTheme::Skeleton::RightMaxW);

    // T-520 缺陷 B 修复：内嵌控件没有 chevron 停放能力，放不下时会被压成 0 宽（既画不出也点不到）。
    // 这里用**真实布局**判定：先显示 → 让 AUI 排 → 若宽度被压成 0 则隐藏该控件。
    // 顺序先布局簇（最宽）再 Synthesize，这样 1024 DIP 下主 CTA 仍能保住。
    // 隐藏后功能仍可达：Synthesize 在 FPGA 菜单（MainMenuBar.cpp:784），
    // 布局簇在 Window › Panels / Layout Presets / Layout…（KEY-011 / A11Y-006 不受影响）。
    // 内嵌控件的"放不下就隐藏"探测代价较高（每次 1–2 次全量 AUI 重排），因此在同断点内做
    // 8 DIP 量化、且断点变化时必探测 —— 避免逐像素重排拖慢交互（与上面的性能闸门同一考虑）。
    const bool probeEmbedded =
        (breakpoint != m_lastProbeBreakpoint) ||
        (widthDip - m_lastProbeWidthDip >= 8) || (m_lastProbeWidthDip - widthDip >= 8);
    if (probeEmbedded) {
        m_lastProbeBreakpoint = breakpoint;
        m_lastProbeWidthDip = widthDip;
    }
    if (probeEmbedded && m_layoutControls != nullptr) {
        m_layoutControls->Show();
        m_auiMgr.Update();
        // 判定用"是否窄于自身 best"而不是"是否 0 宽"：布局簇是带 sizer 的容器，
        // 宽度 >0 但小于 best 时其子控件仍会被挤到 0 宽（T-520 夹具在 1024 DIP 实测到 3 个）。
        if (m_layoutControls->IsShown() &&
            m_layoutControls->GetSize().x < m_layoutControls->GetBestSize().x) {
            m_layoutControls->Hide();
            m_auiMgr.Update();
        }
    }
    if (probeEmbedded && m_synthesizeCta != nullptr) {
        m_synthesizeCta->Show();
        m_auiMgr.Update();
        if (m_synthesizeCta->IsShown() &&
            m_synthesizeCta->GetSize().x < m_synthesizeCta->GetBestSize().x) {
            m_synthesizeCta->Hide();
            m_auiMgr.Update();
        }
    }
}

// T-340：把状态回报回调接到"当前画布页"，并刷新状态栏（SPEC CMP-070…CMP-073）
// 说明：画布页由 CanvasNoteBook 动态创建/切换，因此不能只在构造期接线一次；
//       这里在 PAGE_CHANGED / PAGE_CLOSED 以及构造末尾各调一次。
void MainFrame::SyncActiveCanvas()
{
    CanvasPanel* page = nullptr;
    if (m_canvas != nullptr) {
        page = dynamic_cast<CanvasPanel*>(m_canvas->GetCurrentPage());
    }
    if (page != m_activeCanvas) {
        m_activeCanvas = page;
        if (page != nullptr) {
            page->SetCursorReportCallback([this](const wxPoint& canvasPos) {
                m_lastCanvasCursor = canvasPos;
                UpdateCanvasStatus();
            });
            page->SetScaleReportCallback([this](float /*scale*/) { UpdateCanvasStatus(); });
        }
    }
    UpdateCanvasStatus();
}

// T-340：状态栏右区四个字段（CMP-070 结构 / CMP-072 联动 / CMP-073 版本必须动态取值）
void MainFrame::UpdateCanvasStatus()
{
    wxStatusBar* bar = GetStatusBar();
    if (bar == nullptr) {
        return;
    }

    // 字段 1：画布坐标（网格吸附后的值；无画布时显示 0,0）
    bar->SetStatusText(wxString::Format(wxS("x %d  y %d"), m_lastCanvasCursor.x,
                                        m_lastCanvasCursor.y),
                       1);

    // 字段 2：Grid（取画布实际步长，而非写死 20）
    const int grid = (m_activeCanvas != nullptr) ? m_activeCanvas->GetGrid() : 20;
    bar->SetStatusText(wxString::Format(wxS("Grid %d"), grid), 2);

    // 字段 3：Zoom（与画布缩放一致）
    const int zoomPercent = (m_activeCanvas != nullptr)
                                ? static_cast<int>(m_activeCanvas->GetScale() * 100.0f + 0.5f)
                                : 100;
    bar->SetStatusText(wxString::Format(wxS("Zoom %d%%"), zoomPercent), 3);

    // 字段 4：工具链版本（CMP-073：设计稿写的 "dev · gcc-16.2.0" 是**样例**，
    //         必须动态取实际值，否则会把 GCC 12.2.0 骗成 16.2.0 —— SPEC DES-022）
    bar->SetStatusText(wxString::Format(wxS("%s · gcc-%d.%d.%d"), EditionName(), __GNUC__,
                                        __GNUC_MINOR__, __GNUC_PATCHLEVEL__),
                       4);
}

// T-250：保存布局（退出前调用，必须发生在 m_auiMgr.UnInit() 之前）
// ===========================================================================
// T-660：DPI / 显示器 / 系统配色健壮性（SPEC PLT-009 / PLT-010 / THE-033 / GAP-E2）
//
// 历史背景：DPI 与多屏是本仓的崩溃高发区（THE-033 记录旧实现用 static_cast 取 Art）。
// 本段统一处理三类事件，并保证"以 DIP 记录的尺寸"在缩放变化后重新落成像素。
// ===========================================================================

void MainFrame::OnDpiOrDisplayChanged(const char* reason)
{
    // ① AUI Art 度量（caption / sash / border / 字号）—— 类型安全获取（THE-033）
    if (auto* art = dynamic_cast<UiDockArt*>(m_auiMgr.GetArtProvider())) {
        art->UpdateMetrics(this);
    }

    // ② 配色 + Art/Tab/面板刷新（THE-028 / THE-030）
    ApplyTheme();

    // ③ 以 DIP 记录的骨架尺寸必须按新缩放重新落成像素：
    //    帧最小尺寸 + 两个 dock 的宽度（T-520 的 clamp 也按 DIP 计算）。
    SetMinSize(FromDIP(UiTheme::MinimumFrameSize()));
    m_lastResponsiveWidthDip = -1;  // 跳过 ApplyResponsiveLayout 的防重入早退，强制重算
    ApplyResponsiveLayout();

    // ④ 以 FromDIP 计算字体的控件（编辑器 / 终端）—— 不重设会滞留旧 DPI 的像素字号
    ReapplyDpiDependentFonts();

    // ⑤ PLT-010：显示器增减后把跑到屏幕外的窗口找回来
    EnsureWindowsOnScreen();

    m_auiMgr.Update();
    Layout();
    Refresh();

    SetStatusText(wxString::Format(wxS("Layout recomputed (%s change)"),
                                   wxString::FromUTF8(reason)),
                  0);
}

// T-660：重设"按当时 DPI 取字号"的控件。
// SigTextEditor::SetVerilogStyle() 与 TerminalCtrl::ApplyTerminalStyle() 只写样式与字体，
// 不触碰文档内容 / 折叠标记 / 终端历史，因此可安全重复调用。
void MainFrame::ReapplyDpiDependentFonts()
{
    if (m_verilogEditor != nullptr) {
        m_verilogEditor->SetVerilogStyle();  // 等宽 P13 + 语法色
    }
    if (m_terminalCtrl != nullptr) {
        m_terminalCtrl->ReapplyStyle();  // termBg + 等宽 P12 + 行距 + 语义样式表（T-660 公开转发）
    }
}

// T-660 / PLT-010：任何几何恢复之后，窗口必须仍落在某个显示器的可见工作区内。
void MainFrame::EnsureWindowsOnScreen()
{
    if (wxDisplay::GetCount() == 0) return;
    auto visibleOnSomeDisplay = [](const wxRect& screenRect) {
        const unsigned count = wxDisplay::GetCount();
        for (unsigned i = 0; i < count; ++i) {
            if (wxDisplay(i).GetClientArea().Intersects(screenRect)) {
                return true;
            }
        }
        return false;
    };

    // 主窗：完全落在所有显示器之外时移回主显示器中央
    if (wxDisplay::GetFromWindow(this) == wxNOT_FOUND) {
        const wxRect area = wxDisplay(0u).GetClientArea();
        const wxSize size = GetSize();
        SetSize(area.x + std::max(0, (area.width - size.x) / 2),
                area.y + std::max(0, (area.height - size.y) / 2), size.x, size.y);
    }

    // 浮动 pane：位置来自 perspective 的 floatx/floaty，副屏移除后可能落在屏幕外
    const char* floatingCandidates[] = { "left_sidebar", "right_sidebar", "bottom_tabs", "topBar",
                                         "sideNav" };
    const wxRect primary = wxDisplay(0u).GetClientArea();
    for (const char* name : floatingCandidates) {
        wxAuiPaneInfo& pane = m_auiMgr.GetPane(name);
        if (!pane.IsOk() || !pane.IsFloating() || pane.frame == nullptr) {
            continue;
        }
        // AUI's pane.window is a child: Move() there uses parent coordinates and
        // leaves the floating frame offscreen. Recover the actual outer window.
        wxFrame* floatingFrame = pane.frame;
        if (visibleOnSomeDisplay(floatingFrame->GetScreenRect())) {
            continue;
        }
        const wxSize size = floatingFrame->GetSize();
        floatingFrame->Move(primary.x + std::max(0, (primary.width - size.x) / 2),
                            primary.y + std::max(0, (primary.height - size.y) / 2));
        pane.floating_pos = floatingFrame->GetPosition();
    }
}

void MainFrame::SaveLayoutState()
{
    wxConfigBase* cfg = wxConfigBase::Get(false);
    if (cfg == nullptr) {
        return;
    }
    const wxString scope = LayoutScope();

    bool ok = UiTheme::LayoutStore::Save(cfg, scope, m_layoutState);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    // Never persist the full-page Agent view as the user's layout: set the
    // declared dock visibility for the snapshot only, then hide them again.
    // No m_auiMgr.Update() happens in between, so nothing flashes on screen.
    const bool agentPage = m_agentPageActive;
    if (agentPage) {
        SetPaneVisible("left_sidebar", m_layoutState.left);
        SetPaneVisible("right_sidebar", m_layoutState.right);
        SetPaneVisible("bottom_tabs", m_layoutState.bottom);
    }
#endif
    ok = UiTheme::LayoutStore::SavePerspective(cfg, scope, m_auiMgr.SavePerspective()) && ok;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    if (agentPage) {
        for (const char* name : {"left_sidebar", "right_sidebar", "bottom_tabs"}) {
            SetPaneVisible(name, false);
        }
    }
#endif

    if (!ok) {
        // 写失败只提示，不阻止关闭（docs/gui/task.md 的布局保存约定）
        SetStatusText(wxS("布局未保存"), 0);
    }
}

MainFrame::~MainFrame()
{
    // 若虚拟实验箱仍弹出为独立窗口：先把视图宿主迁回主窗口树，再统一销毁。
    if(m_virtualBoardFloatFrame){m_virtualBoardFloatFrame->SetReturnHandler(nullptr);m_virtualBoardFloatFrame->ReturnToMain();m_virtualBoardFloatFrame=nullptr;}
    if(m_virtualController){m_virtualController->Unsubscribe(m_virtualWaveSubscription);m_virtualController->Shutdown();}
    m_coreJobTimer.Stop();
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    m_agentEventTimer.Stop();
    if (m_agentSidecar) {
        m_agentSidecar->Stop();
        m_agentSidecar.reset();
    }
    if (m_agentGateway) m_agentGateway->Stop();
#endif

    // 管理器仍持有编辑器事件绑定，必须在窗口销毁前先解除并释放它。
    delete m_verilogMgr;
    m_verilogMgr = nullptr;
    if (m_parser) {
        ts_parser_delete(m_parser);
        m_parser = nullptr;
    }

    // T-120：先解除主题订阅，避免窗口半销毁期间收到主题变更回调（SPEC THE-028/THE-033）
    m_themeSubscription.Reset();

    // LAY-031：退出前保存布局，且必须发生在 UnInit() 之前
    SaveLayoutState();

    m_auiMgr.UnInit(); 

    m_verilogEditor = nullptr;
}

void MainFrame::EnsureGuiSimProviders()
{
    if (!m_composer || m_guiSimProvidersRegistered || !m_simEngine) return;
    m_composer->RegisterGuiJobProvider(
        std::make_shared<GuiSimulationJobProvider>(m_simEngine, true));
    m_composer->RegisterGuiJobProvider(
        std::make_shared<GuiSimulationJobProvider>(m_simEngine, false));
    m_guiSimProvidersRegistered = true;
}

void MainFrame::TrackCoreJob(const std::string& jobId, CoreJobCompletion completion)
{
    m_pendingCoreJobs[jobId] = std::move(completion);
    if (!m_coreJobTimer.IsRunning()) m_coreJobTimer.Start(250);
}

void MainFrame::OnCoreJobTimer(wxTimerEvent& event)
{
    if (!m_composer) return;
    auto& service = m_composer->JobService();
    for (auto it = m_pendingCoreJobs.begin(); it != m_pendingCoreJobs.end();) {
        const std::optional<eda::JobRecord> record = service.get(it->first);
        if (!record || (record->state != eda::JobState::Succeeded &&
                        record->state != eda::JobState::Failed &&
                        record->state != eda::JobState::Cancelled &&
                        record->state != eda::JobState::TimedOut)) {
            ++it;
            continue;
        }
        const eda::JobReport report = service.report(it->first);
        CoreJobCompletion completion = std::move(it->second);
        it = m_pendingCoreJobs.erase(it);
        if (completion) completion(*record, report);
    }
    if (m_pendingCoreJobs.empty()) m_coreJobTimer.Stop();
    event.Skip();
}

void MainFrame::OnToolboxElement(wxCommandEvent& evt)
{

    wxString name = evt.GetString();
    //m_canvas->AddElement(clone);     
    m_canvas->SetCurrentComponent(name);  
}

void DumpTree(TSNode node, const wxString& src, int indent) {
    wxString line;

    line << "|-";
    for (int i = 0; i < indent; ++i)
        line << "-";

    line << "{" << indent << "L}" << ts_node_type(node);

    if (ts_node_is_named(node))
        line << " [named]";

    if (ts_node_is_missing(node)) line << " [missing]";
    if (ts_node_has_error(node)) line << " [has error]";
    if (ts_node_is_error(node)) line << " [error]";


    line << "  (" << ts_node_start_byte(node)
        << "," << ts_node_end_byte(node) << ")";

    line << "  text=\""
        << src.substr(ts_node_start_byte(node),
            ts_node_end_byte(node) - ts_node_start_byte(node))
        << "\n";

    //SIGFLOW_LOG(line);

    uint32_t n = ts_node_child_count(node);
    for (uint32_t i = 0; i < n; ++i)
        DumpTree(ts_node_child(node, i), src, indent + 1);
}


#include "VerilogStructuring.h"
#include <tree_sitter/api.h>
extern "C" TSLanguage* tree_sitter_verilog();

//ֻ�Ǵ�һ���´��ڣ���������д������κθı�
void MainFrame::DoFileOpenProject() {
    wxDirDialog dlg(this, "Open Project Directory", "",
        wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);

    if (dlg.ShowModal() == wxID_OK) {
        wxString path = dlg.GetPath();

        // 在替换当前工程状态前先检查 manifest 和所有源文件，失败时保留旧工程。
        const wxString manifestPath =
            path + wxFileName::GetPathSeparator() + "sigflow.project";
        wxFile manifestFile(manifestPath, wxFile::read);
        wxString manifestContent;
        if (!manifestFile.IsOpened() || !manifestFile.ReadAll(&manifestContent)) {
            wxMessageBox("The selected folder does not contain a readable sigflow.project file.",
                         "Open Project", wxOK | wxICON_ERROR, this);
            return;
        }
        const wxScopedCharBuffer manifestUtf8 = manifestContent.ToUTF8();
        Json::Value manifestRoot;
        Json::CharReaderBuilder manifestBuilder;
        std::string manifestErrors;
        std::unique_ptr<Json::CharReader> manifestReader(manifestBuilder.newCharReader());
        if (!manifestUtf8.data() ||
            !manifestReader->parse(manifestUtf8.data(),
                                   manifestUtf8.data() + manifestUtf8.length(),
                                   &manifestRoot, &manifestErrors) ||
            !manifestRoot.isObject()) {
            wxMessageBox(wxString("Invalid sigflow.project: ") +
                             wxString::FromUTF8(manifestErrors),
                         "Open Project", wxOK | wxICON_ERROR, this);
            return;
        }

        const Json::Value& sourceFiles = manifestRoot["paths"]["source_files"];
        if (!sourceFiles.isArray()) {
            wxMessageBox("sigflow.project must contain a paths.source_files array.\n\n"
                         "The current project was not changed.",
                         "Open Project", wxOK | wxICON_ERROR, this);
            return;
        }

        for (const Json::Value& sourceEntry : sourceFiles) {
            if (!sourceEntry.isString() || sourceEntry.asString().empty()) {
                wxMessageBox("sigflow.project contains an invalid source file entry.\n\n"
                             "The current project was not changed.",
                             "Open Project", wxOK | wxICON_ERROR, this);
                return;
            }

            wxFileName sourceFileName(wxString::FromUTF8(sourceEntry.asString()));
            if (sourceFileName.IsRelative()) {
                sourceFileName.MakeAbsolute(path);
            }
            const wxString sourcePath = sourceFileName.GetFullPath();
            wxFile sourceFile(sourcePath, wxFile::read);
            if (!sourceFile.IsOpened()) {
                wxMessageBox("The project references a source file that cannot be read:\n" +
                                 sourcePath +
                                 "\n\nThe current project was not changed.",
                             "Open Project", wxOK | wxICON_ERROR, this);
                return;
            }
        }

        if (!ConfirmCurrentWorkBeforeProjectSwitch()) {
            return;
        }
        ResetCurrentDocumentForProjectSwitch();

        wxProgressDialog progress("Loading Project", "Initializing...",
            100, this,
            wxPD_APP_MODAL | wxPD_AUTO_HIDE | wxPD_SMOOTH);


        m_projectTreePanel->LoadProject(path);
        m_currentProjectPath = path;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
        ConfigureAgentProjectStorage();
#endif
        {
            wxString recoverError;
            JobService().RecoverStaleJobs(m_currentProjectPath, m_activeToolJobIds, recoverError);
        }
        if (m_wavePanel) {
            m_wavePanel->SetProjectPath(std::string(path.ToUTF8().data()));
            m_wavePanel->SetSessionDir(JoinPath(JoinPath(std::string(path.ToUTF8().data()), ".sigflow"), "wave"));
        }

        maps.clear();
        sigTree->LoadProject(sigflow::platform::Utf8String(path));


        wxString fullPath = path + wxFileName::GetPathSeparator() + "sigflow.project";
        wxFile file(fullPath);
        wxString content;
        file.ReadAll(&content);
        std::string utf8Content = content.ToUTF8().data();

        Json::Value root;
        Json::CharReaderBuilder builder;
        std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
        std::string errs;


        if (reader->parse(utf8Content.c_str(), utf8Content.c_str() + utf8Content.size(), &root, &errs)) {
            if (root["paths"].isMember("source_files")) {
                auto& sourceFiles = root["paths"]["source_files"];
                int totalFiles = sourceFiles.size();
                progress.SetRange(totalFiles + 1); // 文件数 + 完成(1)

                int currentStep = 0;

                for (const auto& file : root["paths"]["source_files"]) {

                    currentStep++;
                    wxString fileName = file.asString();

                    // --- 2. 更新进度条文字 ---
                    progress.Update(currentStep, "Parsing: " + fileName);

                    // 1. 获取文件的绝对路径
                    wxFileName fn1(file.asString());
                    fn1.MakeAbsolute(path);
                    wxString wxAbsPath = fn1.GetFullPath();
                    std::string absPath1 = sigflow::platform::Utf8String(wxAbsPath);

                    // 2. 读取该文件的实际内容 (关键步骤)
                    wxFile vFile(wxAbsPath, wxFile::read);
                    if (!vFile.IsOpened()) continue; // 如果文件打不开，跳过

                    wxString fileContent;
                    vFile.ReadAll(&fileContent);
                    vFile.Close();

                    std::string stdCode = sigflow::platform::Utf8String(fileContent);


                    TSTree* new_tree = ts_parser_parse_string(m_parser, nullptr, stdCode.c_str(), stdCode.length());
                    if (new_tree) {
                        TSNode rootNode = ts_tree_root_node(new_tree);
                        // 调试打印
                        // DumpTree(rootNode, stdCode, 0); 

                        TSTreeCursor cursor = ts_tree_cursor_new(rootNode);

                        // 4. 更新数据模型
                        // 注意：这里传入的是当前文件的路径 absPath1 和当前文件的代码 stdCode
                        //DumpTree(rootNode, stdCode, 0);
                        std::unordered_map<std::uint64_t, std::tuple<int, int>> map;
                        sigTree->UpdateTreeFromTS(&cursor, sigTree->root, absPath1, stdCode, map);
                        maps[absPath1] = map;
                        // 清理 TS 局部资源
                        ts_tree_cursor_delete(&cursor);
                        ts_tree_delete(new_tree);
                    }
                }

                // 5. 所有文件解析完成后，一次性刷新 UI
                // 不要在 for 循环内部 Refresh，否则文件多了会非常卡
                
                sigTree->LinkInstsWithDefs();
                // P2-1a Step3：构建 uid 索引，供 outMap(uid 键) 在 SetFileNode/CollectBlocks 解析。
                sigTree->ReindexUids();
                sigTree->PrintTree();
            }
        }
        for (auto defId : sigTree->GetDefinitions()) {
            m_toolbox->AddDefinition(defId);
        }

        m_projectName = wxFileName(path).GetFullName();
        m_projectTreePanel->LoadProject(m_currentProjectPath);
        RefreshTitle();

        progress.Update(progress.GetRange(), "Load Complete!");
        wxCommandEvent evt;
        OnSFTreeChanged(evt);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
        RefreshAgentProjectSnapshotState(false, true);
#endif
    }
}

void MainFrame::SetProjectDir(const wxString& projectDir)
{
    // 1. 基础容错：检查目录是否存在（替代原有弹窗选择后的路径验证）
    if (!wxDir::Exists(projectDir))
    {
        wxMessageBox(wxString::FromUTF8("项目目录不存在：") + projectDir,
            wxString::FromUTF8("错误"), wxOK | wxICON_ERROR);
        return;
    }

    // 2. 完全复用你原有 DoFileOpenProj
// ect 的核心逻辑（从进度条开始）
    wxProgressDialog progress("Loading Project", "Initializing...",
        100, this,
        wxPD_APP_MODAL | wxPD_AUTO_HIDE | wxPD_SMOOTH);

    m_projectTreePanel->LoadProject(projectDir);
    m_currentProjectPath = projectDir;
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    ConfigureAgentProjectStorage();
#endif
    {
        wxString recoverError;
        JobService().RecoverStaleJobs(m_currentProjectPath, m_activeToolJobIds, recoverError);
    }
    if (m_wavePanel) {
        m_wavePanel->SetProjectPath(std::string(projectDir.ToUTF8().data()));
        m_wavePanel->SetSessionDir(JoinPath(JoinPath(std::string(projectDir.ToUTF8().data()), ".sigflow"), "wave"));
    }

    maps.clear();
    sigTree->LoadProject(sigflow::platform::Utf8String(projectDir));

    wxString fullPath = projectDir + wxFileName::GetPathSeparator() + "sigflow.project";
    wxFile file(fullPath);
    wxString content;
    file.ReadAll(&content);
    std::string utf8Content = content.ToUTF8().data();

    Json::Value root;
    Json::CharReaderBuilder builder;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    std::string errs;

    if (reader->parse(utf8Content.c_str(), utf8Content.c_str() + utf8Content.size(), &root, &errs)) {
        if (root["paths"].isMember("source_files")) {
            auto& sourceFiles = root["paths"]["source_files"];
            int totalFiles = sourceFiles.size();
            progress.SetRange(totalFiles + 1); // 文件数 + 完成(1)

            int currentStep = 0;

            for (const auto& file : root["paths"]["source_files"]) {

                currentStep++;
                wxString fileName = file.asString();

                // --- 2. 更新进度条文字 ---
                progress.Update(currentStep, "Parsing: " + fileName);

                // 1. 获取文件的绝对路径
                wxFileName fn1(file.asString());
                fn1.MakeAbsolute(projectDir);
                wxString wxAbsPath = fn1.GetFullPath();
                std::string absPath1 = sigflow::platform::Utf8String(wxAbsPath);

                // 2. 读取该文件的实际内容 (关键步骤)
                wxFile vFile(wxAbsPath, wxFile::read);
                if (!vFile.IsOpened()) continue; // 如果文件打不开，跳过

                wxString fileContent;
                vFile.ReadAll(&fileContent);
                vFile.Close();

                std::string stdCode = sigflow::platform::Utf8String(fileContent);

                // 3. 为当前文件构造 Tree-sitter 资源
                TSParser* parser = ts_parser_new();
                ts_parser_set_language(parser, tree_sitter_verilog());

                // 解析当前读取到的 stdCode，而不是全局的 sp.stable_code
                TSTree* new_tree = ts_parser_parse_string(parser, nullptr, stdCode.c_str(), stdCode.length());

                if (new_tree) {
                    TSNode rootNode = ts_tree_root_node(new_tree);
                    // 调试打印
                    // DumpTree(rootNode, stdCode, 0); 

                    TSTreeCursor cursor = ts_tree_cursor_new(rootNode);

                    // 4. 更新数据模型
                    // 注意：这里传入的是当前文件的路径 absPath1 和当前文件的代码 stdCode
                    DumpTree(rootNode, stdCode, 0);
                    std::unordered_map<std::uint64_t, std::tuple<int, int>> map;
                    sigTree->UpdateTreeFromTS(&cursor, sigTree->root, absPath1, stdCode, map);
                    maps[absPath1] = map;

                    // 清理 TS 局部资源
                    ts_tree_cursor_delete(&cursor);
                    ts_tree_delete(new_tree);
                }
                ts_parser_delete(parser);
            }

            // 5. 所有文件解析完成后，一次性刷新 UI
            // 不要在 for 循环内部 Refresh，否则文件多了会非常卡

            sigTree->LinkInstsWithDefs();
            // P2-1a Step3：构建 uid 索引，供 outMap(uid 键) 在 SetFileNode/CollectBlocks 解析。
            sigTree->ReindexUids();
            sigTree->PrintTree();
        }
    }

    // 你的原有逻辑：加载定义到工具箱
    for (auto defId : sigTree->GetDefinitions()) {
        m_toolbox->AddDefinition(defId);
    }

    m_projectName = wxFileName(projectDir).GetFullName();
    m_projectTreePanel->LoadProject(m_currentProjectPath);
    RefreshTitle();

    // 进度条完成
    progress.Update(progress.GetRange(), "Load Complete!");

    // 触发树变更事件（保留你的原有逻辑）
    wxCommandEvent evt;
    OnSFTreeChanged(evt);
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    RefreshAgentProjectSnapshotState(false, true);
#endif
}
bool MainFrame::DoFileNew() {
    // Create a new project directory with basic structure and open it in the project tree
    // 1) Ask for parent folder
    wxDirDialog dirDlg(this, "Select parent folder for new project", "",
        wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
    if (dirDlg.ShowModal() != wxID_OK) return false;
    wxString parent = dirDlg.GetPath();

    // 2) Ask for project name
    wxTextEntryDialog nameDlg(this, "Enter project name:", "New Project", "NewProject");
    if (nameDlg.ShowModal() != wxID_OK) return false;
    wxString projName = nameDlg.GetValue();
    if (projName.IsEmpty()) {
        wxMessageBox("Project name cannot be empty", "Error", wxOK | wxICON_ERROR, this);
        return false;
    }

    // 3) Build project path and check
    wxFileName fn(parent, projName);
    wxString projPath = fn.GetFullPath();
    const bool collidesWithFile = wxFileExists(projPath);
    if (wxDirExists(projPath)) {
        wxDir dir(projPath);
        wxString anyName;
        bool notEmpty = dir.IsOpened() && dir.GetFirst(&anyName);
        if (notEmpty) {
            int res = wxMessageBox("The folder already exists and is not empty. Overwrite?", "Confirm",
                wxYES_NO | wxICON_QUESTION, this);
            if (res != wxYES) return false;
        }
    }
    else if (collidesWithFile) {
        int res = wxMessageBox("A file with the same name exists. Overwrite?", "Confirm",
            wxYES_NO | wxICON_QUESTION, this);
        if (res != wxYES) return false;
    }

    if (!ConfirmCurrentWorkBeforeProjectSwitch()) {
        return false;
    }

    if (collidesWithFile && !wxRemoveFile(projPath)) {
        wxMessageBox("Failed to remove the file that blocks the new project path.",
                     "New Project", wxOK | wxICON_ERROR, this);
        return false;
    }

    // 4) Create directory structure
    if (!wxDirExists(projPath) &&
        !wxFileName::Mkdir(projPath, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) {
        wxMessageBox("Failed to create project folder", "Error", wxOK | wxICON_ERROR, this);
        return false;
    }
    wxString srcDir = projPath + wxFileName::GetPathSeparator() + "src";
    wxString libDir = projPath + wxFileName::GetPathSeparator() + "lib";
    wxString sigflowDir = projPath + wxFileName::GetPathSeparator() + ".sigflow";
    wxString workspaceDir = sigflowDir + wxFileName::GetPathSeparator() + "workspace";
    wxString simDir = sigflowDir + wxFileName::GetPathSeparator() + "sim";
    for (const wxString& directory : { srcDir, libDir, workspaceDir, simDir }) {
        if (!wxDirExists(directory) &&
            !wxFileName::Mkdir(directory, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) {
            wxMessageBox(wxString("Failed to create project directory: ") + directory,
                         "New Project", wxOK | wxICON_ERROR, this);
            return false;
        }
    }

    // 5) Create a minimal sigflow.project JSON
    wxString projectJson =
        "{\n"
        "  \"build\": { \"top_module\": [\"top\"] },\n"
        "  \"paths\": { \"source_files\": [\"src/top.v\"], \"library_files\": [] },\n"
        "  \"fpga\": {\n"
        "    \"target_profile\": \"tang-nano-9k\",\n"
        "    \"yosys_path\": \"\",\n"
        "    \"yosys_strategy\": \"baseline\",\n"
        "    \"nextpnr_path\": \"\",\n"
        "    \"nextpnr_args\": [],\n"
        "    \"openfpgaloader_path\": \"\",\n"
        "    \"openfpgaloader_args\": []\n"
        "  }\n"
        "}\n";
    wxString projFile = projPath + wxFileName::GetPathSeparator() + "sigflow.project";
    if (!WriteUtf8File(projFile, projectJson)) {
        wxMessageBox(wxString("Failed to write project configuration: ") + projFile,
                     "New Project", wxOK | wxICON_ERROR, this);
        return false;
    }

    // 6) Create a sample top Verilog file to get started
    wxString sampleTop = srcDir + wxFileName::GetPathSeparator() + "top.v";
    const wxString sampleCode = "module top();\n    // TODO: add signals and logic\nendmodule\n";
    if (!WriteUtf8File(sampleTop, sampleCode)) {
        wxMessageBox(wxString("Failed to write starter Verilog file: ") + sampleTop,
                     "New Project", wxOK | wxICON_ERROR, this);
        return false;
    }

    // 7) Create README
    wxString readmePath = projPath + wxFileName::GetPathSeparator() + "README.md";
    if (!WriteUtf8File(readmePath,
                       wxString::Format("# %s\n\nThis is a new SigFlow project.", projName))) {
        wxMessageBox(wxString("Failed to write README: ") + readmePath,
                     "New Project", wxOK | wxICON_ERROR, this);
        return false;
    }

    // 8) Use the standard project loading path so top.v is parsed into SigFlowTree.
    ResetCurrentDocumentForProjectSwitch();
    SetProjectDir(projPath);

    // 9) Open the parsed sample file in the editor.
    wxCommandEvent openFileEvent(wxEVT_MENU, ID_OPEN_FILE_FROM_TREE);
    openFileEvent.SetString(sampleTop);
    OnOpenFileFromTree(openFileEvent);
    return true;
}

bool MainFrame::ConfirmCurrentWorkBeforeProjectSwitch()
{
    // 两个面板都可能有未保存内容；任一方取消都应中止这次工程切换。
    if (m_canvas && !m_canvas->SaveOrNotWindow()) {
        return false;
    }
    if (m_verilogEditor && !m_verilogEditor->SaveIfModified()) {
        return false;
    }
    return true;
}

void MainFrame::ResetCurrentDocumentForProjectSwitch()
{
    // 清除旧文件的树、编辑器和画布关联，防止新工程复用旧节点指针。
    if (m_canvas) {
        m_canvas->SetFileNode(nullptr);
    }
    if (m_verilogMgr) {
        m_verilogMgr->ClearFileNode();
    }
    if (m_verilogEditor) {
        m_verilogEditor->ClearDocument();
    }
    m_currentFilePath.Clear();
}

//�����ļ���ʵ�֣����������ĸ�����
bool MainFrame::DoFileSave() {
    //// 1. �����ǰ�ĵ�û��·����δ��������������"����Ϊ"
    //if (m_currentFilePath.IsEmpty()) {
    //    // ����DoFileSaveAs()�����״α��棨��ʵ�ָ÷�����
    //    DoFileSaveAs();
    //    return;
    //}

    //// 2. ���Խ���ǰ�ĵ�����д���ļ�
    //bool saveSuccess = SaveToFile(m_currentFilePath);

    //// 3. ���ݱ���������״̬
    //if (saveSuccess) {
    //    m_isModified = false;  // ����ɹ������Ϊδ�޸�
    //    //UpdateTitle();         // ���´��ڱ��⣨�Ƴ�"*"���޸ı�ǣ�
    //    SetStatusText(wxString::Format("�ѱ���: %s", m_currentFilePath));
    //}
    //else {
    //    wxMessageBox(
    //        wxString::Format("����ʧ��: %s", m_currentFilePath),
    //        "����",
    //        wxOK | wxICON_ERROR,
    //        this
    //    );
    //}
    if (!m_verilogEditor) {
        return false;
    }

    // 尚无文件路径时不能直接覆盖保存，必须交给“另存为”取得目标路径。
    if (m_currentFilePath.IsEmpty() || m_verilogEditor->GetCurrentPath().IsEmpty()) {
        return DoFileSaveAs();
    }

    if (!m_verilogEditor->SaveFile()) {
        wxMessageBox(wxString::Format("Failed to save: %s", m_verilogEditor->GetCurrentPath()),
                     "Save File", wxOK | wxICON_ERROR, this);
        return false;
    }

    m_currentFilePath = m_verilogEditor->GetCurrentPath();
    m_isModified = false;
    SetStatusText(wxString::Format("Saved: %s", m_currentFilePath));
    RefreshTitle();
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    RefreshAgentProjectSnapshotState(false, true);
#endif
    return true;
}

// ��������������ǰ�ĵ�����д��ָ��·�����޸�ΪXML��ʽ��
bool MainFrame::SaveToFile(const wxString& filePath) {
    // 1. ����XML���ݣ���ʹΪ��Ҳ����д�룩
    wxString xmlContent = GenerateFileContent();

    // 2. ���Դ��ļ�д�루���Դ�ʧ�ܵ������
    wxFile outputFile;
    outputFile.Open(filePath, wxFile::write);  // ���жϴ򿪽����ֱ�ӳ���д��

    // 3. д�����ݣ�����֤д������
    outputFile.Write(xmlContent);
    outputFile.Close();

    // 4. ǿ�Ʒ���true��Ĭ�ϱ���ɹ�
    return true;
}

wxString MainFrame::GenerateFileContent()
{
    /*
    // 1. ����XML�ĵ�
    wxXmlDocument doc;

    // 2. ���ڵ� <project>
    wxXmlNode* root = new wxXmlNode(wxXML_ELEMENT_NODE, "project");
    root->AddAttribute("source", "2.7.1");
    root->AddAttribute("version", "1.0");
    doc.SetRoot(root);

    // 3. ע��
    root->AddChild(new wxXmlNode(wxXML_COMMENT_NODE,
        "This file is intended to be loaded by Logisim "
        "(http://www.cburch.com/logisim/)"));

    // 4. ����Ϣ
    AddLibraryNode(root, "0", "#Wiring");
    AddLibraryNode(root, "1", "#Gates");

    // 5. ��·�ڵ�
    wxXmlNode* circuit = new wxXmlNode(wxXML_ELEMENT_NODE, "circuit");
    circuit->AddAttribute("name", "main");
    root->AddChild(circuit);

    // ����Ԫ����Ϣ���Ƴ���ת�Ƕ���ش��룩
    for (const auto& elem : m_canvas->GetElements()) {
        wxXmlNode* element = new wxXmlNode(wxXML_ELEMENT_NODE, "element");
        element->AddAttribute("name", elem.GetName());  // ����Ԫ������
        element->AddAttribute("x", wxString::Format("%d", elem.GetPos().x));  // ����X����
        element->AddAttribute("y", wxString::Format("%d", elem.GetPos().y));  // ����Y����
        // �Ƴ��������й���rotation�Ĵ���
        // element->AddAttribute("rotation", wxString::Format("%d", elem.GetRotation()));
        circuit->AddChild(element);
    }

    // 7. ����������Ϣ
    for (const auto& wire : m_canvas->GetWires()) {
        // ֱ�ӷ���Wire���pts��Ա������ȡ�㼯��
        const auto& pts = wire.pts;  // �ؼ��޸ģ�ʹ��wire.pts���wire.GetPoints()
        if (pts.size() < 2) continue;

        wxXmlNode* wireNode = new wxXmlNode(wxXML_ELEMENT_NODE, "wire");
        // ������㣨��һ���㣩���յ㣨���һ���㣩
        wireNode->AddAttribute("from", wxString::Format("(%d,%d)", pts[0].pos.x, pts[0].pos.y));
        wireNode->AddAttribute("to", wxString::Format("(%d,%d)", pts.back().pos.x, pts.back().pos.y));

        // �����м�㣨�����ڣ�
        if (pts.size() > 2) {
            wxString midPoints;
            for (size_t i = 1; i < pts.size() - 1; ++i) {
                midPoints += wxString::Format("(%d,%d);", pts[i].pos.x, pts[i].pos.y);
            }
            wireNode->AddAttribute("midpoints", midPoints);
        }
        circuit->AddChild(wireNode);
    }

    // 8. ���XML����
    wxStringOutputStream strStream;
    doc.Save(strStream, wxXML_DOCUMENT_TYPE_NODE);
    return strStream.GetString();*/
    return "";
}

void MainFrame::DoFileOpen(const wxString& path)
{
    wxString filePath = path;

    // 未给出路径时弹出文件选择框（默认定位到当前项目根）。
    if (filePath.IsEmpty()) {
        const wxString defaultDir =
            m_currentProjectPath.IsEmpty() ? wxGetCwd() : m_currentProjectPath;
        wxFileDialog openDialog(
            this,
            wxT("Open File"),
            defaultDir,
            wxEmptyString,
            wxT("Verilog 源文件 (*.v;*.sv)|*.v;*.sv|所有文件 (*.*)|*.*"),
            wxFD_OPEN | wxFD_FILE_MUST_EXIST);

        if (openDialog.ShowModal() != wxID_OK) {
            return;
        }
        filePath = openDialog.GetPath();
    }

    // 复用"从项目树打开文件"的完整流程：
    //   保存/放弃当前画布 → 切换编辑器、树面板、画布 → 刷新标题。
    //
    // 旧实现把整个函数体注释掉了，是个**静默空操作**：
    // 文件菜单的"打开"、工具栏打开按钮、FPGA 工具窗的"打开源文件"、
    // 波形/调试跳转、最近文件菜单全都点了没反应，
    // 而最近文件菜单还会 AddFileToHistory，看起来像"打开成功"了。
    wxCommandEvent openEvent(wxEVT_MENU, ID_OPEN_FILE_FROM_TREE);
    openEvent.SetString(filePath);
    OnOpenFileFromTree(openEvent);
}


void MainFrame::OnToolSelected(wxCommandEvent& evt) {
  wxString toolName = evt.GetString();
    std::map<wxString, wxVariant> currentProps;
   
}




















// 1. ����ΪBookShelf�淶��.node�ļ�
bool MainFrame::SaveAsNodeFile(const wxString& filePath)
{
    /*
    wxFile file;
    // ���Դ��ļ�����ʧ�ܷ���false
    if (!file.Exists(filePath)) {
        if (!file.Create(filePath))
            return false;
    }
    if (!file.Open(filePath, wxFile::write))
        return false;

    wxString content;
    const auto& elements = m_canvas->GetElements();
    int numTotalNodes = elements.size();  // �ܵ�Ԫ�������л���Ԫ����
    int numTerminals = 0;                 // �ն˵�Ԫ������ͳ�ƴ�I/O���ŵ�Ԫ����

    // ��һ����ͳ���ն˵�Ԫ����������/������ŵ�Ԫ����Ϊ�նˣ�
    for (const auto& elem : elements)
    {
        if (!elem.GetInputPins().empty() || !elem.GetOutputPins().empty())
            numTerminals++;
    }

    // �ڶ�����д��.node�ļ�ͷ����NumNodes + NumTerminals��
    content += wxString::Format("NumNodes %d\n", numTotalNodes);
    content += wxString::Format("NumTerminals %d\n", numTerminals);

    // ��������д��ÿ����Ԫ����ϸ��Ϣ����Ԫ�� + ���� + �߶� + �ն˱�ǣ�
    for (const auto& elem : elements)
    {
        // ��ȡ��Ԫ������Ϣ�����ơ�λ�ã����ڼ�����ߣ�
        wxString nodeName = elem.GetName();
        wxRect bounds = elem.GetBounds();  // ͨ��Ԫ���߽�������
        int width = bounds.GetWidth();     // ��Ԫ���ȣ����أ��ɰ����ջ���Ϊ��m���˴��������ص�λ��
        int height = bounds.GetHeight();   // ��Ԫ�߶ȣ�����site�߶ȣ��ĵ�Ĭ��12���˴���ʵ�ʱ߽�ȡ����

        // �ж��Ƿ�Ϊ�ն˵�Ԫ����I/O���ţ�
        bool isTerminal = (!elem.GetInputPins().empty() || !elem.GetOutputPins().empty());

        // ƴ�ӵ�Ԫ�У��ն˵�Ԫ���"terminal"��ǣ���ͨ��Ԫ�����������Ϣ
        if (isTerminal)
        {
            content += wxString::Format("%s %d %d terminal\n",
                nodeName, width, height);
        }
        else
        {
            content += wxString::Format("%s %d %d\n",
                nodeName, width, height);
        }
    }

    // д���ļ����ر�
    file.Write(content);
    file.Close();*/
    return true;
}

bool MainFrame::SaveAsNetFile(const wxString& filePath)
{
    /*
    // ���Դ��������ļ�
    wxFile file;
    if (!file.Exists(filePath))
    {
        if (!file.Create(filePath))
        {
            wxMessageBox("�޷�����.net�ļ���", "����", wxOK | wxICON_ERROR);
            return false;
        }
    }
    if (!file.Open(filePath, wxFile::write))
    {
        wxMessageBox("�޷���.net�ļ�����д�룡", "����", wxOK | wxICON_ERROR);
        return false;
    }

    // �ռ������еĵ��ߺ�Ԫ������
    const auto& wires = m_canvas->GetWires();       // ���軭����GetWires()�������ص����б�
    const auto& elements = m_canvas->GetElements(); // ���軭����GetElements()��������Ԫ���б�
    int numTotalNets = wires.size();
    int numTotalPins = 0;

    // �ṹ�壺�洢���Źؼ���Ϣ������ƥ�䣩
    struct PinInfo {
        wxString cellName;    // ����Ԫ������
        wxString pinType;     // �������ͣ�I/O��
        wxPoint absPos;       // ���ž������꣨��������ϵ��
        wxPoint offset;       // �������Ԫ����ƫ������
    };
    std::vector<PinInfo> allPins;

    // 1. Ԥ��������Ԫ����������Ϣ����������+���ͣ�
    for (const auto& elem : elements)
    {
        wxPoint elemPos = elem.GetPos();          // ��ȡԪ���ڻ����ľ���λ��
        wxString cellName = elem.GetName();

        // ������������
        for (const auto& pin : elem.GetInputPins())
        {
            // �������ž������� = Ԫ��λ�� + �������ƫ��
            wxPoint pinAbsPos(
                elemPos.x + pin.pos.x,
                elemPos.y + pin.pos.y
            );
            allPins.push_back({
                cellName,
                "I",  // �������ű��
                pinAbsPos,
                wxPoint(pin.pos.x, pin.pos.y)  // ���ƫ��
                });
        }

        // �����������
        for (const auto& pin : elem.GetOutputPins())
        {
            wxPoint pinAbsPos(
                elemPos.x + pin.pos.x,
                elemPos.y + pin.pos.y
            );
            allPins.push_back({
                cellName,
                "O",  // ������ű��
                pinAbsPos,
                wxPoint(pin.pos.x, pin.pos.y)
                });
        }

        // ���⴦��"Pin (Output)"��Ԫ����������Ϊ������ţ�
        if (cellName == "Pin (Output)")
        {
            allPins.push_back({
                cellName,
                "O",  // ��ȷΪ�������
                elemPos,  // ����λ�ü�Ϊ����λ��
                wxPoint(0, 0)  // �������ƫ��Ϊ(0,0)
                });
        }
    }

    // 2. �������е��ߣ�����������Ϣ
    wxString content;
    for (int netIdx = 0; netIdx < numTotalNets; ++netIdx)
    {
        const auto& wire = wires[netIdx];
        if (wire.pts.size() < 2)  // ������Ч���ߣ�������Ҫ�����յ㣩
            continue;

        // ���������ߵ������յ���Ϊ��Ч���ţ������м���Ƶ㣩
        std::vector<wxPoint> validPinPositions;
        validPinPositions.push_back(wire.pts[0].pos);                // ���
        validPinPositions.push_back(wire.pts[wire.pts.size() - 1].pos);  // �յ�
        int netDegree = validPinPositions.size();  // �̶�Ϊ2����Ч���ߣ�
        numTotalPins += netDegree;

        // д������ͷ����Ϣ���������+��������
        wxString netName = wxString::Format("n%d", netIdx);
        content += wxString::Format("NetDegree %d %s\n", netDegree, netName);

        // 3. ƥ��ÿ����Ч���ŵ���Ӧ��Ԫ��
        const int COORD_TOLERANCE = 3;  // ����������̣�3��������Ϊƥ�䣩
        for (const auto& pinPos : validPinPositions)
        {
            wxString cellName = "unknown_cell";
            wxString pinType = "I";
            wxPoint offset(0, 0);

            // ����Ԥ����������б�����������ƥ�������
            for (const auto& pinInfo : allPins)
            {
                int dx = abs(pinPos.x - pinInfo.absPos.x);
                int dy = abs(pinPos.y - pinInfo.absPos.y);
                if (dx <= COORD_TOLERANCE && dy <= COORD_TOLERANCE)
                {
                    cellName = pinInfo.cellName;
                    pinType = pinInfo.pinType;
                    offset = pinInfo.offset;
                    break;  // �ҵ�ƥ������ź��˳�ѭ��
                }
            }

            // д��������Ϣ����ʽ��Ԫ���� ����:Xƫ�� Yƫ�ƣ�
            content += wxString::Format("%s %s:%d %d\n",
                cellName, pinType, offset.x, offset.y);
        }
    }

    // 4. д���ļ�ͷ������������������������
    wxString header;
    header += wxString::Format("NumNets %d\n", numTotalNets);
    header += wxString::Format("NumPins %d\n", numTotalPins);
    content = header + content;

    // д���ļ����ر�
    file.Write(content);
    file.Close();*/
    return true;
}

// 3. �������޸ģ�.node�ļ����津������������ԭ�߼���
void MainFrame::DoFileSaveAsNode()
{
    wxFileDialog saveDialog(this,
        "Save as BookShelf .node File",
        "",
        "circuit.node",  // Ĭ���ļ���
        "BookShelf Node Files (*.node)|*.node",
        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);

    if (saveDialog.ShowModal() == wxID_CANCEL)
        return;

    wxString filePath = saveDialog.GetPath();
    bool success = SaveAsNodeFile(filePath);
    if (success)
    {
        SetStatusText(wxString::Format("Saved BookShelf .node file: %s", filePath));
    }
    else
    {
        wxMessageBox("Failed to save .node file (check file permissions)", "Error", wxOK | wxICON_ERROR);
    }
}

// 4. �������޸ģ�.net�ļ����津������������ԭ�߼���
void MainFrame::DoFileSaveAsNet()
{
    wxFileDialog saveDialog(this,
        "Save as BookShelf .net File",
        "",
        "circuit.net",  // Ĭ���ļ���
        "BookShelf Net Files (*.net)|*.net",
        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);

    if (saveDialog.ShowModal() == wxID_CANCEL)
        return;

    wxString filePath = saveDialog.GetPath();
    bool success = SaveAsNetFile(filePath);
    if (success)
    {
        SetStatusText(wxString::Format("Saved BookShelf .net file: %s", filePath));
    }
    else
    {
        wxMessageBox("Failed to save .net file (check file permissions)", "Error", wxOK | wxICON_ERROR);
    }
}






















// ��������������Ԫ����ڵ�
void MainFrame::AddLibraryNode(wxXmlNode* parent, const wxString& name, const wxString& desc) {
    wxXmlNode* lib = new wxXmlNode(wxXML_ELEMENT_NODE, wxT("lib"));
    lib->AddAttribute(wxT("name"), name);
    lib->AddAttribute(wxT("desc"), desc);
    parent->AddChild(lib);
}

// �������������ӵ��߽ڵ�
void MainFrame::AddWireNode(wxXmlNode* parent, const wxString& from, const wxString& to) {
    wxXmlNode* wire = new wxXmlNode(wxXML_ELEMENT_NODE, wxT("wire"));
    wire->AddAttribute(wxT("from"), from);
    wire->AddAttribute(wxT("to"), to);
    parent->AddChild(wire);
}
// ������ʵ��"����Ϊ"�����������״α��棩
bool MainFrame::DoFileSaveAs() {
    // �����ļ�ѡ��Ի���
    wxFileDialog saveDialog(
        this,
        "����Ϊ",
        "",
        "Untitled.circ",  // Ĭ���ļ���
        "��·�ļ� (*.circ)|*.circ|�����ļ� (*.*)|*.*",
        wxFD_SAVE | wxFD_OVERWRITE_PROMPT  // ��ʾ���������ļ�
    );

    // �û�ȡ���򷵻�
    if (saveDialog.ShowModal() != wxID_OK) {
        return false;
    }

    // ��ȡ�û�ѡ���·��
    wxString newPath = saveDialog.GetPath();
    if (!m_verilogEditor || !m_verilogEditor->SaveFileAs(newPath)) {
        wxMessageBox(wxString::Format("Failed to save: %s", newPath),
                     "Save File As", wxOK | wxICON_ERROR, this);
        return false;
    }

    m_currentFilePath = newPath;
    m_isModified = false;

    // ִ�б���
    // SaveFileAs above performs the write before committing the frame path.

    // ����ѡ�����ӵ�����ļ���ʷ
    static_cast<MainMenuBar*>(GetMenuBar())->AddFileToHistory(newPath);
    SetStatusText(wxString::Format("Saved as: %s", newPath));
    RefreshTitle();
#if defined(SIGFLOW_BUILD_EDU_AGENT)
    RefreshAgentProjectSnapshotState(false, true);
#endif
    return true;
}




void MainFrame::OnAbout(wxCommandEvent&)
{
    wxMessageBox(wxString::Format(wxT("MyLogisim\n%s"), wxVERSION_STRING),
        wxT("About"), wxOK | wxICON_INFORMATION, this);
}

void MainFrame::DoEditUndo()
{
}

void MainFrame::DoEditCut() { wxMessageBox("Edit->Cut"); }
void MainFrame::DoEditCopy() { wxMessageBox("Edit->Copy"); }
void MainFrame::DoEditPaste() { wxMessageBox("Edit->Paste"); }
void MainFrame::DoEditDelete() { 
}
void MainFrame::DoEditDuplicate() { wxMessageBox("Edit->Duplicate"); }
void MainFrame::DoEditSelectAll() { wxMessageBox("Edit->SelectAll"); }
void MainFrame::DoEditRaiseSel() { wxMessageBox("Edit->Raise Selection"); }
void MainFrame::DoEditLowerSel() { wxMessageBox("Edit->Lower Selection"); }
void MainFrame::DoEditRaiseTop() { wxMessageBox("Edit->Raise to Top"); }
void MainFrame::DoEditLowerBottom() { wxMessageBox("Edit->Lower to Bottom"); }
void MainFrame::DoEditAddVertex() { wxMessageBox("Edit->Add Vertex"); }
void MainFrame::DoEditRemoveVertex() { wxMessageBox("Edit->Remove Vertex"); }

void MainFrame::DoProjectAddCircuit() { wxMessageBox("Project->Add Circuit"); }
void MainFrame::DoProjectLoadLibrary() { wxMessageBox("Project->Load Library"); }
void MainFrame::DoProjectUnloadLibraries() { wxMessageBox("Project->Unload Libraries"); }
void MainFrame::DoProjectMoveCircuitUp() { wxMessageBox("Project->Move Circuit Up"); }
void MainFrame::DoProjectMoveCircuitDown() { wxMessageBox("Project->Move Circuit Down"); }
void MainFrame::DoProjectSetAsMain() { wxMessageBox("Project->Set As Main Circuit"); }
void MainFrame::DoProjectRemoveCircuit() { wxMessageBox("Project->Remove Circuit"); }
void MainFrame::DoProjectRevertAppearance() { wxMessageBox("Project->Revert Appearance"); }
void MainFrame::DoProjectViewToolbox() { wxMessageBox("Project->View Toolbox"); }
void MainFrame::DoProjectViewSimTree() { wxMessageBox("Project->View Simulation Tree"); }
void MainFrame::DoProjectEditLayout() { wxMessageBox("Project->Edit Circuit Layout"); }
void MainFrame::DoProjectEditAppearance() { wxMessageBox("Project->Edit Circuit Appearance"); }
void MainFrame::DoProjectAnalyzeCircuit() { wxMessageBox("Project->Analyze Circuit"); }
void MainFrame::DoProjectGetStats() { wxMessageBox("Project->Get Circuit Statistics"); }
void MainFrame::DoProjectOptions() { wxMessageBox("Project->Options"); }

void MainFrame::DoSimSetEnabled(bool on)
{
    wxMessageBox(wxString::Format("Simulation %s", on ? "enabled" : "disabled"));
}
void MainFrame::DoSimReset() { wxMessageBox("Simulation reset"); }
void MainFrame::DoSimStep() { wxMessageBox("Simulation step"); }
void MainFrame::DoSimGoOut() { wxMessageBox("Go Out To State"); }
void MainFrame::DoSimGoIn() { wxMessageBox("Go In To State"); }
void MainFrame::DoSimTickOnce() { wxMessageBox("Tick Once"); }
void MainFrame::DoSimTicksEnabled(bool on)
{
    wxMessageBox(wxString::Format("Ticks %s", on ? "enabled" : "disabled"));
}
void MainFrame::DoSimSetTickFreq(int hz)
{
    wxMessageBox(wxString::Format("Tick frequency set to %d Hz", hz));
}
void MainFrame::DoSimLogging() { wxMessageBox("Logging dialog"); }

void MainFrame::DoWindowCombinationalAnalysis()
{
    wxMessageBox("Window->Combinational Analysis");
}
void MainFrame::DoWindowPreferences()
{
    wxMessageBox("Window->Preferences");
}
void MainFrame::DoWindowSwitchToDoc(const wxString& title)
{
    wxMessageBox("Switch to document: " + title);
    // �����߼�����������л�����Ӧ�Ӵ��ڻ���ͼ
}

void MainFrame::DoHelpTutorial()
{
    wxMessageBox("Help->Tutorial");
}
void MainFrame::DoHelpUserGuide()
{
    wxMessageBox("Help->User's Guide");
}
void MainFrame::DoHelpLibraryRef()
{
    wxMessageBox("Help->Library Reference");
}
void MainFrame::DoHelpAbout()
{
    wxMessageBox(wxString::Format("SigFlow FPGA\n%s", wxVERSION_STRING),
        wxT("About SigFlow"), wxOK | wxICON_INFORMATION, this);
}


void MainFrame::OnOpenFileFromTree(wxCommandEvent& evt) {
    wxString path = evt.GetString();
    if (!wxFileExists(path)) {
        wxMessageBox("The selected file no longer exists.", "Open File", wxOK | wxICON_WARNING, this);
        return;
    }

    FileNode* fn = sigTree->GetFileNode(sigflow::platform::Utf8String(path));
    if (!fn) {
        wxMessageBox("The selected file is not a parsed Verilog source in this project.",
                     "Open File", wxOK | wxICON_WARNING, this);
        return;
    }

    // 先保存或放弃当前画布；确认后才改变编辑器、树和画布的共同状态。
    if (!m_canvas->SaveOrNotWindow()) {
        return;
    }

    const auto mapIt = maps.find(path);
    const std::unordered_map<std::uint64_t, std::tuple<int, int>> emptyMap;
    if (!m_verilogMgr->SetFileNode(fn, mapIt != maps.end() ? mapIt->second : emptyMap)) {
        return;
    }

    m_currentFilePath = path;
    m_sigFlowTreePanel->SetFileNode(fn);
    m_canvas->SetFileNode(fn);
    
    RefreshTitle();
}


void MainFrame::OnUndoStackChanged()
{
    wxMenuBar* bar = GetMenuBar();
    if (!bar) return;

    wxMenu* editMenu = bar->GetMenu(1);      // Edit �˵�
    if (!editMenu) return;

    wxMenuItem* undoItem = editMenu->FindItem(wxID_UNDO);
    if (undoItem)
    {

    }

}

void MainFrame::OnClose(wxCloseEvent& event) {
    if (!event.CanVeto()) {
        event.Skip();
        return;
    }

    // 同时考虑文本编辑器和画布，避免只保存其中一个就退出。
    const bool editorModified = m_verilogEditor && m_verilogEditor->GetModify();
    const bool canvasModified = m_canvas && m_canvas->HasUnsavedChanges();
    if (!editorModified && !canvasModified) {
        event.Skip();
        return;
    }

    // 1. �����ļ���
    wxString fileName = m_currentFilePath.IsEmpty()
        ? wxString("Untitled")
        : wxFileName(m_currentFilePath).GetFullName();

    // 2. ʹ�� wxMessageDialog ԭ���Ի��򣨽�����������ť��
    // ȥ��ͼ����ز���������Ĭ�ϵ� wxICON_QUESTION����ѡ��
    wxMessageDialog dialog(this,
        wxString::Format("What should happen to your unsaved changes to %s?", fileName),
        "Confirm Close",
        wxYES_NO | wxCANCEL | wxYES_DEFAULT); // ������������ť������

    // 3. ������ť�߼�
    int result = dialog.ShowModal();
    switch (result) {
    case wxID_YES:
        if (canvasModified && !m_canvas->SaveModifiedCanvases()) {
            return;
        }
        if (editorModified) {
            const bool saved = m_currentFilePath.IsEmpty() ? DoFileSaveAs() : DoFileSave();
            if (!saved) {
                return;
            }
        }
        event.Skip(); // �����رմ���
        break;
    case wxID_NO:
        event.Skip(); // �����رմ��ڣ������棩
        break;
    case wxID_CANCEL:
        // ��ִ�� Skip()����ֹ���ڹر�
        break;
    }
}

// 在 MainFrame 中实现
void MainFrame::RefreshTitle() {
    wxString title = "SigFlow";
    if (m_projectName.IsEmpty()) {
        SetTitle(title + " [no project]");
        return;
    }

    title += " [" + m_projectName;

    // 只有确实打开了文件、并且能相对项目根求值成功时，才把相对路径并进标题。
    // 旧实现无条件对 m_currentFilePath 调 MakeRelativeTo(m_currentProjectPath)：
    // 未打开任何文件时 m_currentFilePath 为空，wxFileName 会按**当前工作目录**解析，
    // 于是标题变成类似 "SigFlow [Linux2.0/../../C/CMake_SigFlow/]" 的怪字符串。
    if (!m_currentFilePath.IsEmpty()) {
        wxFileName fileObj(m_currentFilePath);
        const wxString relative = fileObj.MakeRelativeTo(m_currentProjectPath)
            ? fileObj.GetFullPath() : wxString();
        if (!relative.IsEmpty()) {
            title += wxFileName::GetPathSeparator() + relative;
        }
    }

    title += "]";
    SetTitle(title);
}


void MainFrame::OnSFNodeActivated(wxCommandEvent& event) {
    SigTreeNode* node = static_cast<SigTreeNode*>(event.GetClientData());
    if (node && m_sfnPropertyPanel) {
        m_sfnPropertyPanel->LoadNode(node);
    }
    if (node && node->type == SigTreeNodeType::Signal && m_wavePanel) {
        const auto* signal = static_cast<const SignalNode*>(node);
        if (!m_wavePanel->AddSignalByName(signal->identifier)) {
            SetStatusText(wxString::Format("Waveform signal not found: %s",
                                           wxString::FromUTF8(signal->identifier.c_str())), 0);
        }
    }
}
void MainFrame:: OnSFTreeChanged(wxCommandEvent& event) {
    m_sigFlowTreePanel->Fresh();
    m_sfnPropertyPanel->Fresh();
    m_canvas->Refresh();
}

void MainFrame::OnSFNodeAdded(wxCommandEvent& event) {
    OnSFTreeChanged(event);
    m_canvas->SigFlowNodeAdded(static_cast<SigTreeNode*>(event.GetClientData()));
    m_verilogMgr->SigFlowNodeAdded(static_cast<SigTreeNode*>(event.GetClientData()));
}

void MainFrame::OnSFNodeDeleted(wxCommandEvent& event) {
    OnSFTreeChanged(event);
    m_canvas->SigFlowNodeDeleted(static_cast<SigTreeNode*>(event.GetClientData()));
}

void MainFrame::OnSFNodeChanged(wxCommandEvent& event) {
    OnSFTreeChanged(event);
    m_canvas->SigFlowNodeChanged(static_cast<SigTreeNode*>(event.GetClientData()));
}



void MainFrame::PropertyLoadNode(SigTreeNode* node) {
    m_sfnPropertyPanel->LoadNode(node);
}




// ============================================================================
// Verilator 仿真接口实现
// ============================================================================

// 从 sigflow.project 读取编译配置
bool MainFrame::LoadProjectConfig(const wxString& projectPath, 
                                   wxString& outTopModule,
                                   std::vector<wxString>& outSourceFiles)
{
    const wxString projectDirectory = NormalizeProjectDirectoryPath(projectPath);
    wxString configPath =JoinPath(projectDirectory, "sigflow.project");
    
    if (!wxFileExists(configPath)) {
        SIGFLOW_LOG("sigflow.project not found\n");
        return false;
    }
    
    // 读取文件内容
    wxFile file(configPath, wxFile::read);
    if (!file.IsOpened()) {
        SIGFLOW_LOG("Failed to open sigflow.project\n");
        return false;
    }
    
    wxString jsonContent;
    file.ReadAll(&jsonContent);
    file.Close();
    
    // 解析 JSON
    Json::Value root;
    Json::CharReaderBuilder builder;
    std::string errors;
    
    std::string jsonStr = jsonContent.ToUTF8().data();
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    
    if (!reader->parse(jsonStr.c_str(), jsonStr.c_str() + jsonStr.size(), &root, &errors)) {
        SIGFLOW_LOG(("JSON parse error: " + errors + "\n").c_str());
        return false;
    }
    
    // 读取 top_module
    if (root.isMember("build") && root["build"].isMember("top_module")) {
        const Json::Value& topModules = root["build"]["top_module"];
        if (topModules.isArray() && !topModules.empty()) {
            outTopModule = wxString::FromUTF8(topModules[0].asString());
            SIGFLOW_LOG(("Top module from config: " + outTopModule.ToStdString() + "\n").c_str());
        }
    }
    
    // 读取 source_files
    if (root.isMember("paths") && root["paths"].isMember("source_files")) {
        const Json::Value& sources = root["paths"]["source_files"];
        if (sources.isArray()) {
            for (const auto& src : sources) {
                wxString relPath = wxString::FromUTF8(src.asString());
                    wxString fullPath = JoinPath(projectDirectory, relPath);
                // 将正斜杠转换为反斜杠
                    fullPath.Replace(wxUniChar('/'), sigflow::platform::PathSeparator());
                outSourceFiles.push_back(fullPath);
                SIGFLOW_LOG(("Source file: " + fullPath.ToStdString() + "\n").c_str());
            }
        }
    }
    
    // 读取 library_files
    if (root.isMember("paths") && root["paths"].isMember("library_files")) {
        const Json::Value& libs = root["paths"]["library_files"];
        if (libs.isArray()) {
            for (const auto& lib : libs) {
                wxString relPath = wxString::FromUTF8(lib.asString());
                if (!relPath.IsEmpty()) {
                wxString fullPath = JoinPath(projectDirectory, relPath);
                fullPath.Replace(wxUniChar('/'), sigflow::platform::PathSeparator());
                    outSourceFiles.push_back(fullPath);
                    SIGFLOW_LOG(("Library file: " + fullPath.ToStdString() + "\n").c_str());
                }
            }
        }
    }
    
    return !outTopModule.IsEmpty() && !outSourceFiles.empty();
}

void MainFrame::OpenVirtualBoard()
{
    if(auto source=m_virtualController->Source()){m_wavePanel->UseLiveTrace(source);m_virtualSourceSeen=source;}
    if(m_designBoardTabs)m_designBoardTabs->SetSelection(1);
    if(m_faultInjectionPanel && m_bottomNotebook){
        auto page=m_bottomNotebook->GetPageIndex(m_faultInjectionPanel);if(page!=wxNOT_FOUND)m_bottomNotebook->SetSelection(page);
    }
    SetPaneVisible("bottom_tabs",true);m_auiMgr.Update();
}

void MainFrame::PopOutVirtualBoard()
{
    if(!m_virtualBoardPanel || !m_designBoardTabs)return;
    // 已弹出时仅置前；回归由浮动窗的“回到主窗口”或关闭触发。
    if(m_virtualBoardFloatFrame){m_virtualBoardFloatFrame->Raise();return;}
    auto source=m_virtualController->Source();
    if(source){m_wavePanel->UseLiveTrace(source);m_virtualSourceSeen=source;}
    m_virtualBoardFloatFrame=sigflow::virtual_lab::VirtualBoardFloatFrame::PopOut(m_designBoardTabs,m_virtualBoardPanel,wxString::FromUTF8("SigFlow · 虚拟实验箱"));
    if(m_virtualBoardFloatFrame)m_virtualBoardFloatFrame->SetReturnHandler([this]{m_virtualBoardFloatFrame=nullptr;});
}

void MainFrame::ShowFpgaToolWindow(FpgaToolPage page)
{
    if (!m_fpgaToolWindow) return;
    if (m_composer) {
        m_fpgaToolWindow->SetCoreJobService(
            &m_composer->JobService(),
            wxString::FromUTF8(m_composer->JobServiceRoot().c_str()));
    }
    m_fpgaToolWindow->SetProjectContext(m_currentProjectPath, m_activeYosysJobId);
    m_fpgaToolWindow->ShowPage(page);
}

