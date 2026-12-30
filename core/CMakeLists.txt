# 平台层：IProcessHost 实现 + DynamicLibrary
#   Windows = CreateProcessW + Job Object；POSIX = fork/exec + killpg
add_library(eda_platform STATIC)
target_link_libraries(eda_platform PUBLIC eda_api)
target_include_directories(eda_platform PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform")
if(WIN32)
    target_sources(eda_platform PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform/win32/PlatformProcessHost.cpp")
else()
    target_sources(eda_platform PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform/posix/PlatformProcessHost.cpp")
endif()
target_sources(eda_platform PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform/DynamicLibrary.cpp")
target_sources(eda_platform PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform/Sha256.cpp")
target_sources(eda_platform PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform/Platform.cpp")
target_sources(eda_platform PRIVATE src/eda-platform/DurableFile.cpp)

# 内核：日志/版本/事件/schema 校验/Job 服务/插件宿主
add_library(eda_core STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/Logger.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/Version.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/EventBus.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/JobsMigration.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/LegacyJobHistory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/SchemaRegistry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/CoreSchemas.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/JobService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/PluginHost.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/PluginRegistry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/Toolchain.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-core/Project.cpp"
)

target_link_libraries(eda_core PUBLIC eda_api eda_platform)

add_library(eda_virtual_board STATIC
    src/eda-virtual-board/State13.cpp
    src/eda-virtual-board/Phase2Faults.cpp
    src/eda-virtual-board/Phase3Faults.cpp
    src/eda-virtual-board/Phase4Faults.cpp
    src/eda-virtual-board/BinaryFrameCodec.cpp
    src/eda-virtual-board/VirtualInstruments.cpp
    src/eda-virtual-board/BlindProjection.cpp
    src/eda-virtual-board/Phase1Faults.cpp
    src/eda-virtual-board/Phase1Peripherals.cpp
    src/eda-virtual-board/Phase1Session.cpp
    src/eda-virtual-board/BoardTopology.cpp
    src/eda-virtual-board/PortManifestBuilder.cpp
    src/eda-virtual-board/ElectricalValidator.cpp
    src/eda-virtual-board/Resolver.cpp
    src/eda-virtual-board/LiveTraceStore.cpp
    src/eda-virtual-board/DurableJournal.cpp
    src/eda-virtual-board/VerilatedAdapterCodeGen.cpp
    src/eda-virtual-board/VirtualSession.cpp)
target_link_libraries(eda_virtual_board PUBLIC eda_api eda_platform)
if(TARGET Threads::Threads)
    target_link_libraries(eda_virtual_board PUBLIC Threads::Threads)
endif()
target_include_directories(eda_virtual_board PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(eda_virtual_board PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_executable(sigflow_port_manifest src/eda-virtual-board/PortManifestCli.cpp)
target_link_libraries(sigflow_port_manifest PRIVATE eda_virtual_board)
set_target_properties(sigflow_port_manifest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_executable(sigflow_adapter_codegen src/eda-virtual-board/AdapterCodeGenCli.cpp)
target_link_libraries(sigflow_adapter_codegen PRIVATE eda_virtual_board)
set_target_properties(sigflow_adapter_codegen PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_library(eda_virtual_runner STATIC src/eda-virtual-board/RunnerSupport.cpp src/eda-virtual-board/ProjectValidation.cpp)
target_link_libraries(eda_virtual_runner PUBLIC eda_virtual_board eda-cst-gowin-cst)
add_executable(sigflow_session_validate src/eda-virtual-board/ProjectValidationCli.cpp)
target_link_libraries(sigflow_session_validate PRIVATE eda_virtual_runner)
set_target_properties(sigflow_session_validate PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(eda_core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform")

# 静态库需 PIC：动态插件（MODULE）会链接 eda_core（Linux 下必需）。
set_target_properties(eda_platform PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(eda_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT SIGFLOW_CORE_BUILD)
add_library(eda_rtl_project STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-project/FileIndexScanner.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-project/DependencyGraph.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-project/RtlProjectService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-project/HierarchyService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-project/SemanticZoomProjector.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-project/ConnectivityTraceService.cpp")
target_link_libraries(eda_rtl_project PUBLIC eda_core eda_platform eda_api)
target_include_directories(eda_rtl_project PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(eda_rtl_project PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-platform")
set_target_properties(eda_rtl_project PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(eda_rtl_sim STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/SimTypes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/ClockRegistry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/CompiledSimWorker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/RtlilCellEval.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/RtlilSeqEval.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/RtlilNetlistSim.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/CxxrtlSimBackend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/VerilatorSimBackend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/BackwardImpactCone.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-rtl-sim/SimulationSessionController.cpp")
target_link_libraries(eda_rtl_sim PUBLIC eda_rtl_project eda_core eda_platform)
target_include_directories(eda_rtl_sim PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(eda_rtl_sim PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# ---------------------------------------------------------------------------
# 教育版 Agent Gateway（D-02 选型：cpp-httplib，单头 MIT，跨平台）
#   SIGFLOW_BUILD_EDU_AGENT=ON 时装配；依赖 3rd/httplib/httplib.h（随 3rd.zip 分发）。
# ---------------------------------------------------------------------------
option(SIGFLOW_BUILD_EDU_AGENT "Build the educational-agent EDA Gateway" ON)
if(SIGFLOW_BUILD_EDU_AGENT)
    add_library(eda_agent_gateway STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/GatewayDto.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/GatewayServer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/UiAuthorizationService.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/EventStore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/JobEventSource.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/IdempotencyStore.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/GrantStore.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/ReceiptStore.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/SnapshotService.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/ReportNormalizer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/DiagnosticParser.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/WaveformService.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/ArtifactService.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/DesignContextService.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/LegacyJobBridge.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/eda-agent-gateway/PathRedaction.cpp")
    target_link_libraries(eda_agent_gateway PUBLIC eda_core eda_platform eda_api)
    if(NOT SIGFLOW_CORE_BUILD)
        target_sources(eda_agent_gateway PRIVATE src/eda-agent-gateway/RtlSimGatewayService.cpp)
        target_link_libraries(eda_agent_gateway PUBLIC eda_rtl_project eda_rtl_sim)
    endif()
    target_include_directories(eda_agent_gateway PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_include_directories(eda_agent_gateway PRIVATE
        "${CMAKE_SOURCE_DIR}/3rd/httplib")
    if(WIN32)
        target_link_libraries(eda_agent_gateway PRIVATE ws2_32)
    endif()
    set_target_properties(eda_agent_gateway PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
