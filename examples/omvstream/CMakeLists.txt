# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.

# Builds inside this repo, or on its own against an installed openmv-qt -- which is how CI checks
# that the installed CMake package works.
cmake_minimum_required(VERSION 3.21)

if(NOT TARGET OpenMVQt::openmv-qt)
    project(omvstream LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(OpenMVQt REQUIRED)
endif()

add_executable(omvstream main.cpp)
target_link_libraries(omvstream PRIVATE OpenMVQt::openmv-qt)
