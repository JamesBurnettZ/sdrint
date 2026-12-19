# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# The desktop application (Qt Widgets).
file(GLOB_RECURSE SDRINT_APP_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.h)

set(_icons ${PROJECT_SOURCE_DIR}/resources/icons)
if(WIN32)
    configure_file(${PROJECT_SOURCE_DIR}/packaging/windows/sdrint.rc.in ${CMAKE_CURRENT_BINARY_DIR}/sdrint.rc @ONLY)
    list(APPEND SDRINT_APP_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/sdrint.rc)
elseif(APPLE)
    set(MACOSX_BUNDLE_ICON_FILE sdrint.icns)
    set(_icns ${PROJECT_SOURCE_DIR}/packaging/macos/sdrint.icns)
    if(EXISTS ${_icns})
        list(APPEND SDRINT_APP_SOURCES ${_icns})
        set_source_files_properties(${_icns} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    endif()
endif()

qt_add_executable(sdrint ${SDRINT_APP_SOURCES})
target_include_directories(sdrint PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sdrint PRIVATE sdrint_core Qt6::Widgets Qt6::Multimedia)
qt_add_resources(sdrint "sdrint_icons" PREFIX "/icons" BASE ${_icons}
                 FILES ${_icons}/sdrint-32.png ${_icons}/sdrint-128.png ${_icons}/sdrint-256.png)

set_target_properties(sdrint PROPERTIES
    WIN32_EXECUTABLE ON
    MACOSX_BUNDLE ON
    MACOSX_BUNDLE_BUNDLE_NAME sdrint
    MACOSX_BUNDLE_GUI_IDENTIFIER io.github.sdrint
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_LONG_VERSION_STRING ${SDRINT_VERSION_FULL}
    MACOSX_BUNDLE_INFO_PLIST ${PROJECT_SOURCE_DIR}/packaging/macos/Info.plist.in)

if(MSVC)
    target_compile_options(sdrint PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W3>)   # not for the .rc file
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sdrint PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

include(GNUInstallDirs)
install(TARGETS sdrint
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(UNIX AND NOT APPLE)
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/sdrint.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    # Lets the desktop user open RTL-SDR dongles, and keeps the DVB-T TV
    # driver away from them (the .deb / .rpm scripts apply both right away).
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/60-sdrint-rtlsdr.rules DESTINATION lib/udev/rules.d)
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/sdrint-blacklist-dvb.conf DESTINATION lib/modprobe.d)
    foreach(_s 32 128 256)
        install(FILES ${_icons}/sdrint-${_s}.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_s}x${_s}/apps RENAME sdrint.png)
    endforeach()
    install(FILES ${PROJECT_SOURCE_DIR}/README.md ${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES ${PROJECT_SOURCE_DIR}/THIRD_PARTY_SOURCES
            DESTINATION ${CMAKE_INSTALL_DOCDIR})
endif()
