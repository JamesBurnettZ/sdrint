# SPDX-License-Identifier: GPL-3.0-or-later
# Developer tool: the signal engine on the command line.
qt_add_executable(sdrint-probe sdrint_probe.cpp)
target_link_libraries(sdrint-probe PRIVATE sdrint_core)
