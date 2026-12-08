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
#include <wx/display.h>  // T-660：wxDisplay / wxDisplay::GetClientArea（工作区校验 PLT-010）
#include "ui/UiFocusTrace.h"
#include "ui/UiToolBarKeyboard.h"
#include "CanvasPanel.h"  // T-340：状态栏需要读取当前画布的 Grid / Zoom（CMP-072）
#include "ui/EditorChrome.h"
#include "ui/UiLayoutPicker.h"
#include "ISigPlugin.h"
#include "eda-core/Toolchain.h"
#include "eda-platform/Platform.h"
#include "eda-platform/Sha256.h"
#include <eda/api/toolchain.hpp>
#include <filesystem>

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
#include "jobs/JobRunner.h"
#include "jobs/JobOutputPump.h"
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

namespace {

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

struct FpgaProjectOptions {
    wxString targetProfileId;
    wxString yosysPath;
    wxString yosysStrategy = "baseline";
    int yosysTimeLimitSec = 0;
    size_t yosysMemoryLimitBytes = 0;
    size_t yosysLogLimitBytes = 0;
    wxString nextpnrPath;
    std::vector<wxString> nextpnrArgs;
    wxString gowinPackPath;
    std::vector<wxString> gowinPackArgs;
    wxString openFpgaLoaderPath;
    std::vector<wxString> openFpgaLoaderArgs;
};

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
                    std::function<void(int)> onTerminate = {},
                    FpgaToolProcess::CompletionCallback onComplete = nullptr)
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

} // namespace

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

enum {
    ID_SIDEBAR_START = wxID_HIGHEST + 1000, // 从一个安全的数字开始


    ID_PROJ,
    ID_FLOW,
    ID_TBOX,
    ID_OTHER_TOOL,

    ID_TB_NEW,
    ID_TB_OPEN,
    ID_TB_SAVE,
    ID_TB_RECLAIM,
    ID_TB_START,
    ID_TB_STOP,
    ID_TB_SYNTHESIZE,

    // Appended (never inserted) so every pre-existing id keeps its value.
    ID_AGENT,
};

MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, "SigFlow"),
    snap_version(0),               // 初始化
    m_isModified(false),
    m_verilogEditor(nullptr),       // 先置空
    m_analysisCenter(nullptr),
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

    // 异步IDE分析
    m_analysisCenter = new AsyncAnalysisCenter(this);
    this->Bind(EVT_ANALYSIS_COMPLETE, &MainFrame::OnAnalysisComplete, this);

    // 项目树面板
    m_projectTreePanel = new ProjectTreePanel(this);
    // 监听项目加载事件，及时把路径传给插件
    this->Bind(EVT_PROJECT_LOADED, [this](wxCommandEvent& evt) {
        wxString projectPath = evt.GetString();

        // 原有逻辑（别动）
        ISigPlugin* p = m_composer ? m_composer->LegacyAssistant() : nullptr;
        if (p) {
            p->SetProjectRoot(std::string(projectPath.ToUTF8().data()));
        }

        // ✅ 新增：传给 WavePanel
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
        std::string gatewayError;
        if (m_agentGateway->Start(gatewayError)) {
            m_agentGateway->RunAsync();
            // M3：UI 审批与 Agent 执行共享同一个 Core Gateway Job 链路。
            // 这里仅保存进程内的双 token 客户端；授权服务本身不依赖 wx，
            // 因而计划哈希、grant、幂等、观察和取消不会在界面层复制一套语义。
            eda::agent::CoreGatewayClient::Config coreGatewayClientConfig;
            coreGatewayClientConfig.host = "127.0.0.1";
            coreGatewayClientConfig.port = m_agentGateway->Port();
            coreGatewayClientConfig.agentToken = gatewayToken;
            coreGatewayClientConfig.uiToken = gatewayConfig.uiToken;
            m_agentAuthorization = std::make_unique<eda::agent::UiAuthorizationService>(
                std::move(coreGatewayClientConfig));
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

    // 如果插件存在，优先把当前打开的项目路径传递给插件（若 ProjectTreePanel 已加载项目）
    ISigPlugin* pDeepSeek = m_composer ? m_composer->LegacyAssistant() : nullptr;
    if (pDeepSeek) {
        wxString projRoot = m_projectTreePanel->GetProjectRoot();
        if (!projRoot.IsEmpty()) {
            pDeepSeek->SetProjectRoot(std::string(projRoot.ToUTF8().data()));
        }
    }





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
            DoSimReset();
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
    if (pDeepSeek) {
        wxPanel* aiPanel = pDeepSeek->CreatePanel(rightNotebook);
        rightNotebook->AddPage(aiPanel, "DeepSeek Assistant");
    }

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

    // RV-T04 / SidePanel host adapter: the DeepSeek plugin owns its child
    // windows, but the rounded right-region host owns the surrounding visual
    // contract.  Flatten only this plugin page's native list/text container
    // chrome so a white rectangular child cannot sit inside the rounded card.
    auto flattenDeepSeekPage = [&colours](wxWindow* page) {
        if (page == nullptr) {
            return;
        }
        page->SetBackgroundColour(colours.bgPanel);
        std::vector<wxWindow*> stack{ page };
        while (!stack.empty()) {
            wxWindow* current = stack.back();
            stack.pop_back();
            for (wxWindow* child : current->GetChildren()) {
                if (auto* list = dynamic_cast<wxListBox*>(child)) {
                    list->SetWindowStyleFlag((list->GetWindowStyleFlag() & ~wxBORDER_MASK) |
                                             wxBORDER_NONE);
                    list->SetBackgroundColour(wxColour(255, 255, 255));
                    list->SetForegroundColour(colours.text1);
                } else if (auto* text = dynamic_cast<wxTextCtrl*>(child)) {
                    text->SetWindowStyleFlag((text->GetWindowStyleFlag() & ~wxBORDER_MASK) |
                                             wxBORDER_NONE);
                    text->SetBackgroundColour((text->GetWindowStyleFlag() & wxTE_MULTILINE) != 0
                                                  ? colours.bgPanel
                                                  : colours.sunkenOnPanel);
                    text->SetForegroundColour(colours.text1);
                } else if (auto* line = dynamic_cast<wxStaticLine*>(child)) {
                    line->SetBackgroundColour(colours.strokeOnPanel);
                } else if (auto* button = dynamic_cast<wxButton*>(child)) {
                    button->SetBackgroundColour(colours.strongOnPanel);
                    button->SetForegroundColour(colours.text1);
                } else {
                    child->SetBackgroundColour(colours.bgPanel);
                }
                child->Refresh(false);
                stack.push_back(child);
            }
        }
    };
    if (auto* rightBook = dynamic_cast<wxAuiNotebook*>(
            paneContent(m_auiMgr.GetPane("right_sidebar").window))) {
        for (size_t i = 0; i < rightBook->GetPageCount(); ++i) {
            if (rightBook->GetPageText(i) == "DeepSeek Assistant") {
                flattenDeepSeekPage(rightBook->GetPage(i));
                break;
            }
        }
    }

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
    for (const std::shared_ptr<JobRunHandle>& handle : m_jobRuns) {
        if (handle) handle->Join();
    }
    m_jobRuns.clear();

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
        m_agentWorkspace->SetReportSelectionHandler([this] {
            if (!m_agentWorkspace || !m_agentGateway || !m_agentAuthorization || m_agentProjectId.empty() ||
                m_agentJobsProbe.valid() ||
                (m_teachingSession && (m_teachingSession->busy() || m_teachingSession->HasTeachingRun()))) return;
            eda::agent::ProjectSnapshotState state;
            if (!m_agentGateway->ProjectState(m_agentProjectId, state) || state.request.currentRevision.empty()) return;
            m_agentJobsProject = m_agentProjectId;
            m_agentJobsRevision = state.request.currentRevision;
            const auto config = m_agentAuthorization->gateway().config();
            const auto project = m_agentJobsProject;
            m_agentJobsProbe = std::async(std::launch::async, [config, project] {
                return eda::agent::CoreGatewayClient(config).ListJobs(project);
            });
            m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("正在读取当前工程的报告。"));
        });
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

void MainFrame::OnAgentEventTimer(wxTimerEvent& event)
{
    if (m_agentGateway) {
        m_agentGateway->PollJobEvents();
        // NG-08：快照保留调度。内部按 5 分钟节流，因此可以跟着 500 ms 定时器一起调用；
        // 活跃 Job/grant 引用与当前 revision 的快照由 Gateway 固定保留。
        m_agentGateway->RunSnapshotRetention(20, 7ull * 24ull * 3600ull);
        if (m_agentContextPending) RefreshAgentDesignContext();
    }
    if (m_agentSidecar) m_agentSidecar->Tick();
    PollAgentCapabilities();
    PollAgentJobs();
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
        !m_teachingSession->HasTeachingRun() && !m_agentJobsProbe.valid());
}

void MainFrame::PollAgentJobs()
{
    if (!m_agentJobsProbe.valid() ||
        m_agentJobsProbe.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
    eda::agent::CoreGatewayClient::Response response;
    try { response = m_agentJobsProbe.get(); }
    catch (const std::exception&) {
        if (m_agentWorkspace) m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("读取报告失败，请重试。"));
        return;
    }
    eda::agent::ProjectSnapshotState state;
    if (!m_agentWorkspace || !m_agentGateway || m_agentProjectId != m_agentJobsProject ||
        !m_agentGateway->ProjectState(m_agentProjectId, state) ||
        state.request.currentRevision != m_agentJobsRevision) return;
    if (!response.ok() || !response.data().contains("jobs") || !response.data()["jobs"].is_array()) {
        m_agentWorkspace->SetWorkflowFeedback(wxString::FromUTF8("读取报告失败，请重试。"));
        return;
    }
    // 终态报告选择：过滤口径在纯 C++ 模型里（成功/失败/超时/取消/拒绝都可被选择，
    // 只接受当前 revision + 支持的 EDA 能力 + 合法 job_id）。这里只负责渲染与二次校验；
    // 报告内容本身仍由教学服务核验，宿主不读取、不改写任何报告正文。
    const auto entries = agent::gui::reports::SelectTerminalJobs(
        response.data(), m_agentJobsProject, m_agentJobsRevision);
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
    if (m_agentProjectId != m_agentJobsProject || !m_agentGateway->ProjectState(m_agentProjectId, state) ||
        state.request.currentRevision != m_agentJobsRevision ||
        (m_teachingSession && (m_teachingSession->busy() || m_teachingSession->HasTeachingRun()))) return;
    m_agentEvidenceJob = job;
    m_agentEvidenceProject = m_agentJobsProject;
    m_agentEvidenceRevision = m_agentJobsRevision;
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
}
#endif

void MainFrame::ReapJobRuns()
{
    m_jobRuns.erase(std::remove_if(m_jobRuns.begin(), m_jobRuns.end(),
        [](const std::shared_ptr<JobRunHandle>& handle) {
            if (!handle || !handle->IsFinished()) return false;
            handle->Join();
            return true;
        }), m_jobRuns.end());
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
    wxMessageBox(wxString::Format("MyLogisim\n%s", wxVERSION_STRING),
        wxT("About"), wxOK | wxICON_INFORMATION, this);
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

void MainFrame::OnAnalysisComplete(wxThreadEvent& event) {
    AnalysisResult result = event.GetPayload<AnalysisResult>();

    
    // 交给分析模块
    //AnalyzeDelta(L, delta.ToStdString());

    if (result.linted) {
        m_verilogEditor->VisualFeedBack(result.lint);
        if (m_editorChrome) m_editorChrome->SetDocument(m_verilogEditor->GetCurrentPath(), "Verilog", true);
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
                            const std::vector<wxString> args = { wxT("-d"), targetProfile.family, wxT("-o"), fsPath, pnrPath };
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
    if (m_composer && sigflow::Composer::UseJobService()) {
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

    SynthesisJobRequest jobRequest;
    jobRequest.projectPath = m_currentProjectPath;
    jobRequest.sourceFiles = sourceFiles;
    jobRequest.topModule = topModule;
    jobRequest.targetProfileId = targetProfile.id;
    jobRequest.targetProfileVersion = targetProfile.version;
    jobRequest.strategyId = strategyInfo.id;
    jobRequest.strategyVersion = strategyInfo.version;
    jobRequest.retryOf = m_pendingYosysRetryOf;
    m_pendingYosysRetryOf.clear();
    FpgaSynthesisJobService jobService;
    SynthesisJob job;
    if (!jobService.CreateSynthesisJob(jobRequest, job, optionsError) ||
        !jobService.Transition(m_currentProjectPath, job.id, SynthesisJobState::Validating,
                               "Project configuration and runtime validation started.", 0, optionsError)) {
        wxMessageBox(optionsError, "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }
    const SynthesisJobPaths jobPaths = FpgaSynthesisJobService::GetPaths(m_currentProjectPath, job.id);

    const wxString jobJsonPath = JoinPath(jobPaths.artifacts, topModule + ".json");
    FpgaYosysScriptRequest scriptRequest;
    scriptRequest.sourceFiles = sourceFiles;
    scriptRequest.topModule = topModule;
    scriptRequest.targetProfile = targetProfile;
    scriptRequest.strategy = strategy;
    scriptRequest.outputJsonPath = jobJsonPath;
    const FpgaYosysScriptResult scriptResult = FpgaYosysScriptGenerator().Generate(scriptRequest);
    if (!scriptResult.success) {
        jobService.Transition(m_currentProjectPath, job.id, SynthesisJobState::Failed,
                              "Unable to generate the controlled Yosys script.", -1, optionsError);
        SaveYosysDiagnosticReport(jobPaths, job.id, "Failed", strategyInfo.id, wxEmptyString,
                                  jobJsonPath, 0, scriptResult.errorMessage);
        wxMessageBox("Unable to generate the controlled Yosys script:\n" + scriptResult.errorMessage,
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    const wxString scriptPath =JoinPath(jobPaths.scripts, "run_yosys.ys");
    if (!WriteUtf8File(scriptPath, scriptResult.script)) {
        jobService.Transition(m_currentProjectPath, job.id, SynthesisJobState::Failed,
                              "Unable to write the Yosys script.", -1, optionsError);
        SaveYosysDiagnosticReport(jobPaths, job.id, "Failed", strategyInfo.id, wxEmptyString,
                                  jobJsonPath, 0, "无法写入受控 Yosys 脚本。\n");
        wxMessageBox("Unable to write the Yosys script:\n" + scriptPath,
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    const wxString runtimeManifestPath =JoinPath(jobPaths.reports, "runtime-manifest.json");
    wxString manifestError;
    if (!WriteYosysRuntimeManifest(runtimeReport, runtimeManifestPath, manifestError)) {
        SaveYosysDiagnosticReport(jobPaths, job.id, "Failed", strategyInfo.id, wxEmptyString,
                                  jobJsonPath, 0, manifestError);
        wxMessageBox(manifestError, "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }
    if (!jobService.Transition(m_currentProjectPath, job.id, SynthesisJobState::Queued,
                               "Yosys process queued.", 0, optionsError) ||
        !jobService.Transition(m_currentProjectPath, job.id, SynthesisJobState::Running,
                               "Yosys process started.", 0, optionsError)) {
        SaveYosysDiagnosticReport(jobPaths, job.id, "Failed", strategyInfo.id, wxEmptyString,
                                  jobJsonPath, 0, optionsError);
        wxMessageBox(optionsError, "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    const wxString projectPath = m_currentProjectPath;
    const wxString jobId = job.id;
    const wxString artifactManifestPath = JoinPath(jobPaths.artifacts, topModule + ".manifest.json");
    const wxString legacyJsonPath = JoinPath(yosysDirectory, topModule + ".json");
    const wxString strategyId = strategyInfo.id;
    YosysExecutor::Config executionConfig;
    executionConfig.workingDirectory = jobPaths.root;
    executionConfig.timeLimitSec = options.yosysTimeLimitSec;
    executionConfig.memoryLimitBytes = options.yosysMemoryLimitBytes;
    executionConfig.logSizeLimit = options.yosysLogLimitBytes;
    executionConfig.combinedLogPath =JoinPath(jobPaths.logs, "yosys.combined.log");

    if (m_terminalCtrl) {
        m_terminalCtrl->BeginProcessOutput("[Yosys] started\nCommand: " + yosysExecutable +
            " \"-s\" \"" + scriptPath + "\"\nWorking directory: " + jobPaths.root +
            "\nCombined log: " + executionConfig.combinedLogPath + "\n");
    }

    const wxWeakRef<MainFrame> frame(this);
    const auto synthesisStart = std::chrono::steady_clock::now();
    m_activeYosysJobId = jobId;
    if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
        m_fpgaToolWindow->SetProjectContext(m_currentProjectPath, m_activeYosysJobId);
        m_fpgaToolWindow->RefreshSynthesisJobs();
    }
    m_yosysExecutor = std::make_unique<YosysExecutor>();
    const bool started = m_yosysExecutor->Execute(
        yosysExecutable, { "-s", scriptPath }, executionConfig,
        [frame](YosysExecutor::OutputStream stream, const wxString& text) {
            if (wxTheApp) {
                wxTheApp->CallAfter([frame, stream, text] {
                    MainFrame* callbackFrame = frame.get();
                    if (!callbackFrame || !callbackFrame->m_terminalCtrl) {
                        return;
                    }
                    const wxString prefix = stream == YosysExecutor::OutputStream::StdErr
                        ? wxString("[Yosys stderr] ") : wxString();
                    callbackFrame->m_terminalCtrl->AppendProcessOutput(prefix + text);
                });
            }
        },
        [frame, projectPath, jobId, jobJsonPath, artifactManifestPath, legacyJsonPath, topModule,
         strategyId, synthesisStart]
        (const YosysExecutor::Result& result) {
            const YosysExecutor::Result completedResult = result;
            if (wxTheApp) {
                wxTheApp->CallAfter([frame, projectPath, jobId, jobJsonPath, artifactManifestPath,
                                  legacyJsonPath, topModule, strategyId, synthesisStart, completedResult] {
                    MainFrame* callbackFrame = frame.get();
                    if (!callbackFrame) {
                        return;
                    }

                    FpgaSynthesisJobService completedJobService;
                    wxString updateError;
                    SynthesisJobState finalState = SynthesisJobState::Failed;
                    wxString finalMessage;
                    switch (completedResult.reason) {
                    case YosysExecutor::CompletionReason::Cancelled:
                        finalState = SynthesisJobState::Cancelled;
                        finalMessage = "Yosys process was cancelled.";
                        break;
                    case YosysExecutor::CompletionReason::TimedOut:
                        finalState = SynthesisJobState::TimedOut;
                        finalMessage = "Yosys process exceeded its configured time limit.";
                        break;
                    case YosysExecutor::CompletionReason::NonZeroExit:
                        finalMessage = wxString::Format("Yosys exited with code %d.", completedResult.exitCode);
                        break;
                    case YosysExecutor::CompletionReason::LaunchFailed:
                        finalMessage = "Yosys process could not be started.";
                        break;
                    case YosysExecutor::CompletionReason::Success: {
                        if (!completedResult.combinedLogWritten) {
                            finalMessage = "Yosys completed, but its combined log could not be written.";
                            break;
                        }
                        if (!completedJobService.Transition(projectPath, jobId,
                                                            SynthesisJobState::ValidatingArtifact,
                                                            "Yosys completed; validating JSON artifact.",
                                                            completedResult.exitCode, updateError)) {
                            finalMessage = updateError;
                            break;
                        }

                        ArtifactValidator validator;
                        NetlistArtifactReport artifactReport;
                        const bool isValid = validator.ValidateYosysJson(jobJsonPath, topModule, artifactReport);
                        wxString manifestError;
                        if (!validator.WriteManifest(artifactManifestPath, artifactReport, manifestError)) {
                            finalMessage = "Unable to persist JSON artifact validation report: " + manifestError;
                            break;
                        }
                        if (!isValid) {
                            finalMessage = artifactReport.message;
                            break;
                        }
                        if (!wxCopyFile(jobJsonPath, legacyJsonPath, true)) {
                            finalMessage = "Yosys JSON artifact was valid but could not be published to the compatibility path.";
                            break;
                        }
                        finalState = SynthesisJobState::Succeeded;
                        finalMessage = "JSON artifact validated and published to the compatibility path.";
                        break;
                    }
                    }

                    const SynthesisJobPaths completedPaths =
                        FpgaSynthesisJobService::GetPaths(projectPath, jobId);
                    const int durationMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - synthesisStart).count());
                    YosysLogRecord report = FpgaYosysLogParser().Parse(completedResult.combinedLog);
                    report.jobId = jobId;
                    report.status = ToString(finalState);
                    report.strategy = strategyId;
                    report.durationMs = durationMs;
                    report.combinedLogPath =JoinPath(completedPaths.logs, "yosys.combined.log");
                    report.stdoutLogPath =JoinPath(completedPaths.logs, "yosys.stdout.log");
                    report.stderrLogPath =JoinPath(completedPaths.logs, "yosys.stderr.log");
                    report.artifactPath = jobJsonPath;
                    report.jobManifestPath = completedPaths.manifest;
                    report.inputManifestPath =JoinPath(completedPaths.inputs, "file-list.json");
                    report.runtimeManifestPath =JoinPath(completedPaths.reports, "runtime-manifest.json");
                    report.scriptPath =JoinPath(completedPaths.scripts, "run_yosys.ys");
                    report.artifactManifestPath = artifactManifestPath;
                    if (!finalMessage.IsEmpty() && report.rootCause.IsEmpty() &&
                        finalState != SynthesisJobState::Succeeded) {
                        report.rootCause = "YOSYS_EXECUTION_FAILURE";
                        report.rootSuggestion = finalMessage;
                    }
                    wxString reportError;
                    if (!FpgaYosysReport::Save(report,JoinPath(completedPaths.reports, "synthesis.analysis.json"),JoinPath(completedPaths.reports, "synthesis.summary.md"),
                                                reportError)) {
                        finalState = SynthesisJobState::Failed;
                        finalMessage = "Unable to write Yosys analysis report: " + reportError;
                    }
                    completedJobService.Transition(projectPath, jobId, finalState, finalMessage,
                                                   completedResult.exitCode, updateError);
                    if (callbackFrame->m_terminalCtrl) {
                        callbackFrame->m_terminalCtrl->FinishProcessOutput(
                            FpgaYosysReport::GenerateSummary(report));
                    }
                    callbackFrame->SetStatusText(finalState == SynthesisJobState::Succeeded
                        ? "Yosys synthesis completed" : "Yosys synthesis did not complete");
                    if (callbackFrame->m_projectTreePanel) {
                        callbackFrame->m_projectTreePanel->RefreshTree();
                    }
                    if (callbackFrame->m_activeYosysJobId == jobId) {
                        callbackFrame->m_activeYosysJobId.clear();
                    }
                    if (callbackFrame->m_fpgaToolWindow && callbackFrame->m_fpgaToolWindow->IsShown()) {
                        callbackFrame->m_fpgaToolWindow->SetProjectContext(
                            projectPath, callbackFrame->m_activeYosysJobId);
                        callbackFrame->m_fpgaToolWindow->RefreshSynthesisJobs();
                    }
                });
            }
        });
    if (!started) {
        jobService.Transition(m_currentProjectPath, job.id, SynthesisJobState::Failed,
                              "Unable to start Yosys process.", -1, optionsError);
        SaveYosysDiagnosticReport(jobPaths, job.id, "Failed", strategyInfo.id, wxEmptyString,
                                  jobJsonPath, 0, "无法启动 Yosys 进程。\n");
        m_activeYosysJobId.clear();
        m_yosysExecutor.reset();
        if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
            m_fpgaToolWindow->SetProjectContext(m_currentProjectPath, m_activeYosysJobId);
            m_fpgaToolWindow->RefreshSynthesisJobs();
        }
        if (m_terminalCtrl) {
            m_terminalCtrl->FinishProcessOutput("[Yosys] failed to start.");
        }
        wxMessageBox("Unable to start Yosys. Check the configured executable path.",
                     "FPGA Synthesis", wxOK | wxICON_ERROR, this);
        return;
    }

    SetStatusText("Yosys synthesis started");
    if (m_projectTreePanel) {
        m_projectTreePanel->RefreshTree();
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

    // ── 创建 Nextpnr job ──
    NextpnrJob routeJob;
    wxString routeJobId;
    {
        NextpnrJobService jobService;
        NextpnrJobRequest jobRequest;
        jobRequest.projectPath = m_currentProjectPath;
        jobRequest.topModule = topModule;
        jobRequest.targetProfileId = options.targetProfileId;
        jobRequest.retryOf = m_pendingNextpnrRetryOf;
        jobRequest.jsonPath = yosysJson;
        jobRequest.cstPath = configuredCstPath;
        jobRequest.deviceName = targetProfile.device;
        jobRequest.familyName = targetProfile.family;
        m_pendingNextpnrRetryOf.clear();

        wxString jobError;
        if (jobService.Create(jobRequest, routeJob, jobError)) {
            routeJobId = routeJob.id;
            m_activeNextpnrJobId = routeJobId;
            if (m_fpgaToolWindow) m_fpgaToolWindow->SetRouteActiveJob(routeJobId);
            jobService.Transition(m_currentProjectPath, routeJobId, NextpnrJobState::Validating,
                                  "Validating nextpnr inputs.", 0, jobError);
        }
    }

    // ── 使用 NextpnrExecutor 做校验和参数构建 ──
    m_nextpnrExecutor = std::make_unique<NextpnrExecutor>();
    NextpnrExecuteRequest req;
    req.projectPath = m_currentProjectPath;
    req.topModule = topModule;
    req.jsonPath = yosysJson;
    req.configuredCstPath = configuredCstPath;
    req.deviceName = targetProfile.device;
    req.familyName = targetProfile.family;
    req.executablePath = nextpnrExecutable;
    req.outputDirectory = nextpnrDirectory;

    wxString prepError;
    if (!m_nextpnrExecutor->Prepare(req, prepError)) {
        if (!routeJobId.IsEmpty()) {
            wxString ignoreError;
            NextpnrJobService().Transition(m_currentProjectPath, routeJobId,
                NextpnrJobState::Failed, prepError, -1, ignoreError);
        }
        SaveNextpnrDiagnosticReport(m_currentProjectPath, -1, wxEmptyString, prepError);
        wxMessageBox(prepError, wxT("FPGA Place and Route"), wxOK | wxICON_ERROR, this);
        if (m_terminalCtrl) {
            m_terminalCtrl->PrintOutput(wxT("[nextpnr] Blocked: ") + prepError + wxT("\n"));
        }
        m_nextpnrExecutor.reset();
        m_activeNextpnrJobId.clear();
        if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
            m_fpgaToolWindow->SetProjectContext(m_currentProjectPath, wxEmptyString);
        }
        return;
    }

    // ── 构建最终参数列表 ──
    std::vector<wxString> arguments;
    if (options.nextpnrArgs.empty()) {
        arguments = m_nextpnrExecutor->GetArguments();
    } else {
        // 用户自定义参数：做占位符替换，并确保 CST 在列表中
        arguments.reserve(options.nextpnrArgs.size() + 2);
        bool hasCst = false;
        for (auto arg : options.nextpnrArgs) {
            arg.Replace("${yosys_json}", yosysJson);
            arg.Replace("${nextpnr_dir}", nextpnrDirectory);
            if (arg.StartsWith(wxT("cst="))) { hasCst = true; }
            arguments.push_back(arg);
        }
        if (!hasCst) {
            arguments.push_back(wxT("--vopt"));
            arguments.push_back(wxT("cst=") + req.configuredCstPath);
        }
    }

    // ── 配置执行参数 ──
    NextpnrExecutor::Config execConfig;
    execConfig.workingDirectory = nextpnrDirectory;
    execConfig.combinedLogPath =JoinPath(nextpnrDirectory, "nextpnr.combined.log");

    // Transition → Queued → Running
    if (!routeJobId.IsEmpty()) {
        wxString ignoreError;
        NextpnrJobService().Transition(m_currentProjectPath, routeJobId,
            NextpnrJobState::Queued, "Ready to launch.", 0, ignoreError);
        NextpnrJobService().Transition(m_currentProjectPath, routeJobId,
            NextpnrJobState::Running, "Process started.", 0, ignoreError);
    }

    // 在启动进程前先刷新面板，让用户看到 Running 状态
    if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
        m_fpgaToolWindow->RefreshRouteJobs();
    }

    if (m_terminalCtrl) {
        m_terminalCtrl->BeginProcessOutput("nextpnr-himbaechel place and route");
    }

    // 检查用户在初始化阶段是否点了 Cancel
    if (m_routeCancelRequested) {
        if (!routeJobId.IsEmpty()) {
            wxString ignoreError;
            NextpnrJobService().Transition(m_currentProjectPath, routeJobId,
                NextpnrJobState::Cancelled, "Cancelled before process start.", -1, ignoreError);
        }
        m_nextpnrExecutor.reset();
        m_activeNextpnrJobId.clear();
        if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
            m_fpgaToolWindow->RefreshRouteJobs();
        }
        return;
    }

    wxWeakRef<MainFrame> weakSelf(this);
    const wxString capturedJobId = routeJobId;

    const bool started = m_nextpnrExecutor->Execute(
        nextpnrExecutable, arguments, execConfig,
        // OutputCallback — 实时输出到终端
        [this](NextpnrExecutor::OutputStream stream, const wxString& text) {
            wxMutexGuiEnter();
            if (m_terminalCtrl) {
                const wxString prefix =
                    (stream == NextpnrExecutor::OutputStream::StdErr)
                        ? "[nextpnr stderr] " : "";
                m_terminalCtrl->AppendProcessOutput(prefix + text);
            }
            wxMutexGuiLeave();
        },
        // CompletionCallback — 进程结束后做分析（线程安全）
        [weakSelf, capturedJobId](const NextpnrExecutor::Result& execResult) {
            wxTheApp->CallAfter([weakSelf, capturedJobId, execResult] {
                auto self = weakSelf.get();
                if (!self) return;
                if (!self->m_nextpnrExecutor) return;

                // 根据 CompletionReason 确定 job 状态
                NextpnrJobState finalState = NextpnrJobState::Failed;
                wxString finalMessage;
                switch (execResult.reason) {
                case NextpnrExecutor::CompletionReason::Success:
                    finalState = NextpnrJobState::ValidatingArtifact;
                    finalMessage = "Nextpnr process completed.";
                    break;
                case NextpnrExecutor::CompletionReason::NonZeroExit:
                    finalState = NextpnrJobState::Failed;
                    finalMessage = "Nextpnr process exited with non-zero code.";
                    break;
                case NextpnrExecutor::CompletionReason::Cancelled:
                    finalState = NextpnrJobState::Cancelled;
                    finalMessage = "Nextpnr process was cancelled.";
                    break;
                case NextpnrExecutor::CompletionReason::TimedOut:
                    finalState = NextpnrJobState::TimedOut;
                    finalMessage = "Nextpnr process timed out.";
                    break;
                case NextpnrExecutor::CompletionReason::LaunchFailed:
                    finalState = NextpnrJobState::Failed;
                    finalMessage = "Nextpnr process could not be started.";
                    break;
                }

                auto jobResult = self->m_nextpnrExecutor->Finalize(
                    execResult.exitCode, execResult.combinedLog);

                // 产物校验通过才算 Succeeded
                if (finalState == NextpnrJobState::ValidatingArtifact) {
                    finalState = jobResult.succeeded
                        ? NextpnrJobState::Succeeded : NextpnrJobState::Failed;
                }

                // 保存诊断报告到 job 目录
                if (finalState != NextpnrJobState::Succeeded || !jobResult.succeeded) {
                    wxString diagReportPath;
                    if (!capturedJobId.IsEmpty()) {
                        diagReportPath =JoinPath(NextpnrJobService::GetPaths(
                            self->m_currentProjectPath, capturedJobId)
                            .reports, "route.analysis.json");
                    }
                    SaveNextpnrDiagnosticReport(self->m_currentProjectPath,
                        execResult.exitCode, execResult.combinedLog,
                        jobResult.terminalSummary, diagReportPath);
                }

                // 复制报告和日志到 job 目录，供面板打开
                if (!capturedJobId.IsEmpty()) {
                    NextpnrJobPaths jobPaths = NextpnrJobService::GetPaths(
                        self->m_currentProjectPath, capturedJobId);
                    if (wxFileExists(jobResult.analysisJsonPath)) {
                        wxCopyFile(jobResult.analysisJsonPath,JoinPath(jobPaths.reports, "route.analysis.json"));
                    }
                    const wxString combinedLogPath =JoinPath(JoinPath(self->m_currentProjectPath, "nextpnr"), "nextpnr.combined.log");
                    if (wxFileExists(combinedLogPath)) {
                        wxCopyFile(combinedLogPath,JoinPath(jobPaths.logs, "nextpnr.combined.log"));
                    }
                }

                if (!capturedJobId.IsEmpty()) {
                    wxString ignoreError;
                    // 成功时走两步：Running → ValidatingArtifact → Succeeded
                    // 取消/超时/失败直接一步到位
                    if (finalState == NextpnrJobState::Succeeded) {
                        NextpnrJobService().Transition(
                            self->m_currentProjectPath, capturedJobId,
                            NextpnrJobState::ValidatingArtifact,
                            "Validating nextpnr artifact.", 0, ignoreError);
                    }
                    NextpnrJobService().Transition(
                        self->m_currentProjectPath, capturedJobId, finalState,
                        finalMessage, jobResult.exitCode, ignoreError);
                }

                if (self->m_terminalCtrl) {
                    self->m_terminalCtrl->FinishProcessOutput(jobResult.terminalSummary);
                }
                self->m_nextpnrExecutor.reset();
                self->m_activeNextpnrJobId.clear();
                self->SetStatusText(finalState == NextpnrJobState::Succeeded
                    ? "nextpnr place and route completed"
                    : "nextpnr place and route did not complete");
                if (self->m_projectTreePanel) {
                    self->m_projectTreePanel->RefreshTree();
                }
                if (self->m_fpgaToolWindow && self->m_fpgaToolWindow->IsShown()) {
                    self->m_fpgaToolWindow->RefreshRouteJobs();
                }
            });
        });

    if (!started) {
        if (m_terminalCtrl) {
            m_terminalCtrl->FinishProcessOutput("[nextpnr] Failed to start.");
        }
        if (!routeJobId.IsEmpty()) {
            wxString ignoreError;
            NextpnrJobService().Transition(m_currentProjectPath, routeJobId,
                NextpnrJobState::Failed, "Unable to start nextpnr.", -1, ignoreError);
        }
        SaveNextpnrDiagnosticReport(m_currentProjectPath, -1, wxEmptyString,
                                     "Unable to start nextpnr-himbaechel.");
        wxMessageBox("Unable to start nextpnr. Check the configured executable path and arguments.",
                     "FPGA Place and Route", wxOK | wxICON_ERROR, this);
        m_nextpnrExecutor.reset();
        m_activeNextpnrJobId.clear();
        wxTheApp->CallAfter([this]() {
            if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
                m_fpgaToolWindow->RefreshRouteJobs();
            }
        });
        return;
    }

    SetStatusText("nextpnr place and route started");
    if (m_projectTreePanel) {
        m_projectTreePanel->RefreshTree();
    }
    if (m_fpgaToolWindow && m_fpgaToolWindow->IsShown()) {
        m_fpgaToolWindow->RefreshRouteJobs();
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

    PackJobRequest jobRequest;
    jobRequest.projectPath = m_currentProjectPath;
    jobRequest.pnrJsonPath = pnrJsonPath;
    jobRequest.bitstreamPath = bitstreamPath;
    jobRequest.executable = packExecutable;
    jobRequest.device = targetProfile.family;
    jobRequest.arguments = arguments;
    jobRequest.workingDirectory = nextpnrDirectory;

    // M2：教育版手动打包经核心 IJobService 提交，与 Agent 共用 Job/报告来源。
    if (m_composer && sigflow::Composer::UseJobService()) {
        std::string submitError;
        eda::Json packParams{
            {"pnr_json", sigflow::platform::Utf8String(pnrJsonPath)},
            {"device", sigflow::platform::Utf8String(targetProfile.family)},
            {"output", sigflow::platform::Utf8String(bitstreamPath)},
            {"gowin_pack_path", sigflow::platform::Utf8String(packExecutable)}};
        const std::string jobId = m_composer->SubmitJob(
            "pack", sigflow::platform::Utf8String(m_currentProjectPath), packParams, false,
            submitError);
        if (jobId.empty()) {
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), "FPGA Build .fs",
                         wxOK | wxICON_ERROR, this);
            return;
        }
        if (m_buildProgressBar) {
            m_buildProgressBar->BeginOperation(wxT("Apicula gowin_pack"), 0);
            eda::IJobService* service = &m_composer->JobService();
            m_buildProgressBar->SetCancelCallback([service, jobId] {
                service->cancel(jobId, "User cancelled packing.");
            });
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
            if (m_buildProgressBar) {
                m_buildProgressBar->FinishOperation(report.success,
                    report.success ? wxT("Apicula packing completed")
                                   : wxT("Apicula packing failed"));
            }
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
        return;
    }

    ToolJob packJob;
    wxString jobError;
    if (!PackJob().Submit(jobRequest, packJob, jobError)) {
        wxMessageBox(jobError, "FPGA Build .fs", wxOK | wxICON_ERROR, this);
        return;
    }

    m_activeToolJobIds.push_back(packJob.id);

    if (m_buildProgressBar) {
        m_buildProgressBar->BeginOperation(wxT("Apicula gowin_pack"), 0);
    }
    if (m_terminalCtrl) {
        wxString command = "[gowin_pack] Job " + packJob.id + "\nCommand: " + packExecutable;
        for (const wxString& argument : arguments) command += " \"" + argument + "\"";
        m_terminalCtrl->BeginProcessOutput(
            command + "\nWorking directory: " + nextpnrDirectory + "\n");
    }
    const std::shared_ptr<JobOutputPump> packOutput =
        std::make_shared<JobOutputPump>(m_terminalCtrl);
    JobExecutionOptions jobOptions;
    jobOptions.output = [packOutput](const wxString& chunk, bool isError) {
        packOutput->Push(chunk, isError);
    };

    const wxWeakRef<MainFrame> weakSelf(this);
    m_jobRuns.push_back(RunJobAsync(packJob,
        [jobRequest](const ToolJob& job, const JobExecutionOptions& options, JobReport& report,
                     wxString& error) {
            return PackJob().Execute(jobRequest, job, options, report, error);
        },
        jobOptions,
        [weakSelf, packRequest, manifestPath, packOutput](const JobRunOutcome& outcome) {
            auto* self = weakSelf.get();
            if (!self) return;
            self->ReapJobRuns();
            self->m_activeToolJobIds.erase(std::remove(self->m_activeToolJobIds.begin(),
                self->m_activeToolJobIds.end(), outcome.job.id), self->m_activeToolJobIds.end());
            packOutput->Flush();
            FpgaPackService service;
            FpgaPackReport report;
            service.Finalize(packRequest, outcome.report.exitCode, report);
            wxString manifestError;
            const bool manifestWritten = service.WriteManifest(manifestPath, report, manifestError);

            if (self->m_buildProgressBar) {
                self->m_buildProgressBar->FinishOperation(
                    report.success,
                    report.success ? wxT("Apicula packing completed")
                                   : wxT("Apicula packing failed"));
            }
            if (self->m_fpgaToolWindow) {
                self->m_fpgaToolWindow->SetPackResult(
                    report.bitstreamPath, report.success, report.message);
            }
            if (self->m_terminalCtrl) {
                wxString terminalMessage = "[gowin_pack] " + report.message +
                    "\nJob report: " + JobService::GetPaths(outcome.job.request.projectPath,
                        ToolJobType::Pack, outcome.job.id).jobReport +
                    "\nManifest: " + manifestPath + "\n";
                if (!manifestWritten) {
                    terminalMessage += "Manifest write failed: " + manifestError + "\n";
                }
                self->m_terminalCtrl->FinishProcessOutput(terminalMessage);
            }
            self->SetStatusText(report.success ? "Apicula .fs bitstream created"
                                               : "Apicula packing failed");
            if (self->m_projectTreePanel) {
                self->m_projectTreePanel->RefreshTree();
            }
        }));

    if (m_buildProgressBar) {
        const wxString projectPath = m_currentProjectPath;
        const wxString jobId = packJob.id;
        m_buildProgressBar->SetCancelCallback([projectPath, jobId] {
            wxString ignored;
            JobService().Cancel(projectPath, jobId, "User cancelled packing.", ignored);
        });
    }
    SetStatusText("Apicula gowin_pack started");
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

    const wxString workingDirectory = wxFileName(bitstreamPath).GetPath();
    const wxWeakRef<MainFrame> weakSelf(this);
    const wxString programmingProjectPath = m_currentProjectPath;
    const wxString programmingSessionId = m_activeDebugSessionId;

    FlashJobRequest jobRequest;
    jobRequest.projectPath = m_currentProjectPath;
    jobRequest.bitstreamPath = bitstreamPath;
    jobRequest.executable = loaderExecutable;
    jobRequest.arguments = arguments;
    jobRequest.workingDirectory = workingDirectory;
    // UI 确认通过后，Job 层仍保留同一确认门；默认调用路径必须经过上面的对话框。
    jobRequest.requireConfirm = confirmProgramming;

    // M2：教育版手动烧录经核心 IJobService 提交，与 Agent 共用 Job/报告来源。
    if (m_composer && sigflow::Composer::UseJobService()) {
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
        return;
    }

    ToolJob flashJob;
    wxString jobError;
    if (!FlashJob().Submit(jobRequest, flashJob, jobError)) {
        wxMessageBox(jobError, "FPGA Program Board", wxOK | wxICON_ERROR, this);
        finish(false, jobError);
        return;
    }

    m_activeToolJobIds.push_back(flashJob.id);

    if (m_terminalCtrl) {
        wxString command = "[openFPGALoader] Job " + flashJob.id + "\nCommand: " + loaderExecutable;
        for (const wxString& argument : arguments) command += " \"" + argument + "\"";
        m_terminalCtrl->BeginProcessOutput(
            command + "\nWorking directory: " + workingDirectory + "\n");
    }
    const std::shared_ptr<JobOutputPump> flashOutput =
        std::make_shared<JobOutputPump>(m_terminalCtrl);
    JobExecutionOptions jobOptions;
    jobOptions.requireConfirm = confirmProgramming;
    jobOptions.confirm = []() { return true; };
    jobOptions.output = [flashOutput](const wxString& chunk, bool isError) {
        flashOutput->Push(chunk, isError);
    };

    m_jobRuns.push_back(RunJobAsync(flashJob,
        [jobRequest](const ToolJob& job, const JobExecutionOptions& options, JobReport& report,
                     wxString& error) {
            return FlashJob().Execute(jobRequest, job, options, report, error);
        },
        jobOptions,
        [weakSelf, programmingProjectPath, programmingSessionId, completion, flashOutput]
        (const JobRunOutcome& outcome) {
            if (!wxTheApp) return;
            wxTheApp->CallAfter([weakSelf, programmingProjectPath, programmingSessionId,
                                 completion, outcome, flashOutput] {
                auto* self = weakSelf.get();
                if (!self) return;
                self->ReapJobRuns();
                self->m_activeToolJobIds.erase(std::remove(self->m_activeToolJobIds.begin(),
                    self->m_activeToolJobIds.end(), outcome.job.id), self->m_activeToolJobIds.end());
                flashOutput->Flush();
                const bool success = outcome.success;
                if (!programmingProjectPath.IsEmpty() && !programmingSessionId.IsEmpty()) {
                    std::string ignored;
                    sigflow::debug::DebugSessionService().Transition(
                        std::string(programmingProjectPath.ToUTF8().data()),
                        std::string(programmingSessionId.ToUTF8().data()),
                        success ? sigflow::debug::DebugSessionState::Armed
                                : sigflow::debug::DebugSessionState::Failed,
                        success ? "openFPGALoader programming completed."
                                : "openFPGALoader programming failed.",
                        outcome.report.exitCode, ignored);
                }
                const wxString message = success
                    ? wxT("openFPGALoader programming completed")
                    : wxT("openFPGALoader programming failed");
                if (self->m_terminalCtrl) {
                    self->m_terminalCtrl->FinishProcessOutput("[openFPGALoader] " + message + "\n");
                }
                self->SetStatusText(message);
                if (completion) completion(success, message);
            });
        }));

    SetStatusText("openFPGALoader programming started");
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
    if (!m_buildProgressBar) ShowBusyIndicator(wxT("正在编译仿真模型..."));

    if (m_composer && sigflow::Composer::UseJobService()) {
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
            if (m_buildProgressBar) m_buildProgressBar->FinishOperation(false, wxT("编译提交失败"));
            else HideBusyIndicator(wxT("编译失败"));
            menuBar->SetSimulationBusy(false);
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), wxT("编译失败"),
                         wxOK | wxICON_ERROR, this);
            return;
        }
        m_activeCoreSimJobId = jobId;
        if (m_buildProgressBar) {
            m_buildProgressBar->BeginOperation(wxT("编译仿真模型"), 0);
            eda::IJobService* service = &m_composer->JobService();
            m_buildProgressBar->SetCancelCallback([service, jobId] {
                service->cancel(jobId, "User cancelled GUI simulation compile.");
            });
        }
        const wxString jobsRoot = wxString::FromUTF8(m_composer->JobServiceRoot().c_str());
        TrackCoreJob(jobId, [this, engine, projectPath, jobsRoot]
                            (const eda::JobRecord& record, const eda::JobReport& report) {
            if (m_activeCoreSimJobId == record.id) m_activeCoreSimJobId.clear();
            if (m_currentProjectPath != projectPath) return;
            const bool success = record.state == eda::JobState::Succeeded;
            auto* bar = static_cast<MainMenuBar*>(GetMenuBar());
            if (bar) bar->SetSimulationBusy(false);
            if (m_buildProgressBar) m_buildProgressBar->FinishOperation(success,
                success ? wxT("仿真模型编译完成") : wxT("仿真模型编译失败"));
            else HideBusyIndicator(success ? wxT("编译完成") : wxT("编译失败"));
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
        return;
    }

    SimulationJobRequest simRequest;
    simRequest.projectPath = projectPath;
    simRequest.topModule = topModule;
    simRequest.sourceFiles = verilogFiles;
    simRequest.requireVcd = false;
    simRequest.runner = [engine, topModule, verilogFiles](JobReport&, wxString& runnerError) {
        engine->SetCompileOutputCallback([](const wxString& line, bool isError) {
            SIGFLOW_LOG(isError ? "[ERR] " : "[OUT] ");
            SIGFLOW_LOG(line.ToUTF8().data());
            SIGFLOW_LOG("\n");
        });
        const SimulationCompileResult compiled = engine->Compile(topModule, verilogFiles);
        if (!compiled.success) {
            runnerError = compiled.errorMessage;
            return false;
        }
        return true;
    };

    {
        wxString recoverError;
        JobService().RecoverStaleJobs(projectPath, m_activeToolJobIds, recoverError);
    }

    ToolJob simJob;
    wxString jobError;
    if (!SimulationJob().Submit(simRequest, simJob, jobError)) {
        HideBusyIndicator(wxT("编译失败"));
        menuBar->SetSimulationBusy(false);
        wxMessageBox(wxT("Simulation Job 提交失败：") + jobError, wxT("编译失败"),
                     wxOK | wxICON_ERROR);
        return;
    }

    // 引擎进程登记到该 Job：取消 = 终止整棵进程树（vcvars/cl/cmd 全部）
    m_activeToolJobIds.push_back(simJob.id);
    engine->SetJobContext(projectPath, simJob.id);
    if (m_buildProgressBar) {
        m_buildProgressBar->BeginOperation(wxT("编译仿真模型"), 0);
        const wxString cancelProject = projectPath;
        const wxString cancelJobId = simJob.id;
        m_buildProgressBar->SetCancelCallback([cancelProject, cancelJobId] {
            wxString ignored;
            JobService().Cancel(cancelProject, cancelJobId,
                                "User cancelled simulation compile.", ignored);
        });
    } else {
        // busy indicator already shown above
    }

    const wxWeakRef<MainFrame> weakSelf(this);
    m_jobRuns.push_back(RunJobAsync(simJob,
        [simRequest](const ToolJob& job, const JobExecutionOptions& options,
                     JobReport& report, wxString& error) {
            return SimulationJob().Execute(simRequest, job, options, report, error);
        },
        {},
        [weakSelf, engine, projectPath](const JobRunOutcome& outcome) {
            auto* self = weakSelf.get();
            if (!self) return;
            self->ReapJobRuns();
            self->m_activeToolJobIds.erase(std::remove(self->m_activeToolJobIds.begin(),
                self->m_activeToolJobIds.end(), outcome.job.id), self->m_activeToolJobIds.end());
            engine->SetJobContext(wxEmptyString, wxEmptyString);
            auto* menuBar = static_cast<MainMenuBar*>(self->GetMenuBar());
            if (self->m_buildProgressBar) {
                self->m_buildProgressBar->FinishOperation(outcome.success,
                    outcome.success ? wxT("仿真模型编译完成") : wxT("仿真模型编译失败"));
            } else {
                self->HideBusyIndicator(outcome.success ? wxT("编译完成") : wxT("编译失败"));
            }
            if (menuBar) menuBar->SetSimulationBusy(false);
            if (outcome.success) {
                const SimulationCompileResult result = engine->GetLastCompileResult();
                wxString message = wxT("编译成功!\nDLL路径: ") + result.dllPath;
                message += wxT("\nJob 报告: ") + JobService::GetPaths(
                    projectPath, ToolJobType::Simulation, outcome.job.id).jobReport;
                wxMessageBox(message, wxT("编译完成"), wxOK | wxICON_INFORMATION, self);
            } else {
                wxString message = wxT("编译失败\n\n") + outcome.message;
                wxMessageBox(message, wxT("编译失败"), wxOK | wxICON_ERROR, self);
            }
            SIGFLOW_LOG("=== DoSimCompile EXIT ===\n");
        }));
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
    if (!m_buildProgressBar) ShowBusyIndicator(wxT("正在运行仿真..."));

    const wxString vcdPath = JoinPath(JoinPath(JoinPath(JoinPath(JoinPath(projectPath, ".sigflow"), "sim"), topModule), "waveform"), "wave.vcd");
    if (m_composer && sigflow::Composer::UseJobService()) {
        EnsureGuiSimProviders();
        const eda::Json params{{"top_module", sigflow::platform::Utf8String(topModule)},
                               {"output_vcd", sigflow::platform::Utf8String(vcdPath)}};
        std::string submitError;
        const std::string jobId = m_composer->SubmitJob(
            "sim.gui.run", sigflow::platform::Utf8String(projectPath), params,
            false, submitError);
        if (jobId.empty()) {
            if (!m_buildProgressBar) HideBusyIndicator(wxT("仿真失败"));
            menuBar->SetSimulationBusy(false);
            wxMessageBox(wxString::FromUTF8(submitError.c_str()), wxT("仿真错误"),
                         wxOK | wxICON_ERROR, this);
            return;
        }
        m_activeCoreSimJobId = jobId;
        if (m_buildProgressBar) {
            m_buildProgressBar->BeginOperation(wxT("运行仿真"), 0);
            eda::IJobService* service = &m_composer->JobService();
            m_buildProgressBar->SetCancelCallback([service, jobId] {
                service->cancel(jobId, "User cancelled GUI simulation run.");
            });
        }
        const wxString jobsRoot = wxString::FromUTF8(m_composer->JobServiceRoot().c_str());
        TrackCoreJob(jobId, [this, projectPath, vcdPath, jobsRoot]
                            (const eda::JobRecord& record, const eda::JobReport& report) {
            if (m_activeCoreSimJobId == record.id) m_activeCoreSimJobId.clear();
            if (m_currentProjectPath != projectPath) return;
            const bool success = record.state == eda::JobState::Succeeded;
            auto* bar = static_cast<MainMenuBar*>(GetMenuBar());
            if (bar) bar->SetSimulationBusy(false);
            if (m_buildProgressBar) m_buildProgressBar->FinishOperation(success,
                success ? wxT("仿真运行完成") : wxT("仿真运行失败"));
            else HideBusyIndicator(success ? wxT("就绪") : wxT("仿真失败"));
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
        return;
    }
    SimulationJobRequest simRequest;
    simRequest.projectPath = projectPath;
    simRequest.topModule = topModule;
    simRequest.sourceFiles = verilogFiles;
    simRequest.outputVcdPath = vcdPath;
    simRequest.runner = [engine, vcdPath](JobReport&, wxString& runnerError) {
        const SimulationRunResult runResult = engine->RunSimulation(vcdPath);
        if (!runResult.success) {
            runnerError = runResult.errorMessage;
            return false;
        }
        return true;
    };

    {
        wxString recoverError;
        JobService().RecoverStaleJobs(projectPath, m_activeToolJobIds, recoverError);
    }

    ToolJob simJob;
    wxString jobError;
    if (!SimulationJob().Submit(simRequest, simJob, jobError)) {
        HideBusyIndicator(wxT("就绪"));
        menuBar->SetSimulationBusy(false);
        wxMessageBox(wxT("Simulation Job 提交失败：") + jobError, wxT("仿真错误"),
                     wxOK | wxICON_ERROR, this);
        return;
    }

    m_activeToolJobIds.push_back(simJob.id);
    engine->SetJobContext(projectPath, simJob.id);
    if (m_buildProgressBar) {
        m_buildProgressBar->BeginOperation(wxT("运行仿真"), 0);
        const wxString cancelProject = projectPath;
        const wxString cancelJobId = simJob.id;
        m_buildProgressBar->SetCancelCallback([cancelProject, cancelJobId] {
            wxString ignored;
            JobService().Cancel(cancelProject, cancelJobId,
                                "User cancelled simulation run.", ignored);
        });
    } else {
        // busy indicator already shown above
    }

    const wxWeakRef<MainFrame> weakSelf(this);
    m_jobRuns.push_back(RunJobAsync(simJob,
        [simRequest](const ToolJob& job, const JobExecutionOptions& options,
                     JobReport& report, wxString& error) {
            return SimulationJob().Execute(simRequest, job, options, report, error);
        },
        {},
        [weakSelf, engine, projectPath, vcdPath](const JobRunOutcome& outcome) {
            auto* self = weakSelf.get();
            if (!self) return;
            self->ReapJobRuns();
            self->m_activeToolJobIds.erase(std::remove(self->m_activeToolJobIds.begin(),
                self->m_activeToolJobIds.end(), outcome.job.id), self->m_activeToolJobIds.end());
            engine->SetJobContext(wxEmptyString, wxEmptyString);
            auto* menuBar = static_cast<MainMenuBar*>(self->GetMenuBar());
            if (self->m_buildProgressBar) {
                self->m_buildProgressBar->FinishOperation(outcome.success,
                    outcome.success ? wxT("仿真运行完成") : wxT("仿真运行失败"));
            } else {
                self->HideBusyIndicator(outcome.success ? wxT("就绪") : wxT("仿真失败"));
            }
            if (menuBar) menuBar->SetSimulationBusy(false);
            if (outcome.success) {
                wxString message = wxT("仿真完成!\n波形文件: ") + vcdPath;
                message += wxT("\nJob 报告: ") + JobService::GetPaths(
                    projectPath, ToolJobType::Simulation, outcome.job.id).jobReport;
                if (self->m_wavePanel && !self->m_wavePanel->OpenTrace(
                        std::string(vcdPath.ToUTF8().data()))) {
                    message += wxT("\n波形面板加载失败，请检查 VCD 文件。");
                }
                wxMessageBox(message, wxT("仿真完成"), wxOK | wxICON_INFORMATION, self);
            } else {
                wxMessageBox(wxT("仿真失败!\n") + outcome.message, wxT("仿真错误"),
                             wxOK | wxICON_ERROR, self);
            }
        }));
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
