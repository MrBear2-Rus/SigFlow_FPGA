set(CMAKE_SYSTEM_NAME Windows)

include("${CMAKE_CURRENT_LIST_DIR}/../ConfigAliases.cmake")
if(NOT SIGFLOW_MINGW_ROOT AND CMAKE_C_COMPILER_INIT)
    get_filename_component(MINGW_BIN "${CMAKE_C_COMPILER_INIT}" DIRECTORY)
    get_filename_component(SIGFLOW_MINGW_ROOT "${MINGW_BIN}" DIRECTORY)
    set(SIGFLOW_MINGW_ROOT "${SIGFLOW_MINGW_ROOT}" CACHE PATH "MinGW-w64 installation root" FORCE)
endif()

if(SIGFLOW_MINGW_ROOT)
    set(CMAKE_C_COMPILER "${SIGFLOW_MINGW_ROOT}/bin/gcc.exe" CACHE FILEPATH "MinGW C compiler")
    set(CMAKE_CXX_COMPILER "${SIGFLOW_MINGW_ROOT}/bin/g++.exe" CACHE FILEPATH "MinGW C++ compiler")
    set(CMAKE_RC_COMPILER "${SIGFLOW_MINGW_ROOT}/bin/windres.exe" CACHE FILEPATH "MinGW resource compiler")
    # MinGW distributions commonly ship mingw32-make.exe, not make.exe.
    # Respect an explicit override (e.g. a known-working Make from another SDK).
    if(NOT CMAKE_MAKE_PROGRAM)
        find_program(_sigflow_make NAMES mingw32-make.exe make.exe
            PATHS "${CMAKE_CURRENT_LIST_DIR}/../../3rd/build-tools" "${SIGFLOW_MINGW_ROOT}/bin" NO_DEFAULT_PATH NO_CACHE REQUIRED)
        set(CMAKE_MAKE_PROGRAM "${_sigflow_make}" CACHE FILEPATH "GNU Make")
    endif()
endif()
