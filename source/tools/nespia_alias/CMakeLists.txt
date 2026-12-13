#
# Aspia Project
# Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.
#

# The nespia_ aliases of the four programs, Windows only: the packages for Linux carry a symlink
# instead, which costs no program of its own. One source builds all four - each alias reads the
# name it was given and starts the aspia_ program next to it - so there is nothing to keep in step
# when a program is added.
if (NOT WIN32)
    return()
endif()

set(NESPIA_ALIAS_TARGETS
    nespia_client
    nespia_host
    nespia_router
    nespia_relay)

foreach(target IN LISTS NESPIA_ALIAS_TARGETS)
    add_executable(${target} main.cc)

    # The client and the host are programs without a console: a console window on a double click is
    # exactly what the alias must not bring back, so it is built the way they are. The router and
    # the relay stay console programs, and their output and their exit codes pass through the
    # alias untouched.
    if ("${target}" STREQUAL "nespia_client" OR "${target}" STREQUAL "nespia_host")
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE TRUE)
        target_compile_definitions(${target} PRIVATE NESPIA_SHIM_GUI)
    endif()
endforeach()
