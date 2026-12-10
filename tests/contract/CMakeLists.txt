add_executable(eda_api_contract_smoke eda_api_contract_smoke.cpp)
target_link_libraries(eda_api_contract_smoke PRIVATE eda_core eda_platform)
target_include_directories(eda_api_contract_smoke PRIVATE
    "${CMAKE_SOURCE_DIR}/core/src")

add_test(NAME eda_api_contract_smoke COMMAND eda_api_contract_smoke)

# N1-T02 draft contracts: both implementations consume the same fixture set.
add_executable(he9_n1_02_schema_parity ../humannize/n1_acceptance/schema_parity.cpp)
target_link_libraries(he9_n1_02_schema_parity PRIVATE eda_core eda_platform)
target_include_directories(he9_n1_02_schema_parity PRIVATE "${CMAKE_SOURCE_DIR}/core/src")
# Canonical C++/fixture check; do not count a second alias as independent coverage.
add_test(NAME he9_n1_02_schema_parity COMMAND he9_n1_02_schema_parity
    "${CMAKE_SOURCE_DIR}/contracts/pro-agent/v1")
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME he9_n1_02_schema_python COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/n1_acceptance/test_contract_drafts.py")
add_test(NAME he9_n1_05_bundle_checks COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/acceptance/test_validator.py")
add_test(NAME he9_n1_05_acceptance_bundles COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/n1_acceptance/test_bundles.py")
add_test(NAME he9_n1_01_compiler_deps COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/n1_acceptance/test_capture_compiler_deps.py")
if(WIN32)
    # Locked local profile; missing checkout/tool is a failure rather than a skip.
    # Prefer PowerShell 7 (pwsh) and fall back to the inbox Windows PowerShell 5.1;
    # a stock Windows PATH does not necessarily contain pwsh.
    find_program(SIGFLOW_POWERSHELL_EXE NAMES pwsh powershell)
    if(NOT SIGFLOW_POWERSHELL_EXE)
        message(FATAL_ERROR "he9_n1_03 frontend tests need pwsh or powershell on PATH")
    endif()
    add_test(NAME he9_n1_03_uart_core_frontend COMMAND "${SIGFLOW_POWERSHELL_EXE}"
        -NoProfile -ExecutionPolicy Bypass -File
        "${CMAKE_SOURCE_DIR}/tests/humannize/opentitan/lint_uart_core.ps1")
    add_test(NAME he9_n1_03_uart_top_frontend COMMAND "${SIGFLOW_POWERSHELL_EXE}"
        -NoProfile -ExecutionPolicy Bypass -File
        "${CMAKE_SOURCE_DIR}/tests/humannize/opentitan/lint_uart_top.ps1"
        -DependencyOutput "${CMAKE_BINARY_DIR}/uart-deps")
    add_test(NAME he9_n1_03_uart_tx_sim COMMAND "${SIGFLOW_POWERSHELL_EXE}"
        -NoProfile -ExecutionPolicy Bypass -File
        "${CMAKE_SOURCE_DIR}/tests/humannize/opentitan/run_uart_tx_sim.ps1"
        -OutDir "${CMAKE_BINARY_DIR}/uart-tx-sim")
    set_tests_properties(
        he9_n1_03_uart_core_frontend he9_n1_03_uart_top_frontend he9_n1_03_uart_tx_sim
        PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "n1;local-profile")
endif()

# N1-T03: local Windows profile is required; honor the locked root from configure.
if(WIN32)
    include("${CMAKE_CURRENT_SOURCE_DIR}/n1_slang_profile.cmake")
endif()
if(EXISTS "${SIGFLOW_SLANG_ROOT}/lib/libsvlang.a")
    add_executable(he9_n1_03_slang_probe ../humannize/opentitan/slang_uart_probe.cpp)
    target_include_directories(he9_n1_03_slang_probe PRIVATE
        "${SIGFLOW_SLANG_ROOT}/include")
    target_compile_definitions(he9_n1_03_slang_probe PRIVATE
        SLANG_USE_THREADS SLANG_STATIC_DEFINE)
    target_link_libraries(he9_n1_03_slang_probe PRIVATE
        "${SIGFLOW_SLANG_ROOT}/lib/libsvlang.a")
    if(WIN32)
        target_link_libraries(he9_n1_03_slang_probe PRIVATE dbghelp ws2_32 bcrypt shlwapi)
    endif()
    add_test(NAME he9_n1_03_slang_and_negatives
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/humannize/opentitan/test_slang_and_uart_probes.py")
    set_tests_properties(he9_n1_03_slang_and_negatives PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        LABELS "n1;local-profile"
        ENVIRONMENT "SIGFLOW_SLANG_PROBE_EXE=$<TARGET_FILE:he9_n1_03_slang_probe>")
endif()

add_executable(eda_job_service_smoke job_service_smoke.cpp)
target_link_libraries(eda_job_service_smoke PRIVATE eda_core eda_platform)
target_include_directories(eda_job_service_smoke PRIVATE
    "${CMAKE_SOURCE_DIR}/core/src")

add_test(NAME eda_job_service_smoke COMMAND eda_job_service_smoke)

add_executable(eda_toolchain_project_smoke toolchain_project_smoke.cpp)
target_link_libraries(eda_toolchain_project_smoke PRIVATE eda_core eda_platform)
target_include_directories(eda_toolchain_project_smoke PRIVATE
    "${CMAKE_SOURCE_DIR}/core/src")

add_test(NAME eda_toolchain_project_smoke COMMAND eda_toolchain_project_smoke)

# ---------------------------------------------------------------------------
# P0-3/P0-7 插件宿主：三个测试用动态插件（MODULE，经 eda_add_plugin 构建）
#   eda_test_plugin_ok          -> ABI/指纹匹配，应 Ready
#   eda_test_plugin_bad_build   -> 指纹不匹配，应 Error（修 R13）
#   eda_test_plugin_reject_abi  -> 拒绝握手，应 Error（修 R1）
# ---------------------------------------------------------------------------
set(EDA_TEST_PLUGIN_DIR "${CMAKE_BINARY_DIR}/test-plugins")

eda_add_plugin(eda_test_plugin_ok KIND MODULE SOURCES test_plugin_ok.cpp)
eda_add_plugin(eda_test_plugin_bad_build KIND MODULE SOURCES test_plugin_bad_build.cpp)
eda_add_plugin(eda_test_plugin_reject_abi KIND MODULE SOURCES test_plugin_reject_abi.cpp)

foreach(plugin_target eda_test_plugin_ok eda_test_plugin_bad_build eda_test_plugin_reject_abi)
    set_target_properties(${plugin_target} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${EDA_TEST_PLUGIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${EDA_TEST_PLUGIN_DIR}")
endforeach()

add_executable(eda_plugin_host_smoke plugin_host_smoke.cpp)
target_link_libraries(eda_plugin_host_smoke PRIVATE eda_core)
target_include_directories(eda_plugin_host_smoke PRIVATE "${CMAKE_SOURCE_DIR}/core/src")
add_dependencies(eda_plugin_host_smoke
    eda_test_plugin_ok eda_test_plugin_bad_build eda_test_plugin_reject_abi)
add_test(NAME eda_plugin_host_smoke COMMAND eda_plugin_host_smoke "${EDA_TEST_PLUGIN_DIR}")

# Supplementary N1 checks; these do not grant independent acceptance or G1 approval.
add_test(NAME he9_n1_01_source_snapshot COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/n1_acceptance/test_snapshot_source.py")
add_test(NAME he9_n1_06_plan_renderer COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/n1_acceptance/test_plan_renderer.py")
set_tests_properties(he9_n1_01_source_snapshot he9_n1_06_plan_renderer
    PROPERTIES LABELS "n1;supplementary")

add_test(NAME he9_n1_01_git_environment COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/humannize/n1_acceptance/test_git_config_environment.py")
set_tests_properties(he9_n1_01_git_environment PROPERTIES LABELS "n1;supplementary")
