include_guard(GLOBAL)

# Query the compiler actually selected by CMake, never a second GCC on PATH.
function(sigflow_gcc_runtime output)
    file(REAL_PATH "${CMAKE_CXX_COMPILER}" _compiler)
    get_filename_component(_bin "${_compiler}" DIRECTORY)
    get_filename_component(_root "${_bin}" DIRECTORY)
    if(SIGFLOW_MINGW_ROOT)
        file(REAL_PATH "${SIGFLOW_MINGW_ROOT}" _requested)
        string(TOLOWER "${_requested}" _requested)
        string(TOLOWER "${_root}" _actual)
        if(NOT _requested STREQUAL _actual)
            message(FATAL_ERROR "SIGFLOW_MINGW_ROOT does not match CMAKE_CXX_COMPILER: ${SIGFLOW_MINGW_ROOT} vs ${_root}. Use a fresh build directory when changing compilers.")
        endif()
    endif()
    set(_dlls)
    foreach(_name libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll)
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" "-print-file-name=${_name}"
            RESULT_VARIABLE _result OUTPUT_VARIABLE _path ERROR_VARIABLE _error
            OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 15)
        if(NOT _result STREQUAL "0" OR NOT IS_ABSOLUTE "${_path}" OR NOT EXISTS "${_path}")
            message(FATAL_ERROR "Selected GCC cannot locate required runtime ${_name}: ${_result} ${_error} ${_path}")
        endif()
        file(REAL_PATH "${_path}" _path)
        list(APPEND _dlls "${_path}")
    endforeach()
    set(${output} "${_dlls}" PARENT_SCOPE)
endfunction()

# Only collect the configuration being linked. Never merge debug/bin and bin.
function(sigflow_collect_wx_runtime output root libdir config)
    if(config STREQUAL "Debug")
        set(_bin "${root}/debug/bin")
    else()
        set(_bin "${root}/bin")
    endif()
    file(GLOB _dlls CONFIGURE_DEPENDS "${_bin}/*.dll" "${libdir}/*.dll")
    # GCC wx builds may put both flavours in lib/gcc_x64_dll.
    if(config STREQUAL "Debug")
        list(FILTER _dlls EXCLUDE REGEX "/(lib)?wx[^/]*[0-9]u_[^/]*\\.dll$")
    else()
        list(FILTER _dlls EXCLUDE REGEX "/(lib)?wx[^/]*[0-9]ud_[^/]*\\.dll$")
    endif()
    # GCC runtime must always come from the selected compiler, not the wx SDK.
    list(FILTER _dlls EXCLUDE REGEX "/(libgcc_s_[^/]*|libstdc[+][+]-6|libwinpthread-1)\\.dll$")
    if(NOT _dlls)
        message(FATAL_ERROR "No ${config} wxWidgets runtime DLLs in ${_bin} or ${libdir}")
    endif()
    set(${output} "${_dlls}" PARENT_SCOPE)
endfunction()

# An always-run dependency repairs runtime files even without a relink.
function(sigflow_add_runtime_stage name destination)
    set(_content "set(runtime_destination [==[${destination}]==])\nset(runtime_sources)\n")
    foreach(_source IN LISTS ARGN)
        string(APPEND _content "list(APPEND runtime_sources [==[${_source}]==])\n")
    endforeach()
    set(_manifest "${CMAKE_CURRENT_BINARY_DIR}/${name}-$<CONFIG>.cmake")
    file(GENERATE OUTPUT "${_manifest}" CONTENT "${_content}")
    add_custom_target(${name}
        COMMAND "${CMAKE_COMMAND}" "-DMANIFEST=${_manifest}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/DeployWindowsDlls.cmake"
        VERBATIM COMMENT "Checking and repairing Windows runtime DLLs")
endfunction()

# Audit transitive imports of the linked executable without using ambient PATH.
function(sigflow_add_runtime_audit target)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_custom_target(sigflow_check_runtime
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_pe_import_names.py"
            --binary "$<TARGET_FILE:${target}>" --runtime-dir "$<TARGET_FILE_DIR:${target}>"
            --json-out "${CMAKE_BINARY_DIR}/runtime-audit.json"
        DEPENDS ${target} VERBATIM
        COMMENT "Auditing transitive DLL imports without ambient Conda/PATH")
endfunction()
