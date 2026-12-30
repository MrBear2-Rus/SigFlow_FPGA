# jobs 层冒烟测试：无 GUI，仅 wxBase + jsoncpp
set(JOB_TESTS_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/job_tests.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/PlatformProcess.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/JobService.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/Sha256.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/ToolJobs.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaPackService.cpp"
    "${SIGFLOW_MAIN_DIR}/platform/DynamicLibrary.cpp"
    "${SIGFLOW_MAIN_DIR}/platform/LocalPipe.cpp"
    "${SIGFLOW_3RD_DIR}/json/jsoncpp.cpp"
)

add_executable(job_tests ${JOB_TESTS_SOURCES})

# 插件化后 job_tests 直接编译 main/fpga/*.cpp（它们 #include 插件的头）
file(GLOB SIGFLOW_PLUGIN_INCLUDE_DIRS CONFIGURE_DEPENDS
     "${CMAKE_SOURCE_DIR}/InnerPlugin/*/include")

target_include_directories(job_tests PRIVATE
    "${SIGFLOW_MAIN_DIR}"
    "${SIGFLOW_3RD_DIR}"
    "${CMAKE_SOURCE_DIR}/core/src"
    ${SIGFLOW_PLUGIN_INCLUDE_DIRS}
)

# 这些薄封装把实现委托给 core 与官方插件静态库，必须链接
foreach(_eda_lib eda_platform eda-synth-yosys eda-pnr-nextpnr eda-pack-gowin
                 eda-program-openfpgaloader eda-target-tangnano9k eda-cst-gowin-cst
                 eda-wave-vcd eda-sim-verilator)
    if(TARGET ${_eda_lib})
        target_link_libraries(job_tests PRIVATE ${_eda_lib})
    endif()
endforeach()

# ---- wxBase：本地源码 / 预编译 / 系统 三选一 ----
if(SIGFLOW_WX_LOCAL)
    if(WIN32)
        target_compile_definitions(job_tests PRIVATE
            WIN32 _WINDOWS NOPCH WXUSINGDLL __WXMSW__ UNICODE _UNICODE)
    endif()
    target_link_libraries(job_tests PRIVATE wx::base)
elseif(WIN32)
    target_include_directories(job_tests PRIVATE
        "${SIGFLOW_WX_CONFIG_DIR}"
        "${SIGFLOW_WX_INCLUDE_DIR}"
    )
    target_compile_definitions(job_tests PRIVATE
        WIN32 _WINDOWS NOPCH WXUSINGDLL __WXMSW__ UNICODE _UNICODE)
    find_library(JOB_TESTS_WX_BASE_LIBRARY NAMES wx_baseu-3.3 wx_baseu-3.2 wxbase33ud wxbase32ud
        PATHS "${SIGFLOW_WX_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    target_link_libraries(job_tests PRIVATE "${JOB_TESTS_WX_BASE_LIBRARY}")
    file(GLOB JOB_TESTS_WX_RUNTIME_DLLS
        "${SIGFLOW_WX_LIB_DIR}/../bin/*.dll"
        "${SIGFLOW_WX_LIB_DIR}/*.dll")
    foreach(WX_DLL ${JOB_TESTS_WX_RUNTIME_DLLS})
        add_custom_command(TARGET job_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WX_DLL}"
                    "$<TARGET_FILE_DIR:job_tests>/")
    endforeach()
else()
    foreach(SIGFLOW_WX_BASE_NAME IN ITEMS wx_baseu-3.2 wx_baseu-3.3 wx_baseu)
        find_library(JOB_TESTS_WX_BASE_LIBRARY NAMES ${SIGFLOW_WX_BASE_NAME})
        if(JOB_TESTS_WX_BASE_LIBRARY)
            break()
        endif()
    endforeach()
    if(NOT JOB_TESTS_WX_BASE_LIBRARY)
        message(WARNING
            "wxBase library not found; job_tests may fail to link. "
            "Install wxWidgets or set -DJOB_TESTS_WX_BASE_LIBRARY=<path>.")
    endif()
    target_link_libraries(job_tests PRIVATE ${JOB_TESTS_WX_BASE_LIBRARY})
endif()

# 线程（Linux）；Windows 无需额外系统库（哈希改用 jobs/Sha256）
if(NOT WIN32)
    target_link_libraries(job_tests PRIVATE Threads::Threads)
endif()

# 本地 wx 构建：把 wx DLL 拷到测试可执行文件旁
if(SIGFLOW_WX_LOCAL AND WIN32)
    file(GLOB_RECURSE JOB_TESTS_WX_LOCAL_DLLS
        "${CMAKE_BINARY_DIR}/wxWidgets/*.dll"
        "${CMAKE_BINARY_DIR}/wxWidgets/**/*.dll"
    )
    foreach(WX_DLL ${JOB_TESTS_WX_LOCAL_DLLS})
        add_custom_command(TARGET job_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WX_DLL}"
                    "$<TARGET_FILE_DIR:job_tests>/")
    endforeach()
endif()

add_test(NAME job_tests COMMAND job_tests)

