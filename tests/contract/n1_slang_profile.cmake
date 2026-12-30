# Required local N1 frontend profile. Missing dependencies must not erase tests.
set(SIGFLOW_SLANG_ROOT "${CMAKE_SOURCE_DIR}/external/slang-gcc" CACHE PATH
    "Locked N1 slang include/library root")
if(NOT EXISTS "${SIGFLOW_SLANG_ROOT}/lib/libsvlang.a" OR
   NOT EXISTS "${SIGFLOW_SLANG_ROOT}/include/slang/ast/Compilation.h")
    message(FATAL_ERROR "N1-T03 slang profile is missing its library or headers: ${SIGFLOW_SLANG_ROOT}")
endif()
