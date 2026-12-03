# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.

find_package(Qt6 REQUIRED COMPONENTS Test)

# The simulated camera, shared by the tests.
add_library(openmv-qt-fakes STATIC fakedevice.cpp fakedevice.h fakeport.h)
target_link_libraries(openmv-qt-fakes PUBLIC openmv-qt)
target_include_directories(openmv-qt-fakes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

foreach(test crc buffer misc image transport camera ports)
    add_executable(tst_${test} tst_${test}.cpp)
    target_link_libraries(tst_${test} PRIVATE openmv-qt-fakes Qt6::Test)
    add_test(NAME ${test} COMMAND tst_${test})
    # No display needed; the tests use QImage, never QPixmap or windows.
    set_tests_properties(${test} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
endforeach()
