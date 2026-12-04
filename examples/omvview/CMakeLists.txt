# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.

# Builds inside this repo, or on its own against an installed openmv-qt. Needs Qt Widgets, which
# the library itself doesn't: without it, this example is skipped.
cmake_minimum_required(VERSION 3.21)

if(NOT TARGET OpenMVQt::session)
    project(omvview LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(OpenMVQt REQUIRED)
endif()

find_package(Qt6 QUIET COMPONENTS Widgets)
if(NOT Qt6Widgets_FOUND)
    message(STATUS "Qt Widgets not found: not building the omvview example")
    return()
endif()

add_executable(omvview main.cpp)
target_link_libraries(omvview PRIVATE OpenMVQt::session Qt6::Widgets)
