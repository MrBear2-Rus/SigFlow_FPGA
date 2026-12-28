# Verify actual transitive imports without consulting ambient PATH.
if(WIN32)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_runtime_binaries --binary "$<TARGET_FILE:sigflow>")
    set(_runtime_targets sigflow)
    if(TARGET sigflow_deepseek)
        list(APPEND _runtime_binaries --binary "$<TARGET_FILE:sigflow_deepseek>")
        list(APPEND _runtime_targets sigflow_deepseek)
    endif()
    add_custom_target(sigflow_check_runtime
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_pe_import_names.py"
            ${_runtime_binaries} --runtime-dir "$<TARGET_FILE_DIR:sigflow>"
            --json-out "${CMAKE_BINARY_DIR}/runtime-audit.json"
        DEPENDS ${_runtime_targets} VERBATIM
        COMMENT "Auditing transitive DLL imports without ambient Conda/PATH")
endif()
