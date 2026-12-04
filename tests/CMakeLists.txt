# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.

find_package(Qt6 REQUIRED COMPONENTS Test)

# The simulated camera, shared by the tests.
add_library(openmv-qt-fakes STATIC
    fakedevice.cpp fakedevice.h fakeport.h faultyport.h
    fakev1bootloader.h
    fakev1device.cpp fakev1device.h
    fakeserver.h)
target_link_libraries(openmv-qt-fakes PUBLIC openmv-qt Qt6::Network)
target_include_directories(openmv-qt-fakes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# The simulated camera as a program, for trying the examples without a camera (see fakecam.cpp).
add_executable(fakecam fakecam.cpp)
target_link_libraries(fakecam PRIVATE openmv-qt-fakes)

foreach(test crc buffer misc image transport camera ports netdebug session pixformat portinfo)
    add_executable(tst_${test} tst_${test}.cpp)
    target_link_libraries(tst_${test} PRIVATE openmv-qt-fakes Qt6::Test)
    # Each suite runs twice: with the library's logging on, and off (see testlog.h).
    add_test(NAME ${test} COMMAND tst_${test})
    add_test(NAME ${test}_quiet COMMAND tst_${test})
    # No display needed; the tests use QImage, never QPixmap or windows.
    set_tests_properties(${test} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    set_tests_properties(${test}_quiet PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;OMV_TEST_QUIET=1" TIMEOUT 120)
endforeach()

# The embedded agent is compared against its source.
target_compile_definitions(tst_netdebug PRIVATE
    OMV_AGENT_PATH="${PROJECT_SOURCE_DIR}/agent/omv_network_agent.py")

# The agent is MicroPython, which CPython parses too: catch a syntax error before a camera does.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME agent_syntax COMMAND Python3::Interpreter -c
        "import sys; compile(open(sys.argv[1], encoding='utf-8').read(), sys.argv[1], 'exec')"
        ${PROJECT_SOURCE_DIR}/agent/omv_network_agent.py)
endif()

# The session layer's tests run it against the fake cameras over TCP.
target_link_libraries(tst_session PRIVATE openmv-qt-session)
target_link_libraries(tst_pixformat PRIVATE openmv-qt-session)
target_link_libraries(tst_portinfo PRIVATE openmv-qt-session)

# The session suite runs hundreds of cases through real threads and sockets, several of them
# waiting out a timeout.
set_tests_properties(session session_quiet PROPERTIES TIMEOUT 900)