# ---------------------------------------------------------------------------
# fpga_flow_probe：无 GUI 的 FPGA 工具链探针
#
# 直接调用 SigFlow 内部的 FPGA 代码路径（脚本生成 / 进程执行 / 日志解析 /
# 产物校验 / nextpnr Prepare+Finalize），不启动主程序。
# 只链接 wxBase，不碰任何 GUI 源文件。
# ---------------------------------------------------------------------------
set(FPGA_PROBE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/fpga_flow_probe.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaYosysRuntime.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaYosysScriptGenerator.cpp"
    "${SIGFLOW_MAIN_DIR}/FpgaYosysExecutor.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaYosysReport.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaYosysLogParser.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrExecutor.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrReport.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/NextpnrLogParser.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/CstValidator.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaConstraint.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/FpgaPinData.cpp"
    "${SIGFLOW_MAIN_DIR}/fpga/ArtifactValidator.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/PlatformProcess.cpp"
    "${SIGFLOW_MAIN_DIR}/jobs/Sha256.cpp"
    "${SIGFLOW_3RD_DIR}/json/jsoncpp.cpp"
)

add_executable(fpga_flow_probe ${FPGA_PROBE_SOURCES})

target_include_directories(fpga_flow_probe PRIVATE
    "${SIGFLOW_MAIN_DIR}"
    "${SIGFLOW_3RD_DIR}"
)

if(SIGFLOW_WX_LOCAL)
    target_link_libraries(fpga_flow_probe PRIVATE wx::base)
else()
    # 非本地源码构建时，wx::base 不是 imported target，需显式给 wx 头目录
    # （FpgaYosysRuntime.h 等会 #include <wx/string.h>）。
    target_include_directories(fpga_flow_probe PRIVATE
        "${SIGFLOW_WX_CONFIG_DIR}"
        "${SIGFLOW_WX_INCLUDE_DIR}"
    )
    target_link_libraries(fpga_flow_probe PRIVATE ${JOB_TESTS_WX_BASE_LIBRARY})
endif()

if(NOT WIN32)
    target_link_libraries(fpga_flow_probe PRIVATE Threads::Threads)
endif()

# 测试用的 Verilog 设计与约束文件要拷到可执行文件旁（探针按 ExecutableDir() 找）
add_custom_command(TARGET fpga_flow_probe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/fpga_flow"
        "$<TARGET_FILE_DIR:fpga_flow_probe>/fpga_flow"
)

# ---------------------------------------------------------------------------
# 宿主侧 Agent 模型凭据存储（Windows DPAPI）冒烟测试（无 GUI）
# ---------------------------------------------------------------------------
add_executable(edu_model_settings_smoke
    "${CMAKE_CURRENT_SOURCE_DIR}/agent/edu_model_settings_smoke.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/AgentModelSettings.cpp"
    "${SIGFLOW_3RD_DIR}/json/jsoncpp.cpp")
target_include_directories(edu_model_settings_smoke PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${SIGFLOW_MAIN_DIR}"
    "${SIGFLOW_3RD_DIR}")
if(WIN32)
    target_link_libraries(edu_model_settings_smoke PRIVATE crypt32)
endif()
add_test(NAME edu_model_settings_smoke COMMAND edu_model_settings_smoke)
set_tests_properties(edu_model_settings_smoke PROPERTIES
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")

# 仪表盘后台查询：真实 loopback HTTP，校验协议信封与错误分支。
add_executable(edu_dashboard_controller_smoke
    "${CMAKE_CURRENT_SOURCE_DIR}/agent/edu_dashboard_controller_smoke.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/AgentApiClient.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/AgentDashboardController.cpp"
    "${SIGFLOW_MAIN_DIR}/agent/gui/AgentSelectionContext.cpp"
    "${SIGFLOW_3RD_DIR}/json/jsoncpp.cpp")
target_include_directories(edu_dashboard_controller_smoke PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${SIGFLOW_MAIN_DIR}"
    "${SIGFLOW_3RD_DIR}"
    "${CMAKE_SOURCE_DIR}/3rd/httplib")
if(WIN32)
    target_link_libraries(edu_dashboard_controller_smoke PRIVATE ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(edu_dashboard_controller_smoke PRIVATE Threads::Threads)
endif()
add_test(NAME edu_dashboard_controller_smoke COMMAND edu_dashboard_controller_smoke)
set_tests_properties(edu_dashboard_controller_smoke PROPERTIES
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")

# ---------------------------------------------------------------------------
# Harness P0 契约冒烟测试（无 GUI、无 wx/slang 依赖，仅 STL + nlohmann）
# ---------------------------------------------------------------------------
option(SIGFLOW_BUILD_CONTRACT_TESTS "Build the eda API contract smoke test" ON)
if(SIGFLOW_BUILD_CONTRACT_TESTS)
    add_subdirectory(contract)
    add_subdirectory(plugins)
endif()

# Native Agent contract, gateway and real sidecar integration.
add_subdirectory(agent)

# P2 双向同步回归（非 GUI）
add_subdirectory(ir)
add_subdirectory(rtl_project)
add_subdirectory(rtl_sim)
if(TARGET eda_agent_gateway)
    add_subdirectory(agent)
endif()
add_subdirectory(virtual/k1)
add_subdirectory(virtual/k2)
add_subdirectory(virtual/k3)
add_subdirectory(virtual/k4_k5)
add_subdirectory(virtual/u0)
add_subdirectory(virtual/u1)
add_subdirectory(virtual/p1)
add_subdirectory(virtual/p2)
add_subdirectory(virtual/p3)
add_subdirectory(virtual/p4)
add_subdirectory(virtual/p5)
