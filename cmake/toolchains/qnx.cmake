# CMake toolchain for QNX SDP 8.0.
#
# Requires the SDP environment (qnxsdp-env.bat / qnxsdp-env.sh), which sets
# QNX_HOST and QNX_TARGET and puts qcc/q++ on PATH.
#
# Target CPU is selected with SIGNALLAB_QNX_ARCH: x86_64 (default) or aarch64le.

if(NOT DEFINED ENV{QNX_HOST} OR NOT DEFINED ENV{QNX_TARGET})
    message(FATAL_ERROR "QNX_HOST/QNX_TARGET are not set. Run qnxsdp-env first.")
endif()

set(SIGNALLAB_QNX_ARCH "x86_64" CACHE STRING "QNX target CPU (x86_64 or aarch64le)")
set_property(CACHE SIGNALLAB_QNX_ARCH PROPERTY STRINGS x86_64 aarch64le)

set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)

if(SIGNALLAB_QNX_ARCH STREQUAL "x86_64")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
    set(_qnx_compiler_target gcc_ntox86_64)
    set(_qnx_binutils_prefix ntox86_64)
elseif(SIGNALLAB_QNX_ARCH STREQUAL "aarch64le")
    set(CMAKE_SYSTEM_PROCESSOR aarch64)
    set(_qnx_compiler_target gcc_ntoaarch64le)
    set(_qnx_binutils_prefix ntoaarch64)
else()
    message(FATAL_ERROR "Unsupported SIGNALLAB_QNX_ARCH: ${SIGNALLAB_QNX_ARCH}")
endif()

file(TO_CMAKE_PATH "$ENV{QNX_HOST}" _qnx_host)
file(TO_CMAKE_PATH "$ENV{QNX_TARGET}" _qnx_target)

if(CMAKE_HOST_WIN32)
    set(_exe ".exe")
else()
    set(_exe "")
endif()

set(CMAKE_C_COMPILER "${_qnx_host}/usr/bin/qcc${_exe}")
set(CMAKE_C_COMPILER_TARGET ${_qnx_compiler_target})
set(CMAKE_CXX_COMPILER "${_qnx_host}/usr/bin/q++${_exe}")
set(CMAKE_CXX_COMPILER_TARGET ${_qnx_compiler_target}_cxx)

# Binutils are not discovered automatically when the host is Windows.
set(CMAKE_AR "${_qnx_host}/usr/bin/${_qnx_binutils_prefix}-ar${_exe}" CACHE FILEPATH "QNX ar")
set(CMAKE_RANLIB "${_qnx_host}/usr/bin/${_qnx_binutils_prefix}-ranlib${_exe}" CACHE FILEPATH "QNX ranlib")
set(CMAKE_STRIP "${_qnx_host}/usr/bin/${_qnx_binutils_prefix}-strip${_exe}" CACHE FILEPATH "QNX strip")

# CMake's QNX platform files add the release flags twice ("-O3 -DNDEBUG -O3 -DNDEBUG");
# state them once (verification F-005).
set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "C flags for Release builds")
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "C++ flags for Release builds")
foreach(_lang C CXX)
    set(CMAKE_${_lang}_FLAGS_MINSIZEREL "-Os -DNDEBUG" CACHE STRING "${_lang} flags for MinSizeRel builds")
    set(CMAKE_${_lang}_FLAGS_RELWITHDEBINFO "-O2 -g -DNDEBUG" CACHE STRING "${_lang} flags for RelWithDebInfo builds")
endforeach()

set(CMAKE_SYSROOT "${_qnx_target}")
set(CMAKE_FIND_ROOT_PATH "${_qnx_target}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
