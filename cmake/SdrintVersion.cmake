# SPDX-License-Identifier: GPL-3.0-or-later
# The version of sdrint, from (first that applies):
#   1. -DSDRINT_VERSION=1.2.3 (a leading "v" is dropped, so a tag name works);
#      CI passes the tag when it builds a release; local test builds pass
#      packaging/next-build.sh's x.y.<build number>+g<hash>
#   2. git describe: the latest tag v1.2.3, plus "+<commits>.g<hash>" when
#      the build is past it
#   3. the fallback below
# include() sets SDRINT_VERSION_FULL (shown in the app, e.g. 1.3.0-rc1),
# SDRINT_VERSION_NUMERIC (1.3.0, for project() and Windows/macOS metadata) and
# SDRINT_VERSION_PACKAGE (1.3.0~rc1: pre-releases sort before the release in
# dpkg and rpm). `cmake -P cmake/SdrintVersion.cmake` prints the version.
set(SDRINT_FALLBACK_VERSION 0.2.0)

set(_sv "${SDRINT_VERSION}")
if(_sv STREQUAL "")
    find_program(_sv_git git)
    if(_sv_git)
        execute_process(COMMAND "${_sv_git}" describe --tags --long --match "v[0-9]*"
                        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
                        OUTPUT_VARIABLE _sv_desc RESULT_VARIABLE _sv_rc
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(_sv_rc EQUAL 0 AND _sv_desc MATCHES "^v(.+)-([0-9]+)-g([0-9a-f]+)$")
            set(_sv_tag "${CMAKE_MATCH_1}")
            set(_sv_ahead "${CMAKE_MATCH_2}")
            set(_sv_hash "${CMAKE_MATCH_3}")
            if(_sv_ahead EQUAL 0)
                set(_sv "${_sv_tag}")
            else()
                set(_sv "${_sv_tag}+${_sv_ahead}.g${_sv_hash}")
            endif()
        endif()
    endif()
endif()
if(_sv STREQUAL "")
    set(_sv "${SDRINT_FALLBACK_VERSION}")
endif()
string(REGEX REPLACE "^[vV]" "" _sv "${_sv}")
if(NOT _sv MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)([-+][0-9A-Za-z.+-]+)?$")
    message(FATAL_ERROR "sdrint: version \"${_sv}\" is not like 1.2.3, 1.2.3-rc1 or 1.2.3+4.gabcdef (tag releases as v1.2.3)")
endif()
set(SDRINT_VERSION_FULL "${_sv}")
set(SDRINT_VERSION_MAJOR "${CMAKE_MATCH_1}")
set(SDRINT_VERSION_MINOR "${CMAKE_MATCH_2}")
set(SDRINT_VERSION_PATCH "${CMAKE_MATCH_3}")
set(SDRINT_VERSION_NUMERIC "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
string(REPLACE "-" "~" SDRINT_VERSION_PACKAGE "${_sv}")

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${SDRINT_VERSION_FULL}")
endif()
