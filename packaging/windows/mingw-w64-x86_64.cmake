# SPDX-License-Identifier: GPL-3.0-or-later
# Cross-compiles sdrint for 64-bit Windows from Linux with MinGW-w64 (posix threads).
# See packaging/windows/cross-build.sh.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(_triple x86_64-w64-mingw32)
set(CMAKE_C_COMPILER   ${_triple}-gcc-posix)
set(CMAKE_CXX_COMPILER ${_triple}-g++-posix)
set(CMAKE_RC_COMPILER  ${_triple}-windres)
# The Windows Qt, OpenSSL, ...: -DSDRINT_WINDOWS_PREFIXES="dir;dir" (also searched for packages)
set(SDRINT_WINDOWS_PREFIXES "" CACHE STRING "Prefixes holding Windows libraries (Qt, OpenSSL)")
set(CMAKE_FIND_ROOT_PATH /usr/${_triple} ${SDRINT_WINDOWS_PREFIXES})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
