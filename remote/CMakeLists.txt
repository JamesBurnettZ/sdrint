# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# remote-sdr, the program for the computer with the dongles. Small: of the
# engine it has the dongles and the network, and of Qt only Core.
set(_device ${PROJECT_SOURCE_DIR}/engine/device)
set(_sources main.cpp ${_device}/device_backend.h ${_device}/rtlsdr_backend.cpp ${_device}/rtlsdr_backend.h
    ${_device}/known_ids.cpp ${_device}/known_ids.h ${_device}/remote_net.cpp ${_device}/remote_net.h
    ${_device}/remote_server.cpp ${_device}/remote_server.h)
if(WIN32)
    set(SDRINT_REMOTE_RC ${CMAKE_CURRENT_BINARY_DIR}/remote-sdr.rc)
    configure_file(${PROJECT_SOURCE_DIR}/packaging/windows/remote-sdr.rc.in ${SDRINT_REMOTE_RC} @ONLY)
    list(APPEND _sources ${SDRINT_REMOTE_RC})
endif()
find_package(Threads REQUIRED)
qt_add_executable(remote-sdr ${_sources})
set_target_properties(remote-sdr PROPERTIES WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
target_include_directories(remote-sdr PRIVATE ${PROJECT_SOURCE_DIR}/engine)
target_compile_definitions(remote-sdr PRIVATE SDRINT_VERSION="${SDRINT_VERSION_FULL}")
target_link_libraries(remote-sdr PRIVATE Qt6::Core sdrint_rtlsdr Threads::Threads)
if(WIN32)
    target_compile_definitions(remote-sdr PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(remote-sdr PRIVATE ws2_32 advapi32)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(remote-sdr PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

include(GNUInstallDirs)
install(TARGETS remote-sdr RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/remote-sdr.service DESTINATION lib/systemd/system)
endif()
