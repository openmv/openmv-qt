# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.

add_subdirectory(omvrun)
add_subdirectory(omvstream)
add_subdirectory(omvnet)
add_subdirectory(omvview)

# With the tests built too, each example is run against the simulated camera (tests/fakecam.cpp):
# it has to connect, do its work and exit cleanly.
if(TARGET fakecam)
    add_test(NAME example_omvrun
        COMMAND fakecam 1 -- $<TARGET_FILE:omvrun> {port} ${CMAKE_CURRENT_SOURCE_DIR}/hello.py)
    add_test(NAME example_omvstream
        COMMAND fakecam 3 -- $<TARGET_FILE:omvstream> {port} 2)
    set(example_tests example_omvrun example_omvstream)
    if(TARGET omvview)
        add_test(NAME example_omvview
            COMMAND fakecam 3 -- $<TARGET_FILE:omvview> {port} --for 2)
        list(APPEND example_tests example_omvview)
    endif()
    set_tests_properties(${example_tests} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
endif()
