# Best-effort Windows integrity-label reset for a built executable.
#
# A sandboxed build environment (for example Codex) may mark generated files
# with a Low mandatory integrity label.  Windows applies the executable's label
# to the new process token, so an Explorer/PowerShell launch then runs at Low
# integrity and cannot write %LOCALAPPDATA%; the teaching sidecar fails with
# PermissionError and the UI sees a 503.  Resetting the label after every
# Windows link keeps the installed binary runnable from Explorer.
#
# This script intentionally treats icacls failures as non-fatal: on a normal
# checkout the label is absent, and on a restricted machine the build should
# still succeed even if the label cannot be changed.

if(NOT DEFINED EXE)
    message(STATUS "ResetExeIntegrity: EXE is not defined; skipped")
    return()
endif()

if(NOT EXISTS "${EXE}")
    message(STATUS "ResetExeIntegrity: ${EXE} does not exist; skipped")
    return()
endif()

execute_process(
    COMMAND icacls "${EXE}" /setintegritylevel Medium
    RESULT_VARIABLE _integrity_result
    OUTPUT_QUIET
    ERROR_QUIET)

if(_integrity_result EQUAL 0)
    message(STATUS "ResetExeIntegrity: ${EXE} reset to Medium")
else()
    message(STATUS "ResetExeIntegrity: could not reset ${EXE} (icacls exit ${_integrity_result}); continuing")
endif()
