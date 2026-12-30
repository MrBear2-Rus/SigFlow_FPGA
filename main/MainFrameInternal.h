#pragma once

#include "MainFrame.h"
#include <wx/wx.h>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

enum {
    ID_SIDEBAR_START = wxID_HIGHEST + 1000,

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

namespace sigflow_mainframe_detail {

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

std::string MakeEphemeralGatewayToken();
std::string ClampUtf8ForAgent(const std::string& value, std::size_t maxBytes, bool& truncated);
wxString NormalizeProjectDirectoryPath(const wxString& value);
bool IsValidVerilogIdentifier(const wxString& value);
bool EnsureDirectory(const wxString& path);
bool WriteUtf8File(const wxString& path, const wxString& content);
bool LoadFpgaProjectOptions(const wxString& projectPath, FpgaProjectOptions& options,
                            wxString& errorMessage);
wxString FindFpgaTool(const wxString& configuredPath, const wxString& environmentVariable,
                      const wxString& executableName);
wxString FindGowinShell();
wxString FindTraceBridgeDebugRtl(const wxString& projectPath);
long LaunchFpgaTool(const wxString& executable, const std::vector<wxString>& arguments,
                    const wxString& workingDirectory, TerminalCtrl* terminal,
                    const wxString& toolName,
                    std::function<void(int)> onTerminate = {},
                    std::function<void(int exitCode, const wxString& fullOutput)> onComplete = nullptr);
wxString BuildNextpnrReadme();

} // namespace sigflow_mainframe_detail
