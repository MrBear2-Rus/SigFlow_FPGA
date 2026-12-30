include_guard(GLOBAL)

# Do not cache a shadow copy that would mask subsequent legacy -D updates.
macro(sigflow_config_alias current legacy)
    if(DEFINED ${legacy})
        message(DEPRECATION "${legacy} is deprecated. Use ${current} instead. The new name takes precedence.")
        if(NOT DEFINED ${current})
            set(${current} "${${legacy}}")
        endif()
    endif()
endmacro()

sigflow_config_alias(SIGFLOW_MINGW_ROOT MINGW_ROOT)
sigflow_config_alias(SIGFLOW_WX_TAG SIGFLOW_WX_FETCH_TAG)
sigflow_config_alias(SIGFLOW_BUILD_VERILOG_ATLAS SIGFLOW_VERILOG_ATLAS)
if(NOT DEFINED MINGW_ROOT)
    set(SIGFLOW_MINGW_ROOT "" CACHE PATH "MinGW-w64 installation root")
endif()
