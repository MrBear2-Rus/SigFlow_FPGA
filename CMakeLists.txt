cmake_minimum_required(VERSION 3.21)

project(SigFlow LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SIGFLOW_MAIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/main")
set(SIGFLOW_3RD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rd")
# wxWidgets：预编译根（回退用）与本地源码（推荐）
set(SIGFLOW_WX_ROOT "${SIGFLOW_3RD_DIR}/wxWidgets-3.2.9" CACHE PATH
    "Prebuilt wxWidgets root (fallback)")
set(SIGFLOW_WX_SRC "${SIGFLOW_3RD_DIR}/wxWidgets-src" CACHE PATH
    "wxWidgets source tree for a local (from-source) build")
include(cmake/ConfigAliases.cmake)

# ---------------------------------------------------------------------------
# 第三方获取策略（方案 C：本地优先 → 系统 → FetchContent 兜底）
#   SIGFLOW_ALLOW_FETCH  缺失时是否允许从网络拉取（麒麟离线交付设 OFF）
#   SIGFLOW_FETCH_MIRROR 镜像前缀，替换 https://github.com/（空=直连；可指内网镜像）
# 统一使用 FetchContent_Declare + FetchContent_MakeAvailable
# （兼容 CMake 3.21–3.28–4.x；不使用已弃用的单参 FetchContent_Populate）。
# ---------------------------------------------------------------------------
option(SIGFLOW_ALLOW_FETCH "Allow FetchContent from network when local/system is missing" ON)
set(SIGFLOW_FETCH_MIRROR "" CACHE STRING
    "URL prefix that replaces https://github.com/ for FetchContent (e.g. internal mirror)")

# eda_mirror_url(<var>): 就地把 https://github.com/ 前缀替换为镜像前缀。
function(eda_mirror_url var)
    if(SIGFLOW_FETCH_MIRROR)
        string(REPLACE "https://github.com/" "${SIGFLOW_FETCH_MIRROR}/" _u "${${var}}")
        set(${var} "${_u}" PARENT_SCOPE)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 本地源码构建开关（双模式）：
#   ON  + 源码存在 → 从本地源码编译 wxWidgets（Win/Linux 同一套）
#   ON  + 源码缺失 → 允许 FetchContent 拉取（受 SIGFLOW_ALLOW_FETCH 约束），
#                    否则回退预编译/系统 wx
#   OFF            → 一律用预编译/系统
# ---------------------------------------------------------------------------
option(SIGFLOW_USE_LOCAL_WX
    "Build wxWidgets from SIGFLOW_WX_SRC (local, or FetchContent fallback)" ON)

# ---------------------------------------------------------------------------
# wxWidgets 源码获取（单一 FetchContent 策略：本地源码优先 → tarball 拉取 → 预编译/系统兜底）
# ---------------------------------------------------------------------------
option(SIGFLOW_FETCH_WX
    "Fetch wxWidgets source via FetchContent when no local source tree is present" ON)
if(NOT DEFINED SIGFLOW_WX_FETCH_TAG)
    set(SIGFLOW_WX_TAG "v3.2.9" CACHE STRING
        "wxWidgets git tag to fetch (应与 3rd/wxWidgets-* 的版本一致)")
endif()
set(SIGFLOW_WX_URL
    "https://codeload.github.com/wxWidgets/wxWidgets/tar.gz/refs/tags/${SIGFLOW_WX_TAG}"
    CACHE STRING "wxWidgets 源码包 URL")
set(SIGFLOW_NANOSVG_URL
    "https://codeload.github.com/memononen/nanosvg/tar.gz/refs/heads/master"
    CACHE STRING "nanosvg 源码包 URL（用于补齐 wx 的 3rdparty/nanosvg）")

if(SIGFLOW_USE_LOCAL_WX AND SIGFLOW_FETCH_WX AND SIGFLOW_ALLOW_FETCH AND NOT EXISTS "${SIGFLOW_WX_SRC}/CMakeLists.txt")
    include(FetchContent)
    set(_wx_url "${SIGFLOW_WX_URL}")
    eda_mirror_url(_wx_url)
    message(STATUS "wxWidgets: 本地无源码，改用 FetchContent 下载 ${SIGFLOW_WX_TAG}")
    FetchContent_Declare(sigflow_wx
        URL           "${_wx_url}"
        SOURCE_SUBDIR "_sigflow_fetch_only_"
    )
    FetchContent_MakeAvailable(sigflow_wx)
    if(EXISTS "${sigflow_wx_SOURCE_DIR}/CMakeLists.txt")
        set(SIGFLOW_WX_SRC "${sigflow_wx_SOURCE_DIR}")
        message(STATUS "wxWidgets: 源码就绪 -> ${SIGFLOW_WX_SRC}")
        if(NOT EXISTS "${SIGFLOW_WX_SRC}/3rdparty/nanosvg/src/nanosvg.h")
            FetchContent_Declare(sigflow_nanosvg
                URL           "${SIGFLOW_NANOSVG_URL}"
                SOURCE_SUBDIR "_sigflow_fetch_only_"
            )
            FetchContent_MakeAvailable(sigflow_nanosvg)
            if(EXISTS "${sigflow_nanosvg_SOURCE_DIR}/src/nanosvg.h")
                file(MAKE_DIRECTORY "${SIGFLOW_WX_SRC}/3rdparty/nanosvg/src")
                file(COPY
                     "${sigflow_nanosvg_SOURCE_DIR}/src/nanosvg.h"
                     "${sigflow_nanosvg_SOURCE_DIR}/src/nanosvgrast.h"
                     DESTINATION "${SIGFLOW_WX_SRC}/3rdparty/nanosvg/src")
                message(STATUS "wxWidgets: 已补齐 3rdparty/nanosvg（nanosvg.h + nanosvgrast.h）")
            else()
                message(WARNING "wxWidgets: 未能取得 nanosvg 源码，wxcore 编译可能失败。")
            endif()
        endif()
    else()
        message(WARNING "wxWidgets: FetchContent 未取得源码，将回退到预编译/系统 wx")
    endif()
endif()

if(SIGFLOW_USE_LOCAL_WX AND EXISTS "${SIGFLOW_WX_SRC}/CMakeLists.txt")
    set(SIGFLOW_WX_LOCAL ON)
else()
    set(SIGFLOW_WX_LOCAL OFF)
endif()
set(SIGFLOW_WX_FETCHED OFF)

# ---------------------------------------------------------------------------
# 本项目只支持 CMake + GCC：
#   - Windows：MinGW-w64 GCC（-G "MinGW Makefiles"）
#   - Linux：系统 GCC
# ---------------------------------------------------------------------------
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR
        "SigFlow targets CMake + GCC (MinGW on Windows, GCC on Linux). "
        "Detected compiler: ${CMAKE_CXX_COMPILER_ID}.")
endif()

# ---------------------------------------------------------------------------
# MinGW-w64 assembler: several translation units (the graph-edit engine, the
# Yosys wrapper) emit object files with more than 2^15 sections. Without big-object
# support the bundled assembler truncates them *silently*: the build succeeds and the
# binary misbehaves at run time (for example, file writes fail from code that looks
# correct). Keeping the flag here means a plain `cmake -S . -B <dir>` is trustworthy
# instead of depending on how the build directory happened to be configured once.
# ---------------------------------------------------------------------------
if(WIN32)
    add_compile_options(-Wa,-mbig-obj)
endif()

if(WIN32)
    # ---- MinGW-w64 on Windows ----
    if(NOT SIGFLOW_WX_LOCAL)
        set(SIGFLOW_WX_DIR "${SIGFLOW_WX_ROOT}")
        set(SIGFLOW_WX_INCLUDE_DIR "${SIGFLOW_WX_DIR}/include")
        set(SIGFLOW_WX_CONFIG_DIR "" CACHE PATH
            "GCC wxWidgets generated include directory containing wx/setup.h")
        set(SIGFLOW_WX_LIB_DIR "" CACHE PATH
            "GCC wxWidgets library directory")
        if(NOT EXISTS "${SIGFLOW_WX_CONFIG_DIR}/wx/setup.h")
            message(FATAL_ERROR
                "GCC build requires a wxWidgets GCC build. Set SIGFLOW_WX_CONFIG_DIR "
                "to its generated include directory containing wx/setup.h, or enable "
                "-DSIGFLOW_USE_LOCAL_WX=ON with a local wxWidgets source tree.")
        endif()
        if(NOT EXISTS "${SIGFLOW_WX_LIB_DIR}")
            message(FATAL_ERROR
                "GCC build requires SIGFLOW_WX_LIB_DIR pointing to the wxWidgets GCC "
                "libraries, or enable -DSIGFLOW_USE_LOCAL_WX=ON.")
        endif()
    endif()
else()
    # ---- Linux / 其他 Unix ----
    set(SIGFLOW_WX_INCLUDE_DIR "")
    set(SIGFLOW_WX_CONFIG_DIR "")
    set(SIGFLOW_WX_LIB_DIR "")

    if(NOT SIGFLOW_WX_LOCAL)
        find_package(wxWidgets REQUIRED COMPONENTS core base aui stc gl xml net)
        include(${wxWidgets_USE_FILE})
    endif()
    find_package(Threads REQUIRED)
endif()

# ---------------------------------------------------------------------------
# 本地源码构建 wxWidgets（推荐路径）
# ---------------------------------------------------------------------------
if(SIGFLOW_WX_LOCAL)
    message(STATUS "wxWidgets: building from local source ${SIGFLOW_WX_SRC}")
    if(UNIX AND NOT APPLE)
        # wxGTK 的源码构建依赖系统 GTK3 开发包 —— 这部分无法由 FetchContent 提供。
        # 缺了会在 wx 的 configure 阶段报错，这里提前给出可操作的提示。
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(_sigflow_gtk3 QUIET gtk+-3.0)
            if(NOT _sigflow_gtk3_FOUND)
                message(WARNING
                    "wxWidgets 从源码构建需要 GTK3 开发包，但未找到 gtk+-3.0。\n"
                    "  Arch:   sudo pacman -S gtk3\n"
                    "  Debian: sudo apt install libgtk-3-dev\n"
                    "  （若想改用系统 wxWidgets：-DSIGFLOW_FETCH_WX=OFF -DSIGFLOW_USE_LOCAL_WX=OFF）")
            endif()
        endif()
    endif()
    set(wxBUILD_SHARED ON CACHE BOOL "" FORCE)
    set(wxBUILD_MONOLITHIC OFF CACHE BOOL "" FORCE)
    set(wxBUILD_SAMPLES OFF CACHE BOOL "" FORCE)
    set(wxBUILD_DEMOS OFF CACHE BOOL "" FORCE)
    set(wxBUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(wxBUILD_PRECOMP OFF CACHE BOOL "" FORCE)
    set(wxUSE_OPENGL ON CACHE BOOL "" FORCE)
    # 这里**不要**强设 wxUSE_WEBREQUEST：
    # wx 会在有后端时自动开启（Windows=WinHTTP；Linux=libcurl，需 libcurl 开发包），
    # 无后端时自动关闭。强行 set(... CACHE ... FORCE) 会触发 wx 的
    # wx_option_force_value 报 "FORCE specified without CACHE"（见 build/cmake/functions.cmake）。
    if(SIGFLOW_WX_FETCHED)
        # 已由 FetchContent_MakeAvailable 加入构建，勿重复 add_subdirectory。
        message(STATUS "wxWidgets: already added via FetchContent")
    else()
        add_subdirectory("${SIGFLOW_WX_SRC}" "${CMAKE_BINARY_DIR}/wxWidgets" EXCLUDE_FROM_ALL)
    endif()
else()
    message(STATUS "wxWidgets: using prebuilt/system wx (SIGFLOW_WX_ROOT=${SIGFLOW_WX_ROOT})")
endif()

# ---------------------------------------------------------------------------
# P2-6：slang 死链路已删除（`UpdateTreeFromSlang`/`AsyncAnalysisCenter::LoadProject` 移除），
# 不再构建/链接 slang。`external/slang-src` 保留但不再参与构建。
# ---------------------------------------------------------------------------

# P0-7（R16）：显式源列表取代 file(GLOB_RECURSE)。旧 main.vcxproj 不再作为受支持的构建入口。
set(SIGFLOW_MAIN_SOURCES
    "${SIGFLOW_MAIN_DIR}/agent/AgentApiClient.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/AgentDashboardController.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/AgentModelSettings.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/AgentServiceController.cpp"
    # 选择证据的有界投影（纯 C++；MainFrame 与 AgentApiClient 共用同一份裁剪/校验口径）
    "${SIGFLOW_MAIN_DIR}/agent/gui/AgentSelectionContext.cpp"
    # 报告选择的过滤/展示模型（纯 C++；终态 Job 白名单只有一份，MainFrame 只负责渲染）
    "${SIGFLOW_MAIN_DIR}/agent/gui/AgentReportSelection.cpp"
    "${SIGFLOW_MAIN_DIR}/CanvasElement.cpp"
    "${SIGFLOW_MAIN_DIR}/CanvasEventHandler.cpp"
    "${SIGFLOW_MAIN_DIR}/CanvasModel.cpp"
    "${SIGFLOW_MAIN_DIR}/CanvasNoteBook.cpp"
    "${SIGFLOW_MAIN_DIR}/CanvasPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/CanvasTextElement.cpp"
    "${SIGFLOW_MAIN_DIR}/cMain.cpp"
    "${SIGFLOW_MAIN_DIR}/Composer.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/CaptureDecoder.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/CaptureRunService.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/TraceBridgeBuildPreflight.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DeviceControl.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/ProbePlanner.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/ProbePlanningService.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/TransportBackend.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/TransportSelfTest.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/TraceBridgePreflight.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugAcquisition.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugBehaviorSummary.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugContract.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugContractConfigWindow.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugFingerprint.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugMappingBuilder.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugNetlistValidator.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugOverlayBuilder.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugProtocol.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/DebugSession.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/FtdiTransport.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/ReplayScenario.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/RootCauseGraph.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/SerialPortEnumerator.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/SerialTransport.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/TraceBridgeWindow.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/WaveformAligner.cpp"
    "${SIGFLOW_MAIN_DIR}/debug/WaveformComparator.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/ArtifactValidator.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/CstValidator.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaConstraint.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaPackService.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaPinBindingPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaPinData.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaSynthesisJobsPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaToolWindow.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaYosysLogParser.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaYosysReport.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrExecutor.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrJob.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrJobsPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrLogParser.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrReport.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaSynthesisJob.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaYosysExecutor.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaYosysRuntime.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaYosysScriptGenerator.cpp"
    "${SIGFLOW_MAIN_DIR}/HandyToolKit.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/JobService.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/PlatformProcess.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/Sha256.cpp"
    "${SIGFLOW_MAIN_DIR}/MainFrame.cpp"
    "${SIGFLOW_MAIN_DIR}/MainFrameAgent.cpp"
    "${SIGFLOW_MAIN_DIR}/MainFrameFpga.cpp"
    "${SIGFLOW_MAIN_DIR}/MainFrameSim.cpp"
    "${SIGFLOW_MAIN_DIR}/MainFrameTraceBridge.cpp"
    "${SIGFLOW_MAIN_DIR}/MainMenuBar.cpp"
    "${SIGFLOW_MAIN_DIR}/platform/LocalPipe.cpp"
    "${SIGFLOW_MAIN_DIR}/platform/SerialEnumerator.cpp"
    "${SIGFLOW_MAIN_DIR}/platform/SerialPort.cpp"
    "${SIGFLOW_MAIN_DIR}/platform/SimToolchain.cpp"
    "${SIGFLOW_MAIN_DIR}/ProjectStartWindow.cpp"
    "${SIGFLOW_MAIN_DIR}/ProjectTreePanel.cpp"
    "${SIGFLOW_MAIN_DIR}/PropertyPanelBuilder.cpp"
    "${SIGFLOW_MAIN_DIR}/SFNPropertyPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/SigFlowTreePanel.cpp"
    "${SIGFLOW_MAIN_DIR}/SigTextEditor.cpp"
    "${SIGFLOW_MAIN_DIR}/SigTree.cpp"
    "${SIGFLOW_MAIN_DIR}/Simulation/SimMainGenerator.cpp"
    "${SIGFLOW_MAIN_DIR}/Simulation/GuiSimulationJobProvider.cpp"
    "${SIGFLOW_MAIN_DIR}/Simulation/SimulationEngine.cpp"
    "${SIGFLOW_MAIN_DIR}/Simulation/StimulusParser.cpp"
    "${SIGFLOW_MAIN_DIR}/Simulation/TimelineGenerator.cpp"
    "${SIGFLOW_MAIN_DIR}/SVGParser.cpp"
    "${SIGFLOW_MAIN_DIR}/TerminalController.cpp"
    "${SIGFLOW_MAIN_DIR}/TerminalCtrl.cpp"
    "${SIGFLOW_MAIN_DIR}/ToolboxPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/ToolStateMachine.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/TraceCache.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/LiveTraceSource.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/TraceMemoryBudget.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/TraceQueryService.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/TraceSidecarIndex.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/TraceTypes.cpp"
    "${SIGFLOW_MAIN_DIR}/trace/VcdLazyTraceSource.cpp"
    "${SIGFLOW_MAIN_DIR}/TreeSitterLinter.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiDockArt.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiLayoutState.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiMenuBar.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiLayoutPicker.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiRegionHost.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiTabArt.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiTheme.cpp"
    "${SIGFLOW_MAIN_DIR}/ui/UiToolBarArt.cpp"
    "${SIGFLOW_MAIN_DIR}/VerilogManager.cpp"
    "${SIGFLOW_MAIN_DIR}/VerilogStructuring.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/TraceViewPanel.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveAnalysis.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveCompareHub.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveCompareSession.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveformGLCanvas.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveformGLRenderer.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveformMiniMap.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveformRenderData.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveformTextLayer.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveformView.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WavePatternSearch.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveSession.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveUartLane.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveProtocolDecoder.cpp"
    "${SIGFLOW_MAIN_DIR}/wave/WaveProtocolEventReport.cpp"
    "${SIGFLOW_MAIN_DIR}/Wire.cpp"
)

set(SIGFLOW_THIRD_PARTY_SOURCES
    "${SIGFLOW_3RD_DIR}/json/jsoncpp.cpp"
    "${SIGFLOW_3RD_DIR}/vcd/vcd.cpp"
)

add_executable(sigflow WIN32
    ${SIGFLOW_MAIN_SOURCES}
    ${SIGFLOW_THIRD_PARTY_SOURCES}
)

# Explicit local-development opt-in: embeds the ignored local model config in
# this binary. Do not enable for distributable/public builds.
option(SIGFLOW_EMBED_LOCAL_MODEL "Embed the local development DeepSeek credential in SigFlow" OFF)
if(SIGFLOW_EMBED_LOCAL_MODEL)
    set(_local_model_file "${CMAKE_CURRENT_SOURCE_DIR}/agent/.local/deepseek.json")
    if(NOT EXISTS "${_local_model_file}")
        message(FATAL_ERROR "Local model configuration is missing")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_local_model_file}")
    file(READ "${_local_model_file}" _local_model_json LIMIT 16384)
    string(JSON _local_model_key ERROR_VARIABLE _local_model_error GET "${_local_model_json}" api_key)
    if(_local_model_error OR NOT _local_model_key MATCHES "^[A-Za-z0-9_-]+$")
        message(FATAL_ERROR "Invalid local model credential")
    endif()
    string(JSON _local_model_name ERROR_VARIABLE _local_model_error GET "${_local_model_json}" model)
    if(_local_model_error OR NOT _local_model_name MATCHES "^[A-Za-z0-9_.-]+$")
        message(FATAL_ERROR "Invalid local model name")
    endif()
    string(JSON _local_model_url ERROR_VARIABLE _local_model_error GET "${_local_model_json}" base_url)
    if(_local_model_error OR NOT _local_model_url MATCHES "^https://api\\.deepseek\\.com(/v1)?$")
        message(FATAL_ERROR "Invalid local model endpoint")
    endif()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/LocalModelConfig.h.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/generated/LocalModelConfig.h" @ONLY)
    target_include_directories(sigflow PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(sigflow PRIVATE SIGFLOW_EMBED_LOCAL_MODEL=1)
    unset(_local_model_json)
    unset(_local_model_key)
endif()

if(WIN32)
    target_sources(sigflow PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sigflow.rc")
endif()

target_include_directories(sigflow PRIVATE
    "${SIGFLOW_MAIN_DIR}"
    "${SIGFLOW_3RD_DIR}"
    "${SIGFLOW_3RD_DIR}/vcd"
    "${SIGFLOW_3RD_DIR}/tree-sitter/lib/include"
    "${SIGFLOW_3RD_DIR}/tree-sitter/lib/src"
    "${SIGFLOW_3RD_DIR}/tree-sitter-verilog/src"
    "${SIGFLOW_3RD_DIR}/nlohmann"
)

if(WIN32 AND NOT SIGFLOW_WX_LOCAL)
    target_include_directories(sigflow PRIVATE
        "${SIGFLOW_WX_CONFIG_DIR}"
        "${SIGFLOW_WX_INCLUDE_DIR}"
    )
endif()

if(WIN32)
    target_compile_definitions(sigflow PRIVATE
        WIN32
        _WINDOWS
        NOPCH
        WXUSINGDLL
        __WXMSW__
        UNICODE
        _UNICODE
        wxUSE_DPI_AWARE_MANIFEST=2
    )
endif()

# ---- 链接 ----
if(SIGFLOW_WX_LOCAL)
    target_link_libraries(sigflow PRIVATE wx::core wx::base wx::aui wx::stc wx::gl wx::xml)
elseif(WIN32)
    find_library(SIGFLOW_WX_CORE_LIBRARY NAMES wx_mswu_core-3.2 wxmsw33ud_core wxmsw32ud_core wxmsw32u_core
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    find_library(SIGFLOW_WX_AUI_LIBRARY NAMES wx_mswu_aui-3.2 wxmsw33ud_aui wxmsw32ud_aui wxmsw32u_aui
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    find_library(SIGFLOW_WX_STC_LIBRARY NAMES wx_mswu_stc-3.2 wxmsw33ud_stc wxmsw32ud_stc wxmsw32u_stc
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    find_library(SIGFLOW_WX_GL_LIBRARY NAMES wx_mswu_gl-3.2 wxmsw33ud_gl wxmsw32ud_gl wxmsw32u_gl
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    find_library(SIGFLOW_WX_BASE_LIBRARY NAMES wx_baseu-3.2 wxbase33ud wxbase32ud wxbase32u
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    find_library(SIGFLOW_WX_XML_LIBRARY NAMES wx_baseu_xml-3.2 wxbase33ud_xml wxbase32ud_xml wxbase32u_xml
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    target_link_libraries(sigflow PRIVATE
        "${SIGFLOW_WX_CORE_LIBRARY}"
        "${SIGFLOW_WX_AUI_LIBRARY}"
        "${SIGFLOW_WX_STC_LIBRARY}"
        "${SIGFLOW_WX_GL_LIBRARY}"
        "${SIGFLOW_WX_BASE_LIBRARY}"
        "${SIGFLOW_WX_XML_LIBRARY}"
    )
else()
    target_link_libraries(sigflow PRIVATE
        ${wxWidgets_LIBRARIES}
        Threads::Threads
        ${CMAKE_DL_LIBS}
    )
    find_package(OpenGL)
    if(OpenGL_FOUND)
        target_link_libraries(sigflow PRIVATE OpenGL::GL)
    else()
        message(WARNING "OpenGL not found; waveform GL rendering may fail to link on Linux.")
    endif()
endif()

if(WIN32)
    target_link_libraries(sigflow PRIVATE setupapi advapi32 opengl32 crypt32)
endif()

if(SIGFLOW_STRICT_WARNINGS AND NOT MSVC)
    target_compile_options(sigflow PRIVATE -Wall -Wextra)
endif()

add_custom_command(TARGET sigflow POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${SIGFLOW_MAIN_DIR}/res"
        "$<TARGET_FILE_DIR:sigflow>/res"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SIGFLOW_MAIN_DIR}/canvas_elements.json"
        "$<TARGET_FILE_DIR:sigflow>/canvas_elements.json"
)

# TraceBridge 在运行时需要 rtl/debug 下的三个调试 RTL（sf_micro_ila.sv /
# sf_uart_link.sv / sf_debug_link.sv）。把它部署到可执行目录，避免只在
# "从仓库根目录运行" 时才找得到（Linux/安装目录下从 build 目录直接启动会失败）。
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/rtl")
    add_custom_command(TARGET sigflow POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/rtl"
            "$<TARGET_FILE_DIR:sigflow>/rtl"
    )
endif()

if(WIN32)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WindowsRuntime.cmake")
    sigflow_gcc_runtime(SIGFLOW_GCC_RUNTIME_DLLS)
    set(SIGFLOW_RUNTIME_DLLS ${SIGFLOW_GCC_RUNTIME_DLLS})
    set(SIGFLOW_RUNTIME_DEPENDENCIES)
    if(SIGFLOW_WX_LOCAL)
        foreach(_component core base aui stc gl xml net)
            if(TARGET "wx::${_component}")
                list(APPEND SIGFLOW_RUNTIME_DLLS "$<TARGET_FILE:wx::${_component}>")
                list(APPEND SIGFLOW_RUNTIME_DEPENDENCIES "wx::${_component}")
            endif()
        endforeach()
    else()
        if(CMAKE_CONFIGURATION_TYPES)
            message(FATAL_ERROR "Prebuilt wxWidgets requires a single-config build with CMAKE_BUILD_TYPE and matching SIGFLOW_WX_LIB_DIR/CONFIG_DIR.")
        endif()
        if(NOT CMAKE_BUILD_TYPE)
            message(FATAL_ERROR "Set CMAKE_BUILD_TYPE explicitly to select the prebuilt wxWidgets runtime.")
        endif()
        # The SDK include and import-library paths are manually selected above.
        # Reject a mismatched configuration instead of deploying incompatible DLLs.
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            if(NOT SIGFLOW_WX_CONFIG_DIR MATCHES "[dD]ebug|mswud")
                message(FATAL_ERROR "Debug requires Debug SIGFLOW_WX_CONFIG_DIR and SIGFLOW_WX_LIB_DIR.")
            endif()
        elseif(SIGFLOW_WX_CONFIG_DIR MATCHES "[dD]ebug|mswud")
            message(FATAL_ERROR "${CMAKE_BUILD_TYPE} cannot use Debug wxWidgets; select matching SIGFLOW_WX_CONFIG_DIR and SIGFLOW_WX_LIB_DIR.")
        endif()
        sigflow_collect_wx_runtime(SIGFLOW_WX_DLLS "${SIGFLOW_WX_ROOT}"
            "${SIGFLOW_WX_LIB_DIR}" "${CMAKE_BUILD_TYPE}")
        list(APPEND SIGFLOW_RUNTIME_DLLS ${SIGFLOW_WX_DLLS})
    endif()
    sigflow_add_runtime_stage(sigflow_runtime "$<TARGET_FILE_DIR:sigflow>" ${SIGFLOW_RUNTIME_DLLS})
    if(SIGFLOW_RUNTIME_DEPENDENCIES)
        add_dependencies(sigflow_runtime ${SIGFLOW_RUNTIME_DEPENDENCIES})
    endif()
    add_dependencies(sigflow sigflow_runtime)
    # Sandboxed builds can leave a Low mandatory integrity label on the EXE;
    # Windows then starts it at Low integrity even from Explorer, and the
    # sidecar cannot write AppData (teaching requests fail with 503).  Reset
    # the label after each Windows link; the helper treats icacls errors as
    # non-fatal so normal/restricted machines still build.
    add_custom_command(TARGET sigflow POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DEXE=$<TARGET_FILE:sigflow>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/WindowsIntegrity.cmake"
        COMMENT "Resetting the sigflow.exe Windows integrity label")
endif()

# ---------------------------------------------------------------------------
# Harness P0：核心↔插件编译期契约（独立于 sigflow 目标的源集合）
#   eda_api  —— header-only 契约（include/eda/api）INTERFACE target
#   eda_core —— 最小内核静态库（Logger / BuildInfo）
# ---------------------------------------------------------------------------
add_library(eda_api INTERFACE)
target_include_directories(eda_api INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${SIGFLOW_3RD_DIR}"
)
target_compile_features(eda_api INTERFACE cxx_std_20)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/EdaPlugin.cmake")
option(SIGFLOW_CORE_BUILD "Build without out-of-tree RTL services, verification panel and auxiliary GUI tests" OFF)
if(SIGFLOW_CORE_BUILD)
    message(STATUS "Core build: excluding separate RTL services, verification panel and auxiliary GUI tests")
    add_compile_definitions(SIGFLOW_CORE_BUILD=1)
endif()
add_subdirectory(core)
add_subdirectory(InnerPlugin/eda-synth-yosys)
add_subdirectory(InnerPlugin/eda-pnr-nextpnr)
add_subdirectory(InnerPlugin/eda-pack-gowin)
add_subdirectory(InnerPlugin/eda-program-openfpgaloader)
add_subdirectory(InnerPlugin/eda-sim-verilator)
add_subdirectory(InnerPlugin/eda-target-tangnano9k)
add_subdirectory(InnerPlugin/eda-cst-gowin-cst)
add_subdirectory(InnerPlugin/eda-wave-vcd)

option(SIGFLOW_BUILD_U2_INTEGRATION "Build the headless U2 real closed-loop host" OFF)
if(SIGFLOW_BUILD_U2_INTEGRATION)
    add_subdirectory(sigflowAgent/integration)
endif()

# -----------------------------------------------------------------------------
# 插件化（P0）后，main/ 下很多 .cpp 变成薄封装，直接 #include 插件/核心的头：
#   main/fpga/FpgaPinData.cpp         -> PinDatabaseStore.h      (eda-target-tangnano9k)
#   main/FpgaYosysScriptGenerator.cpp -> YosysScriptGenerator.h  (eda-synth-yosys)
#   main/fpga/CstValidator.cpp        -> CstFileValidator.h      (eda-cst-gowin-cst)
#   main/fpga/FpgaConstraint.cpp      -> ConstraintSheet.h       (eda-cst-gowin-cst)
#   main/fpga/NextpnrLogParser.cpp    -> NextpnrLogModel.h       (eda-pnr-nextpnr)
#   main/jobs/Sha256.cpp              -> eda-platform/Sha256.h   (core/src)
# 这些路径此前只加给了 sigflow 目标，于是【其它目标】(job_tests / fpga_flow_probe ...)
# 全部编译失败；实现委托给插件静态库后还会出现 undefined reference。
# 这里统一加入 —— 新增 CMake 目标不会再漏（Windows 也由 CMake 构建）。
# -----------------------------------------------------------------------------
file(GLOB SIGFLOW_PLUGIN_INCLUDE_DIRS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/InnerPlugin/*/include")
include_directories(
    "${CMAKE_CURRENT_SOURCE_DIR}/core/src"
    # 插件/核心头里会 #include "eda/api/*.hpp"（冻结 C ABI 与类型定义）
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    ${SIGFLOW_PLUGIN_INCLUDE_DIRS}
)

# -----------------------------------------------------------------------------
# tree-sitter 抽成共享静态库：sig_tree_sync_smoke 之前自编的 parser.c.o 里
# 没有 tree_sitter_verilog 符号（与 sigflow 编译选项不一致），改为复用同一份。
# -----------------------------------------------------------------------------
add_library(sigflow_tree_sitter STATIC
    "${SIGFLOW_3RD_DIR}/tree-sitter-verilog/src/parser.c"
    "${SIGFLOW_3RD_DIR}/tree-sitter/lib/src/lib.c")
target_include_directories(sigflow_tree_sitter PUBLIC
    "${SIGFLOW_3RD_DIR}/tree-sitter/lib/include"
    "${SIGFLOW_3RD_DIR}/tree-sitter/lib/src"
    "${SIGFLOW_3RD_DIR}/tree-sitter-verilog/src")

# 同理：所有可执行目标都要链接 core 与官方插件静态库。
# 放在 add_subdirectory(InnerPlugin/...) 之后：插件自身不会被重复链接。
foreach(_eda_dep
        eda_platform
        eda-synth-yosys
        eda-pnr-nextpnr
        eda-pack-gowin
        eda-program-openfpgaloader
        eda-target-tangnano9k
        eda-cst-gowin-cst
        eda-wave-vcd
        eda-sim-verilator)
    if(TARGET ${_eda_dep})
        # link_libraries only applies to targets created later.
        target_link_libraries(sigflow PRIVATE ${_eda_dep})
        link_libraries(${_eda_dep})
    endif()
endforeach()

# P0-8：主程序复用核心库（Composer 使用 eda::PluginHost）。
target_include_directories(sigflow PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/src")
target_link_libraries(sigflow PRIVATE eda_core eda_virtual_board)
target_sources(sigflow PRIVATE
    main/virtual/VirtualProjectSessionBuilder.cpp
    main/virtual/VirtualSessionController.cpp
    main/virtual/BoardRenderer.cpp
    main/virtual/VirtualBoardPanel.cpp
    main/virtual/VirtualBoardFloatFrame.cpp
    main/virtual/VirtualUartPanel.cpp
    main/virtual/VirtualCaptureArtifacts.cpp
    main/virtual/VirtualTeachingPanel.cpp
    main/virtual/FaultInjectionPanel.cpp)
if(NOT SIGFLOW_CORE_BUILD)
    target_sources(sigflow PRIVATE main/verification/VerificationCenterPanel.cpp
                                  main/verification/VerificationArtifacts.cpp)
endif()
target_link_libraries(sigflow PRIVATE sigflow_tree_sitter)
# 注：官方插件库的 include 与链接已由上方全局 include_directories/link_libraries 统一提供，此处不再重复。
# 教育版 Agent（SIGFLOW_BUILD_EDU_AGENT=ON 时链接 EDA Gateway）。
# AgentServiceController is compiled even when the optional gateway is disabled.
target_include_directories(sigflow PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/3rd/httplib")
if(TARGET eda_agent_gateway)
    target_compile_definitions(sigflow PRIVATE SIGFLOW_BUILD_EDU_AGENT=1)
    target_link_libraries(sigflow PRIVATE eda_agent_gateway)
    target_sources(sigflow PRIVATE
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentWorkspace.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentWorkspaceHost.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentDashboardDialog.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentNavigation.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentLearningPath.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentLayoutPolicy.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentRichText.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentConversation.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentSupport.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentSubmit.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentComposer.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentFormCoordinator.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentIcons.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentViewModel.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentWireProjection.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentControls.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentTokens.cpp")
endif()
# P1-5：目标 profile / 引脚库 JSON 与虚拟板注册表随构建分发。
add_custom_target(sigflow_virtual_registry
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/registry"
        "${CMAKE_BINARY_DIR}/registry"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/main/fpga/target-profiles"
        "${CMAKE_BINARY_DIR}/target-profiles")
add_dependencies(sigflow sigflow_virtual_registry)

include("${CMAKE_SOURCE_DIR}/main/virtual/DebugSupport.cmake")
option(SIGFLOW_BUILD_TESTS "Build the jobs-layer smoke tests" ON)
option(SIGFLOW_STRICT_WARNINGS
    "Enable -Wall -Wextra for the SigFlow target (portability sweep)" OFF)
if(SIGFLOW_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

option(SIGFLOW_BUILD_AGENT_GUI_TESTS "Build the Windows Edu Agent GUI reading regression" OFF)
if(WIN32 AND TARGET eda_agent_gateway AND SIGFLOW_BUILD_TESTS AND SIGFLOW_BUILD_AGENT_GUI_TESTS)
    # Reuse the application's source list and wx configuration for the native probe.
    get_target_property(_agent_gui_sources sigflow SOURCES)
    list(FILTER _agent_gui_sources INCLUDE REGEX "/agent/gui/(AgentWorkspace|AgentNavigation|AgentLearningPath|AgentLayoutPolicy|AgentRichText|AgentConversation|AgentSupport|AgentSubmit|AgentComposer|AgentIcons|AgentViewModel|AgentControls|AgentTokens)\\.cpp$")
    add_executable(edu_native_reading_smoke
        tests/agent/edu_native_reading_smoke.cpp
        cmake/sigflow.rc
        main/ui/UiTheme.cpp
        ${_agent_gui_sources})
    get_target_property(_agent_gui_includes sigflow INCLUDE_DIRECTORIES)
    get_target_property(_agent_gui_definitions sigflow COMPILE_DEFINITIONS)
    target_include_directories(edu_native_reading_smoke PRIVATE ${_agent_gui_includes})
    target_compile_definitions(edu_native_reading_smoke PRIVATE ${_agent_gui_definitions})
    if(SIGFLOW_WX_LOCAL)
        target_link_libraries(edu_native_reading_smoke PRIVATE wx::core wx::base)
    else()
        target_link_libraries(edu_native_reading_smoke PRIVATE
            "${SIGFLOW_WX_CORE_LIBRARY}" "${SIGFLOW_WX_BASE_LIBRARY}")
    endif()
    # The app copies the matching wx runtime DLLs next to this executable.
    add_dependencies(edu_native_reading_smoke sigflow)
    add_executable(edu_native_reading_runner tests/agent/edu_native_reading_runner.cpp)
    if(MINGW)
        target_link_options(edu_native_reading_runner PRIVATE -municode -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(edu_native_reading_smoke edu_native_reading_runner)
    add_test(NAME edu_native_reading_smoke
        COMMAND edu_native_reading_runner "$<TARGET_FILE:edu_native_reading_smoke>")
    set_tests_properties(edu_native_reading_smoke PROPERTIES TIMEOUT 30)
endif()

# AGUI-T02 独立试片目标（sigflow_agent_gui_probe）已于 Phase 0 移除。

# ---------------------------------------------------------------------------
# AGUI：独立测试 target 的 Windows 运行时自洽
#
# 只构建测试 target（不构建 sigflow）时，build 根目录可能还没有 wx/MinGW 运行库；
# 因此把本 target 真正依赖的 DLL 复制到**该产物自己的目录**，让 fresh build 只
# build 一个测试也能启动。移植性：非 Windows 直接返回；wx 走 target/预编译两条既有
# 分支，不引入新的查找规则。
# ---------------------------------------------------------------------------
function(agui_copy_runtime_dlls target)
    if(NOT WIN32)
        return()
    endif()

    if(SIGFLOW_WX_LOCAL)
        foreach(_agui_dep IN ITEMS core base)
            if(TARGET "wx::${_agui_dep}")
                add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "$<TARGET_FILE:wx::${_agui_dep}>"
                        "$<TARGET_FILE_DIR:${target}>/")
            endif()
        endforeach()
    else()
        # 预编译分支：沿用 sigflow 已有的 SIGFLOW_WX_DLLS 清单（可能为空）
        foreach(_agui_wx_dll IN LISTS SIGFLOW_WX_DLLS)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_agui_wx_dll}" "$<TARGET_FILE_DIR:${target}>/")
        endforeach()
    endif()

    if(SIGFLOW_MINGW_ROOT)
        foreach(_agui_mingw IN ITEMS
            libgcc_s_seh-1.dll
            libstdc++-6.dll
            libwinpthread-1.dll)
            if(EXISTS "${SIGFLOW_MINGW_ROOT}/bin/${_agui_mingw}")
                add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${SIGFLOW_MINGW_ROOT}/bin/${_agui_mingw}"
                        "$<TARGET_FILE_DIR:${target}>/")
            endif()
        endforeach()
    endif()
endfunction()

# ---------------------------------------------------------------------------
# AGUI-T03：Agent 状态 ViewModel 纯逻辑测试（无 wxWidgets、无网络）
#
#   * 目标只编译 main/agent/gui/AgentViewModel.cpp + 纯 C++ 测试，不进入 sigflow；
#   * 覆盖重复/乱序事件、旧 generation/revision/session/run、未知状态与能力、
#     大数十进制版本、等级快照、demo/live 隔离、订阅释放、共享草稿等行为；
#   * 由 SIGFLOW_BUILD_TESTS 控制（与既有测试一致，默认 ON）。
# ---------------------------------------------------------------------------
if(SIGFLOW_BUILD_TESTS AND NOT SIGFLOW_CORE_BUILD)
    add_executable(agent_view_model_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_view_model_smoke.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentViewModel.cpp")
    target_include_directories(agent_view_model_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}")
    if(WIN32)
        target_compile_definitions(agent_view_model_smoke PRIVATE
            WIN32 _WINDOWS NOPCH UNICODE _UNICODE)
    endif()
    # 独立目录 + 自洽运行库：fresh build 只 build 本 target 也能启动。
    # PRE_LINK 重建目录：即使有人在 configure 之后删掉 agent_tests，链接也不会失败。
    set_target_properties(agent_view_model_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_view_model_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:agent_view_model_smoke>")
    agui_copy_runtime_dlls(agent_view_model_smoke)
    add_test(NAME agent_view_model_smoke COMMAND $<TARGET_FILE:agent_view_model_smoke>)
    set_tests_properties(agent_view_model_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
        TIMEOUT 120)

    # N4：证据 ref 的结构化投影复用选择证据的 opaque ID 口径（单一真源）。
    add_executable(agent_wire_projection_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_wire_projection_smoke.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentWireProjection.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentViewModel.cpp"
        "${SIGFLOW_MAIN_DIR}/agent/gui/AgentSelectionContext.cpp"
        "${SIGFLOW_3RD_DIR}/json/jsoncpp.cpp")
    target_include_directories(agent_wire_projection_smoke PRIVATE
        "${SIGFLOW_MAIN_DIR}" "${SIGFLOW_3RD_DIR}")
    set_target_properties(agent_wire_projection_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_wire_projection_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:agent_wire_projection_smoke>")
    agui_copy_runtime_dlls(agent_wire_projection_smoke)
    add_test(NAME agent_wire_projection_smoke COMMAND $<TARGET_FILE:agent_wire_projection_smoke>)
endif()

# ---------------------------------------------------------------------------
# AGUI-T04：Agent Token 门面的真实链接与单位换算检查（需要 wx；控制台程序）
#
#   * 独立 target 链接 AgentTokens.cpp + UiTheme.cpp，证明门面 API 真能编进产物；
#   * 检查只做「单一来源 / 组件映射可解析 / px→point 公式 / px→DIP 与行高口径 /
#     字体构造 / 主题订阅」这些有意义的关系，不复述常量；
#   * 不写用户配置（不调用 UiTheme::SetMode）。
# ---------------------------------------------------------------------------
if(SIGFLOW_BUILD_TESTS AND NOT SIGFLOW_CORE_BUILD)
    add_executable(agent_tokens_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_tokens_smoke.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentTokens.cpp"
        "${SIGFLOW_MAIN_DIR}/ui/UiTheme.cpp")
    target_include_directories(agent_tokens_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}")
    if(WIN32)
        target_compile_definitions(agent_tokens_smoke PRIVATE
            WIN32
            _WINDOWS
            NOPCH
            WXUSINGDLL
            __WXMSW__
            UNICODE
            _UNICODE
            wxUSE_DPI_AWARE_MANIFEST=2)
    endif()
    if(SIGFLOW_WX_LOCAL)
        target_link_libraries(agent_tokens_smoke PRIVATE wx::core wx::base)
    elseif(WIN32)
        target_include_directories(agent_tokens_smoke PRIVATE
            "${SIGFLOW_WX_CONFIG_DIR}"
            "${SIGFLOW_WX_INCLUDE_DIR}")
        target_link_libraries(agent_tokens_smoke PRIVATE
            "${SIGFLOW_WX_CORE_LIBRARY}"
            "${SIGFLOW_WX_BASE_LIBRARY}")
    else()
        target_link_libraries(agent_tokens_smoke PRIVATE
            ${wxWidgets_LIBRARIES}
            Threads::Threads
            ${CMAKE_DL_LIBS})
    endif()
    set_target_properties(agent_tokens_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_tokens_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:agent_tokens_smoke>")
    agui_copy_runtime_dlls(agent_tokens_smoke)
    add_test(NAME agent_tokens_smoke COMMAND $<TARGET_FILE:agent_tokens_smoke>)
    set_tests_properties(agent_tokens_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
        TIMEOUT 120)
endif()

# ---------------------------------------------------------------------------
# AGUI-T05/T06：可复用原生控件 + 图标资源（独立开发入口与测试）
#
#   * agui_components：AgentControls / AgentIcons / AgentTokens + 既有 UiTheme/
#     UiLayoutState/UiRegionHost 的静态库，只在测试/gallery 使用，**不进入 sigflow**；
#   * agent_controls_smoke / agent_icons_smoke：两个组件的真实构建与程序事件自查；
#   * sigflow_agent_gui_gallery：可交互对照入口（默认 OFF），--smoke 离线自查、
#     --snapshot <png> 由程序自身保存客户区截图。
# ---------------------------------------------------------------------------
option(SIGFLOW_BUILD_AGENT_GUI_GALLERY
       "Build the standalone Agent component/icon gallery (AGUI-T05/T06)" OFF)

if(SIGFLOW_BUILD_TESTS OR SIGFLOW_BUILD_AGENT_GUI_GALLERY)
    add_library(agui_components STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentWorkspace.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentWorkspaceHost.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentNavigation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentLearningPath.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentLayoutPolicy.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentRichText.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentConversation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentSupport.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentSubmit.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentComposer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentFormCoordinator.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentViewModel.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentControls.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentIcons.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentTokens.cpp"
        "${SIGFLOW_MAIN_DIR}/ui/UiTheme.cpp"
        "${SIGFLOW_MAIN_DIR}/ui/UiLayoutState.cpp"
        "${SIGFLOW_MAIN_DIR}/ui/UiRegionHost.cpp")
    target_include_directories(agui_components PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}")
    if(WIN32)
        target_compile_definitions(agui_components PUBLIC
            WIN32
            _WINDOWS
            NOPCH
            WXUSINGDLL
            __WXMSW__
            UNICODE
            _UNICODE
            wxUSE_DPI_AWARE_MANIFEST=2)
    endif()
    if(SIGFLOW_WX_LOCAL)
        target_link_libraries(agui_components PUBLIC wx::core wx::base)
    elseif(WIN32)
        target_include_directories(agui_components PUBLIC
            "${SIGFLOW_WX_CONFIG_DIR}"
            "${SIGFLOW_WX_INCLUDE_DIR}")
        target_link_libraries(agui_components PUBLIC
            "${SIGFLOW_WX_CORE_LIBRARY}"
            "${SIGFLOW_WX_BASE_LIBRARY}")
    else()
        target_link_libraries(agui_components PUBLIC
            ${wxWidgets_LIBRARIES}
            Threads::Threads
            ${CMAKE_DL_LIBS})
    endif()
    if(WIN32)
        # wxGraphicsContext(GDI+) 与本项目既有控件依赖的系统库
        target_link_libraries(agui_components PUBLIC
            gdiplus msimg32 comctl32 ole32 oleaut32 uuid rpcrt4 shlwapi)
    endif()
endif()

if(SIGFLOW_BUILD_TESTS AND NOT SIGFLOW_CORE_BUILD)
    # AGUI-T12: the restricted rich-text parser is a pure module (no wxWidgets), so
    # its test links only that translation unit instead of the component library.
    add_executable(agent_rich_text_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentRichText.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_rich_text_smoke.cpp")
    target_include_directories(agent_rich_text_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}")
    set_target_properties(agent_rich_text_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_rich_text_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:agent_rich_text_smoke>")
    add_test(NAME agent_rich_text_smoke COMMAND $<TARGET_FILE:agent_rich_text_smoke>)
    set_tests_properties(agent_rich_text_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
        TIMEOUT 120)

    # AGUI-T13: the submission protocol/state machine is pure C++ too (no wxWidgets),
    # so its test links only that translation unit.
    add_executable(agent_submit_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentSubmit.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_submit_smoke.cpp")
    target_include_directories(agent_submit_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}")
    set_target_properties(agent_submit_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_submit_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:agent_submit_smoke>")
    add_test(NAME agent_submit_smoke COMMAND $<TARGET_FILE:agent_submit_smoke>)
    set_tests_properties(agent_submit_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
        TIMEOUT 120)

    # 选择证据（P0）：纯 C++ 投影，覆盖 64 KiB/UTF-8 边界、跨工程/跨 revision、
    # 路径与非法 ID 不泄露、dirty 缓冲不得冒充磁盘 source_ref。
    add_executable(agent_selection_context_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentSelectionContext.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_selection_context_smoke.cpp")
    target_include_directories(agent_selection_context_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}")
    set_target_properties(agent_selection_context_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_selection_context_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:agent_selection_context_smoke>")
    add_test(NAME agent_selection_context_smoke
             COMMAND $<TARGET_FILE:agent_selection_context_smoke>)
    set_tests_properties(agent_selection_context_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
        TIMEOUT 120)

    # 报告选择：终态 Job（成功/失败/超时/取消/拒绝）的过滤与展示文案。
    # 纯 C++ + header-only nlohmann（无 wxWidgets、无 HTTP、无文件），与 sigflow 用同一份
    # AgentReportSelection.cpp；运行中/Unknown/跨 revision/不支持能力/非法 ID 都必须被排除。
    add_executable(agent_report_selection_smoke
        "${CMAKE_CURRENT_SOURCE_DIR}/main/agent/gui/AgentReportSelection.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/agent_report_selection_smoke.cpp")
    target_include_directories(agent_report_selection_smoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SIGFLOW_MAIN_DIR}"
        "${SIGFLOW_3RD_DIR}")
    set_target_properties(agent_report_selection_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
    add_custom_command(TARGET agent_report_selection_smoke PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:agent_report_selection_smoke>")
    add_test(NAME agent_report_selection_smoke
             COMMAND $<TARGET_FILE:agent_report_selection_smoke>)
    set_tests_properties(agent_report_selection_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
        TIMEOUT 120)

    foreach(_agui_test IN ITEMS agent_controls_smoke agent_icons_smoke
                                agent_workspace_host_smoke agent_workspace_smoke
                                agent_form_coordinator_smoke agent_navigation_smoke
                                agent_learning_path_smoke agent_layout_policy_smoke
                                agent_layout_smoke agent_conversation_smoke
                                agent_composer_smoke agent_support_smoke)
        add_executable(${_agui_test}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/${_agui_test}.cpp")
        target_link_libraries(${_agui_test} PRIVATE agui_components)
        set_target_properties(${_agui_test} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests")
        add_custom_command(TARGET ${_agui_test} PRE_LINK
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${_agui_test}>")
        agui_copy_runtime_dlls(${_agui_test})
        add_test(NAME ${_agui_test} COMMAND $<TARGET_FILE:${_agui_test}>)
        set_tests_properties(${_agui_test} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/agent_tests"
            TIMEOUT 120)
    endforeach()
endif()

if(SIGFLOW_BUILD_AGENT_GUI_GALLERY)
    add_executable(sigflow_agent_gui_gallery
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/AgentComponentGalleryMain.cpp")
    target_link_libraries(sigflow_agent_gui_gallery PRIVATE agui_components)
    set_target_properties(sigflow_agent_gui_gallery PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    add_custom_command(TARGET sigflow_agent_gui_gallery PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:sigflow_agent_gui_gallery>")
    agui_copy_runtime_dlls(sigflow_agent_gui_gallery)
    message(STATUS "[agui-t05/t06] 组件与图标 gallery 已加入: sigflow_agent_gui_gallery")

    if(SIGFLOW_BUILD_TESTS)
        add_test(NAME sigflow_agent_gui_gallery_smoke
                 COMMAND $<TARGET_FILE:sigflow_agent_gui_gallery> --smoke)
        set_tests_properties(sigflow_agent_gui_gallery_smoke PROPERTIES
            WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
            TIMEOUT 120)
    endif()
endif()

# ---------------------------------------------------------------------------
# 可选：FPGA 工具链（yosys / nextpnr / apicula）源码获取 + 本地编译
#
# 默认关闭，不影响普通构建；开启后：
#   cmake -S . -B build -DSIGFLOW_FETCH_FPGA_TOOLS=ON
#   cmake --build build --target sigflow_fpga_tools -j
# Windows 与 Linux 由 FetchContent 下载**同一套源码**，各自本地编译，
# 产物落位到 external/fpga-tools/runtime/，主程序无需改动即可找到。
# 详见 cmake/FpgaTools.cmake。
# ---------------------------------------------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/FpgaTools.cmake")

# =============================================================================
# 调试 UART 的 libftdi 直连传输层（可选，见 main/debug/FtdiTransport.cpp）
#
# Tang Nano 9K 的板载 BL702 只是"模仿" FT2232：实测同一个 PING 帧，
#   * libftdi 直连（绕过内核驱动）能收到合法 Pong；而 /dev/ttyUSBx(ftdi_sio)
#     路径完全没有应答 —— 模拟层没有真正实现 ftdi_sio 用的 UART 厂商命令；
#   * 且 libftdi 打开设备会 detach ftdi_sio，烧录后调试串口的 tty 常常消失。
# 因此调试 UART 优先走 libftdi 直连。libftdi 由 FPGA 工具链模块源码构建并落位在
#   external/fpga-tools/runtime/deps/libftdi
# 找不到时本传输层不编译，自动回退到串口传输层。
# =============================================================================
set(SIGFLOW_LIBFTDI_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/external/fpga-tools/runtime/deps/libftdi"
    CACHE PATH "libftdi 安装前缀（默认用 FPGA 工具链的源码构建产物）")

find_path(SIGFLOW_LIBFTDI_INCLUDE_DIR NAMES libftdi1/ftdi.h
          HINTS "${SIGFLOW_LIBFTDI_ROOT}/include")
find_library(SIGFLOW_LIBFTDI_LIBRARY NAMES ftdi1
             HINTS "${SIGFLOW_LIBFTDI_ROOT}/lib")

if(SIGFLOW_LIBFTDI_INCLUDE_DIR AND SIGFLOW_LIBFTDI_LIBRARY)
    target_include_directories(sigflow PRIVATE "${SIGFLOW_LIBFTDI_INCLUDE_DIR}")
    target_link_libraries(sigflow PRIVATE "${SIGFLOW_LIBFTDI_LIBRARY}")
    target_compile_definitions(sigflow PRIVATE SIGFLOW_HAVE_LIBFTDI=1)
    set_target_properties(sigflow PROPERTIES
        BUILD_RPATH "${SIGFLOW_LIBFTDI_ROOT}/lib"
        INSTALL_RPATH "${SIGFLOW_LIBFTDI_ROOT}/lib")
    message(STATUS "[debug] libftdi 直连传输层: 启用 (${SIGFLOW_LIBFTDI_LIBRARY})")
else()
    message(STATUS "[debug] libftdi 直连传输层: 未找到 libftdi，调试 UART 回退到串口")
endif()

# =============================================================================
# 运行库自洽落位（Linux）
#
# sigflow 链接的系统库（libpcre2-32、libftdi1 等"不太常用"的包）并非所有
# 运行环境都装了——典型是 openKylin 的 KARE 沙箱终端，/usr 是独立快照，
# 启动即报 "cannot open shared object file: libXXX.so.N"。
# 链接后对二进制做一次 ldd，把非基础、非项目内的依赖整体拷进 RUNPATH
# 指向的目录（见 cmake/StageRuntimeLibs.cmake），使 build 产物自洽。
# =============================================================================
set(SIGFLOW_RUNTIME_LIBS_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/external/fpga-tools/runtime/deps/sigflow-libs"
    CACHE PATH "sigflow 系统侧运行库的落位目录（RPATH 指向）")
set_property(TARGET sigflow APPEND PROPERTY BUILD_RPATH "${SIGFLOW_RUNTIME_LIBS_DIR}")
set_property(TARGET sigflow APPEND PROPERTY INSTALL_RPATH "${SIGFLOW_RUNTIME_LIBS_DIR}")
if(UNIX AND NOT APPLE)
    # 关键：DT_RUNPATH 只作用于可执行文件的**直接** NEEDED；间接依赖
    #（如 libpcre2-32，NEEDED 于 libwx_baseu，而 wx 库自身无 RPATH）
    # 不查主程序的 RUNPATH → 落位目录形同虚设。改用旧式 DT_RPATH
    #（沿 loader 链继承，对全部传递依赖生效），使落位目录真正兜底。
    target_link_options(sigflow PRIVATE "-Wl,--disable-new-dtags")
endif()
if(UNIX)
    add_custom_command(TARGET sigflow POST_BUILD
        COMMAND ${CMAKE_COMMAND}
                -DBIN=$<TARGET_FILE:sigflow>
                -DDST=${SIGFLOW_RUNTIME_LIBS_DIR}
                -DROOT=${CMAKE_CURRENT_SOURCE_DIR}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageRuntimeLibs.cmake"
        COMMENT "[debug] 运行库自洽落位 -> ${SIGFLOW_RUNTIME_LIBS_DIR}"
        VERBATIM)
endif()

# ---------------------------------------------------------------------------
# 双版本（Edu/Pro）与可选插件
#
# 单代码库、双构建目标：SIGFLOW_EDITION 先落地"版本标识"（编译期宏
# SIGFLOW_EDITION），后续特性开关/发布包按它分化。
# ---------------------------------------------------------------------------
set(SIGFLOW_EDITION "dev" CACHE STRING "产品版本：edu | pro | dev（同一代码库、双构建目标）")
set_property(CACHE SIGFLOW_EDITION PROPERTY STRINGS edu pro dev)
target_compile_definitions(sigflow PRIVATE SIGFLOW_EDITION="${SIGFLOW_EDITION}")
message(STATUS "[edition] ${SIGFLOW_EDITION}")



# The separately distributed RTL workspace is absent from a Git-only checkout.
option(SIGFLOW_BUILD_RTL_VIEWER "Build the Lab_Bear2 RTL engine, viewer and dependent tools" ON)
if(SIGFLOW_BUILD_RTL_VIEWER AND NOT SIGFLOW_CORE_BUILD)
# ---------------------------------------------------------------- rtlviewer
# Standalone RTL schematic viewer: load a .v, synthesize with the bundled yosys,
# draw the netlist as a schematic.  See Lab_Bear2/RTL_Viewer_Bear2/src/main.cpp and
# docs/quartus-rtl-viewer/README.md.
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-engine"
    "${CMAKE_CURRENT_BINARY_DIR}/rtl-engine-embedded")

# The identity codec and the SHA-256 helper are the lowest layer: the session
# engine and the U2 modules both need them, so they live in their own library and
# neither of the two above has to depend on the other.
add_library(graph-edit-identity STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/identity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-sync/src/source_map.cpp")
target_include_directories(graph-edit-identity PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-sync/src"
    "${SIGFLOW_3RD_DIR}")
target_compile_features(graph-edit-identity PUBLIC cxx_std_20)

add_library(graph-edit-core STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/engine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/project.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/frontend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/graph.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/graph_verify.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/layout.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/draft.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/support.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/session_store.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/transaction.cpp")
target_include_directories(graph-edit-core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-sync/src"
    "${SIGFLOW_3RD_DIR}")
target_compile_features(graph-edit-core PUBLIC cxx_std_20)
target_link_libraries(graph-edit-core PUBLIC graph-edit-identity graph-edit-u2)
target_link_libraries(graph-edit-core PRIVATE sigflow_rtl_engine)

add_executable(rtlviewer WIN32
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/view_kit.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/main.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/RtlWorkbenchPanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/sg_editor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/sg_editor_frame.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/sg_library_panel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/sg_port_inspector.cpp")
target_link_libraries(rtlviewer PRIVATE graph-edit-core graph-edit-u2 eda_rtl_project eda_rtl_sim)
target_compile_definitions(rtlviewer PRIVATE RTLVIEWER_ENABLE_WORKBENCH=1)

# Performance U9.2: optional wxGL path for RTL Viewer. Off by default and selected there only
# when SGRAPH_PERF_BACKEND=1, because its wxGraphicsContext path remains the verified default.
# Verilog Atlas is a separate target and uses SgGlCanvas as its primary graph path with a CPU
# software fallback; see src/sg_gl_canvas.h for shared backend limits.
option(SIGFLOW_RTL_VIEWER_WXGL
       "Build the wxGL graph rendering prototype (performance U9.2)" OFF)
if(SIGFLOW_RTL_VIEWER_WXGL)
    target_sources(rtlviewer PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/sg_gl_canvas.cpp")
    # The frame code has to know whether the prototype exists before it can offer it at run time;
    # without this macro the viewer would carry a dead "SGRAPH_PERF_BACKEND=gl" branch that only
    # fails at link time.
    target_compile_definitions(rtlviewer PRIVATE SIGFLOW_RTL_VIEWER_WXGL=1)
    # wxGLCanvas lives in wx's own GL library, not in wxcore: without this the prototype
    # compiles and then fails to link on wxGLCanvas::SwapBuffers and friends.
    if(TARGET wx::gl)
        target_link_libraries(rtlviewer PRIVATE wx::gl)
    elseif(TARGET wxgl)
        target_link_libraries(rtlviewer PRIVATE wxgl)
    else()
        message(WARNING
            "[u9.2] SIGFLOW_RTL_VIEWER_WXGL=ON but no wx GL library target is available "
            "(wx::gl / wxgl). The prototype will not link; either configure wxWidgets "
            "with wxUSE_GLCANVAS=ON, or leave this option OFF.")
    endif()
    if(WIN32)
        target_link_libraries(rtlviewer PRIVATE opengl32)
    endif()
    message(STATUS "[u9.2] wxGL rendering prototype compiled in "
                   "(select it at run time with SGRAPH_PERF_BACKEND=1)")
endif()

# Verilog Project Atlas is a separate read-only project understanding workbench.  It
# consumes the same versioned JSON context as the loopback Agent API and reuses the
# wxGL batching/text-atlas renderer as a backend, with a wx software fallback.
option(SIGFLOW_BUILD_VERILOG_ATLAS "Build the Verilog Project Atlas desktop application" ON)
if(SIGFLOW_BUILD_VERILOG_ATLAS AND WIN32 AND TARGET wx::core AND TARGET wx::base)
    add_library(atlas-scene STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9p_scene.cpp")
    target_include_directories(atlas-scene PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/include"
        "${SIGFLOW_3RD_DIR}")
    target_compile_features(atlas-scene PUBLIC cxx_std_20)

    add_executable(verilog-atlas WIN32
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/Verilog_Project_Atlas/native/atlas_app.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/sg_gl_canvas.cpp")
    target_include_directories(verilog-atlas PRIVATE
        "${SIGFLOW_3RD_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src")
    target_compile_features(verilog-atlas PRIVATE cxx_std_20)
    option(SIGFLOW_ATLAS_DEBUG_SYMBOLS "Keep symbols in the Atlas executable for runtime diagnostics" ON)
    if(MINGW AND SIGFLOW_ATLAS_DEBUG_SYMBOLS)
        target_compile_options(verilog-atlas PRIVATE -g)
        target_link_options(verilog-atlas PRIVATE -g)
    endif()
    target_compile_definitions(verilog-atlas PRIVATE
        ATLAS_ROOT_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/Verilog_Project_Atlas\"
        NOMINMAX)
    target_link_libraries(verilog-atlas PRIVATE atlas-scene wx::core wx::base)
    if(TARGET wx::gl)
        target_link_libraries(verilog-atlas PRIVATE wx::gl)
    elseif(TARGET wxgl)
        target_link_libraries(verilog-atlas PRIVATE wxgl)
    else()
        message(FATAL_ERROR "Verilog Atlas needs wxWidgets built with wxUSE_GLCANVAS=ON")
    endif()
    if(WIN32)
        target_link_libraries(verilog-atlas PRIVATE opengl32)
        foreach(_atlas_wx_runtime core base gl)
            if(TARGET "wx::${_atlas_wx_runtime}")
                add_custom_command(TARGET verilog-atlas POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "$<TARGET_FILE:wx::${_atlas_wx_runtime}>"
                        "$<TARGET_FILE_DIR:verilog-atlas>/")
            endif()
        endforeach()
    endif()
elseif(SIGFLOW_BUILD_VERILOG_ATLAS AND NOT WIN32)
    message(STATUS "Verilog Atlas is currently Windows-only because it reuses the WGL-backed SigFlow wxGL canvas")
endif()

add_executable(rtlviewer-atomic-test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src/atomic_replace_test.cpp")

# ------------------------------------------------- graph-edit migration acceptance
# graph-edit-cli is the scripted JSON driver used by the Python/C++ differential
# corpus (tools/graph-edit-cpp/tests/differential). It is NOT part of the product
# runtime: the viewer links graph-edit-core in-process and never spawns Python.
add_executable(graph-edit-cli
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/cli.cpp")
target_link_libraries(graph-edit-cli PRIVATE graph-edit-core)

# perf/session_bench measures the engine calls the viewer makes (Open, State,
# Apply, Undo, Redo) without the CLI envelope, which would dominate the timing.
add_executable(session-bench
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/perf/session_bench.cpp")
target_link_libraries(session-bench PRIVATE graph-edit-core)

add_executable(graph-edit-codec-test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/codec_test.cpp")
target_link_libraries(graph-edit-codec-test PRIVATE graph-edit-core)

add_executable(graph-edit-transaction-test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/transaction_test.cpp")
target_link_libraries(graph-edit-transaction-test PRIVATE graph-edit-core)

add_executable(graph-edit-snapshot-probe
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/snapshot_probe.cpp")
target_link_libraries(graph-edit-snapshot-probe PRIVATE graph-edit-core)

add_executable(graph-edit-frontend-test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/frontend_test.cpp")
target_link_libraries(graph-edit-frontend-test PRIVATE graph-edit-core)
add_test(NAME graph-edit-u1-frontend COMMAND graph-edit-frontend-test)

# ------------------------------------------------------- U2 layered IR / identity
# U2.1-U2.7 live in one static library so the viewer, the CLI and every
# acceptance driver share a single implementation of the six layer contracts,
# the type/value rules, the behavioural model, object identity, revisions, the
# cross-layer invariants and the component library contract.
#
# graph-edit-u2 depends on graph-edit-core only for the existing identity codec
# and the SHA-256 helper; it deliberately adds no Yosys, wx or network surface.
add_library(graph-edit-u2 STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_layers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_types.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_behavior.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_identity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_store.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_invariants.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_component.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_session.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_library.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_behavior_scope.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_analysis_storage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_source.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_analysis.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_candidate.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_textpatch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_verify.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_post.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_emit.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_fragment.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_paste.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_import.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_provenance.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_resolve.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_expr.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_incremental.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_template.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/analysis_cli.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_fsm.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_delta.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_intended.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_pipeline.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_reference.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_replay.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_equiv.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_verify_facade.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_lower.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_events.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_evidence.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_bits.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_query.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_select.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_provcheck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_hierarchy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_capability.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_behaviour_guard.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_contract.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_paste_apply.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_extract.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_library_ops.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_registry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_reference_object.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_cross_project.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u6_buffers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u6_build_queue.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u6_merge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u6_rebase.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_patchplan.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_localpatch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_region.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_structure.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_multiconfig.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_groups.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_reparse.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u7_emit.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_status.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_reference.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_preserve.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_sequential.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_fourstate.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_manifest.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_negative.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u8_component_proof.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_transaction.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_wal.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_recovery.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_faults.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_deps.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_cache.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_perf.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9_library.cpp"
    # Performance U9.1-U9.3 (a different numbering space from the U9 write-path items
    # above): staged trace, background scheduler and publish gate, scene index, and the
    # incremental synthesis/provenance policy.  See
    # docs/architecture/rtl-editing-ir/upgrade/U9_1_U9_3_PERFORMANCE_PLAN.md.
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9p_trace.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9p_scheduler.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9p_scene.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9p_incremental.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u9p_worker.cpp"
    # Block addressed graphs (U2 item B): a graph cut into content addressed
    # blocks so a publish only encodes the blocks that moved.
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_graph_blocks.cpp"
    # Port Inspector (U6): the read-only fact sheet the port panel and every
    # pre-edit validation are built on.
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_port_facts.cpp"
    # Port Inspector (U6 P2): the edit-grade declaration span, which the scanner
    # alone cannot give (untrimmed, comments inside, body-style names misread).
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_port_decl.cpp"
    # Port Inspector (U6 P3): the rename plan over those spans, applied through
    # the audited span patcher so a failed edit leaves every file untouched.
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_port_edit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/u2_port_panel.cpp")
target_include_directories(graph-edit-u2 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/include")
target_compile_features(graph-edit-u2 PUBLIC cxx_std_20)
target_link_libraries(graph-edit-u2 PUBLIC graph-edit-identity graph-edit-core)

# One acceptance driver per U2 item. Each prints PASS/FAIL per check plus a
# single SUMMARY line and returns non-zero when anything failed.
set(SIGFLOW_U2_TESTS
    # Layout hot path: column rank, edge derivation, previous-layout reuse.
    layout_test
    graph_verify_test
    u2_layers_test
    u2_types_test
    u2_behavior_test
    u2_identity_test
    u2_store_test
    graph_blocks_test
    digest_identity_test
    prune_test
    undo_redo_test
    split_definition_test
    structural_ops_test
    port_facts_test
    port_decl_test
    port_edit_test
    port_rename_candidate_test
    port_commit_test
    port_panel_test
    u2_invariants_test
    u2_component_test
    u2_library_test
    u2_analysis_test
    u2_source_test
    u2_candidate_test
    u2_textpatch_test
    u2_verify_test
    u2_post_test
    u2_emit_test
    u2_fragment_test
    u2_paste_test
    u2_import_test
    u2_provenance_test
    u2_resolve_test
    u2_expr_test
    u2_incremental_test
    u2_template_test
    u2_analysis_cli_test
    u2_fsm_test
    u2_delta_test
    u2_intended_test
    u2_pipeline_test
    u2_reference_test
    u2_replay_test
    u2_equiv_test
    u2_verify_facade_test
    u2_lower_test
    u2_events_test
    u2_evidence_test
    u2_bits_test
    u2_query_test
    u2_select_test
    u2_provcheck_test
    u2_control_test
    u2_combopt_test
    u2_hierarchy_test
    u2_proclower_test
    u2_capability_test
    u2_behaviour_guard_test
    u2_contract_test
    u2_draft_experience_test
    u2_paste_apply_test
    u2_paste_op_test
    u2_structure_family_test
    u2_logic_family_test
    u2_sequential_family_test
    u2_extract_test
    u2_library_ops_test
    u2_registry_test
    u2_reference_object_test
    u2_bind_port_test
    u2_cross_project_test
    u6_buffers_test
    u6_build_queue_test
    u6_merge_test
    u6_rebase_test
    u6_sync_scenarios_test
    u7_patchplan_test
    u7_localpatch_test
    u7_region_test
    u7_structure_test
    u7_multiconfig_test
    u7_groups_test
    u7_reparse_test
    u7_emit_test
    u8_status_test
    u8_reference_test
    u8_preserve_test
    u8_sequential_test
    u8_fourstate_test
    u8_manifest_test
    u8_negative_test
    u8_component_proof_test
    u9_transaction_test
    u9_wal_test
    u9_recovery_test
    u9_fault_matrix_test
    u9_deps_test
    u9_cache_test
    u9_perf_test
    u9_library_test
    # Performance U9.1-U9.3 acceptance drivers.
    u9p_trace_test
    u9p_scheduler_test
    u9p_scene_test
    u9p_incremental_test
    u9p_worker_test)
set(SIGFLOW_U2_TEST_TARGETS "")

foreach(_u2_test IN LISTS SIGFLOW_U2_TESTS)
    set(_u2_target "graph-edit-${_u2_test}")
    add_executable(${_u2_target}
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/${_u2_test}.cpp")
    target_include_directories(${_u2_target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
    target_link_libraries(${_u2_target} PRIVATE graph-edit-u2)
    if(_u2_test STREQUAL "u2_library_test" OR _u2_test STREQUAL "u2_import_test")
        target_compile_definitions(${_u2_target} PRIVATE
            U2_BASIC_LIBRARY_PATH="${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/library/sigflow.basic.json")
    endif()
    if(SIGFLOW_BUILD_TESTS)
        add_test(NAME ${_u2_target} COMMAND ${_u2_target})
    endif()
    list(APPEND SIGFLOW_U2_TEST_TARGETS ${_u2_target})
endforeach()

# End-to-end session path: FreezeProject -> frontend -> layered bundle ->
# immutable revision -> reopen -> edit -> reference invalidation. It needs the
# real frontend, so it is registered next to the other U2 drivers rather than in
# the standalone U2 corpus.
add_executable(graph-edit-u2_session_e2e_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_session_e2e_test.cpp")
target_include_directories(graph-edit-u2_session_e2e_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
target_link_libraries(graph-edit-u2_session_e2e_test PRIVATE graph-edit-u2 graph-edit-core)
list(APPEND SIGFLOW_U2_TEST_TARGETS graph-edit-u2_session_e2e_test)
if(SIGFLOW_BUILD_TESTS)
    add_test(NAME graph-edit-u2_session_e2e_test COMMAND graph-edit-u2_session_e2e_test)
endif()

# Independent oracle: the embedded Yosys frontend and optimiser constant-fold the
# same expressions, so the U2 type/value rules are checked against Verilog rather
# than against a second hand-written evaluator.
add_executable(graph-edit-u2_yosys_reference_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_yosys_reference_test.cpp")
target_include_directories(graph-edit-u2_yosys_reference_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
target_link_libraries(graph-edit-u2_yosys_reference_test PRIVATE graph-edit-u2 graph-edit-core)

# U2.7 end to end: a project that ships component-library.json is locked to that
# library, the lock is mirrored content addressed, persisted instances are
# validated against it, and a drift or missing library is refused.
add_executable(graph-edit-u2_component_library_e2e_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_component_library_e2e_test.cpp")
target_include_directories(graph-edit-u2_component_library_e2e_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
target_compile_definitions(graph-edit-u2_component_library_e2e_test PRIVATE
    U2_BASIC_LIBRARY_PATH="${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/library/sigflow.basic.json")
target_link_libraries(graph-edit-u2_component_library_e2e_test PRIVATE graph-edit-u2 graph-edit-core)

# U2.3 on real multi-module RTL: scoped identity, no-guess facts, semantic layer
# and versioning, with an independent Yosys structural cross-check.
add_executable(graph-edit-u2_behavior_scope_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_behavior_scope_test.cpp")
target_include_directories(graph-edit-u2_behavior_scope_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
target_link_libraries(graph-edit-u2_behavior_scope_test PRIVATE graph-edit-u2 graph-edit-core)

# Cross-process single writer: a real child process owns the work directory.
add_executable(graph-edit-u2_writer_lease_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_writer_lease_test.cpp")
target_include_directories(graph-edit-u2_writer_lease_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
target_link_libraries(graph-edit-u2_writer_lease_test PRIVATE graph-edit-u2 graph-edit-core)
target_link_libraries(graph-edit-u2_control_test PRIVATE graph-edit-u2 graph-edit-core)
target_link_libraries(graph-edit-u2_combopt_test PRIVATE graph-edit-u2 graph-edit-core)
target_link_libraries(graph-edit-u2_hierarchy_test PRIVATE graph-edit-u2 graph-edit-core)
target_link_libraries(graph-edit-u2_proclower_test PRIVATE graph-edit-u2 graph-edit-core)
target_link_libraries(graph-edit-u2_draft_experience_test PRIVATE graph-edit-u2 graph-edit-core)

# U5.2: the gesture state machine is header-only so it can be tested without wx.
add_executable(graph-edit-u5_gesture_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u5_gesture_test.cpp")
target_include_directories(graph-edit-u5_gesture_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/src")

list(APPEND SIGFLOW_U2_TEST_TARGETS graph-edit-u2_writer_lease_test)
if(SIGFLOW_BUILD_TESTS)
    add_test(NAME graph-edit-u2_writer_lease_test COMMAND graph-edit-u2_writer_lease_test)
endif()
list(APPEND SIGFLOW_U2_TEST_TARGETS graph-edit-u2_behavior_scope_test)
if(SIGFLOW_BUILD_TESTS)
    add_test(NAME graph-edit-u2_behavior_scope_test COMMAND graph-edit-u2_behavior_scope_test)
endif()
list(APPEND SIGFLOW_U2_TEST_TARGETS graph-edit-u2_component_library_e2e_test)
if(SIGFLOW_BUILD_TESTS)
    add_test(NAME graph-edit-u2_component_library_e2e_test COMMAND graph-edit-u2_component_library_e2e_test)
endif()
list(APPEND SIGFLOW_U2_TEST_TARGETS graph-edit-u2_yosys_reference_test)
if(SIGFLOW_BUILD_TESTS)
    add_test(NAME graph-edit-u2_yosys_reference_test COMMAND graph-edit-u2_yosys_reference_test)
endif()

# The acceptance drivers load sigflow_rtl_engine at run time; without this copy
# they would exercise a stale DLL from a previous build.
if(WIN32)
    foreach(_graph_edit_tool graph-edit-cli graph-edit-snapshot-probe graph-edit-transaction-test graph-edit-codec-test graph-edit-frontend-test ${SIGFLOW_U2_TEST_TARGETS})
        add_custom_command(TARGET ${_graph_edit_tool} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:sigflow_rtl_engine>" "$<TARGET_FILE_DIR:${_graph_edit_tool}>/")
    endforeach()
endif()

target_include_directories(rtlviewer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-engine"
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-sync/src"
    "${SIGFLOW_3RD_DIR}")

if(WIN32)
    target_compile_definitions(rtlviewer PRIVATE
        WIN32 _WINDOWS NOPCH WXUSINGDLL __WXMSW__ UNICODE _UNICODE
        wxUSE_DPI_AWARE_MANIFEST=2)
endif()

if(SIGFLOW_WX_LOCAL)
    target_link_libraries(rtlviewer PRIVATE wx::core wx::base)
elseif(WIN32)
    target_include_directories(rtlviewer PRIVATE
        "${SIGFLOW_WX_CONFIG_DIR}" "${SIGFLOW_WX_INCLUDE_DIR}")
    target_link_libraries(rtlviewer PRIVATE
        "${SIGFLOW_WX_CORE_LIBRARY}" "${SIGFLOW_WX_BASE_LIBRARY}")
else()
    target_link_libraries(rtlviewer PRIVATE ${wxWidgets_LIBRARIES})
endif()

if(WIN32 AND SIGFLOW_WX_LOCAL)
    add_custom_command(TARGET rtlviewer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:wx::core>" "$<TARGET_FILE_DIR:rtlviewer>/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:wx::base>" "$<TARGET_FILE_DIR:rtlviewer>/")
endif()

if(WIN32)
    add_custom_command(TARGET rtlviewer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:sigflow_rtl_engine>" "$<TARGET_FILE_DIR:rtlviewer>/")
    add_custom_command(TARGET sigflow POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:sigflow_rtl_engine>" "$<TARGET_FILE_DIR:sigflow>/")
endif()
target_include_directories(sigflow PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/rtl-engine"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/src/eda-platform")
target_link_libraries(sigflow PRIVATE sigflow_rtl_engine)

# U2.3 on real RTL: the frozen frontend parses the fixture and the AST importer
# derives the process/storage model, which is then checked by the U2.3 rules.
add_executable(graph-edit-u2_behavior_ast_test
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_behavior_ast_test.cpp")
target_include_directories(graph-edit-u2_behavior_ast_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests")
target_link_libraries(graph-edit-u2_behavior_ast_test PRIVATE graph-edit-u2 graph-edit-core)
list(APPEND SIGFLOW_U2_TEST_TARGETS graph-edit-u2_behavior_ast_test)
if(SIGFLOW_BUILD_TESTS)
    add_test(NAME graph-edit-u2_behavior_ast_test COMMAND graph-edit-u2_behavior_ast_test)
endif()

# ---------------------------------------------------------------------------
# N1-T04: four negative-regression classes for the draft/acceptance fixes.
#   * expandable candidate that changed behaviour must not claim equivalence
#   * a failed configure must stay non-zero (no forced success exit)
#   * an old equivalent:true receipt is downgraded to legacy_unverified
#   * stale tokens / externally modified sources are refused on commit
# The C++ driver covers the first, third and fourth class; the Python tests
# cover configure failure and the runner/documentation contract.  PowerShell is
# detected by the Python test (pwsh first, then powershell).
# ---------------------------------------------------------------------------
if(SIGFLOW_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME he9_n1_04_draft_behavior
        COMMAND graph-edit-u2_draft_experience_test)
    add_test(NAME he9_n1_04_transaction
        COMMAND graph-edit-transaction-test)
    add_test(NAME he9_n1_04_configure_failure
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/humannize/n1_acceptance/test_configure_failure.py")
    # These drivers create scratch trees under TEMP.  A host TEMP outside the
    # workspace may be denied to child processes, so pin them to the build tree.
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/n1-tmp")
    set_tests_properties(
        he9_n1_04_draft_behavior
        he9_n1_04_transaction
        he9_n1_04_configure_failure
        PROPERTIES
            LABELS "n1;n1-t04;negative"
            ENVIRONMENT "TEMP=${CMAKE_BINARY_DIR}/n1-tmp;TMP=${CMAKE_BINARY_DIR}/n1-tmp")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/humannize/n1_acceptance/test_runner_contract.py")
        add_test(NAME he9_n1_04_runner_contract
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/humannize/n1_acceptance/test_runner_contract.py")
        set_tests_properties(he9_n1_04_runner_contract
            PROPERTIES LABELS "n1;n1-t04;negative")
    endif()
endif()

endif() # SIGFLOW_BUILD_RTL_VIEWER

# Audit the final app/plugin imports using only staged runtime DLLs and Windows.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WindowsRuntimeAudit.cmake")
