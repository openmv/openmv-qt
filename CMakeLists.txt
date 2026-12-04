# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.

cmake_minimum_required(VERSION 3.21)

project(OpenMVQt
    VERSION 1.1.0
    DESCRIPTION "Qt library for talking to OpenMV Cams over USB, serial and the network"
    HOMEPAGE_URL "https://github.com/openmv/openmv-qt"
    LANGUAGES CXX)

# Built standalone, the tests and examples come along; added to another project with
# add_subdirectory(), only the library does.
if(PROJECT_IS_TOP_LEVEL)
    set(OPENMV_QT_STANDALONE ON)
else()
    set(OPENMV_QT_STANDALONE OFF)
endif()

option(OPENMV_QT_BUILD_TESTS "Build the unit tests" ${OPENMV_QT_STANDALONE})
option(OPENMV_QT_BUILD_EXAMPLES "Build the examples" ${OPENMV_QT_STANDALONE})
option(OPENMV_QT_COVERAGE "Instrument the library and tests for coverage (GCC/Clang)" OFF)
option(OPENMV_QT_INSTALL "Generate install and package-config rules" ${OPENMV_QT_STANDALONE})
option(BUILD_SHARED_LIBS "Build a shared library" OFF)

include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Network SerialPort)

set(OPENMV_QT_HEADERS
    src/protocol/omv_buffer.h
    src/protocol/omv_camera.h
    src/protocol/omv_constants.h
    src/protocol/omv_crc.h
    src/protocol/omv_debug.h
    src/protocol/omv_exceptions.h
    src/protocol/omv_image.h
    src/protocol/omv_netdebug.h
    src/protocol/omv_port.h
    src/protocol/omv_transport.h
)

set(OPENMV_QT_SOURCES
    src/protocol/omv_buffer.cpp
    src/protocol/omv_camera.cpp
    src/protocol/omv_constants.cpp
    src/protocol/omv_crc.cpp
    src/protocol/omv_debug.cpp
    src/protocol/omv_image.cpp
    src/protocol/omv_netdebug.cpp
    src/protocol/omv_port.cpp
    src/protocol/omv_transport.cpp
)

# The camera-side network debugging agent (agent/omv_network_agent.py), embedded so that
# OMVNetworkDebug::bootScript() can write it to a camera.
set(OPENMV_QT_AGENT ${CMAKE_CURRENT_SOURCE_DIR}/agent/omv_network_agent.py)
set(OPENMV_QT_AGENT_CPP ${CMAKE_CURRENT_BINARY_DIR}/omv_network_agent.cpp)
add_custom_command(OUTPUT ${OPENMV_QT_AGENT_CPP}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${OPENMV_QT_AGENT} -DOUTPUT=${OPENMV_QT_AGENT_CPP}
            -DSYMBOL=omvNetworkAgent -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedText.cmake
    DEPENDS ${OPENMV_QT_AGENT} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedText.cmake
    COMMENT "Embedding the network debugging agent"
    VERBATIM)

add_library(openmv-qt ${OPENMV_QT_SOURCES} ${OPENMV_QT_HEADERS} ${OPENMV_QT_AGENT_CPP})
add_library(OpenMVQt::openmv-qt ALIAS openmv-qt)

set_target_properties(openmv-qt PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    # A static build may be linked into a shared library or plugin (as in the OpenMV IDE).
    POSITION_INDEPENDENT_CODE ON
    # The library is small and has no export macros yet, so a shared build exports everything.
    WINDOWS_EXPORT_ALL_SYMBOLS ON)

target_include_directories(openmv-qt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/protocol>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/openmv-qt>)

target_link_libraries(openmv-qt PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::SerialPort)

if(MSVC)
    target_compile_options(openmv-qt PRIVATE /W4)
else()
    target_compile_options(openmv-qt PRIVATE -Wall -Wextra)
endif()

if(OPENMV_QT_COVERAGE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(openmv-qt PUBLIC --coverage -O0 -g)
        target_link_options(openmv-qt PUBLIC --coverage)
    else()
        message(WARNING "OPENMV_QT_COVERAGE needs GCC or Clang; ignoring it")
    endif()
endif()

# The session layer: the OpenMV IDE's serial thread (OMVSerialThread) and I/O object (OMVSession),
# which run a camera -- over the protocol library above, or over the old (v1) protocol -- behind
# an asynchronous API. Moved here from the IDE as it was; see src/session.
set(OPENMV_QT_SESSION_HEADERS
    src/session/omv_pixformat.h
    src/session/omv_serial_port_info.h
    src/session/omv_serial_thread.h
    src/session/omv_serialize.h
    src/session/omv_session.h
    src/session/omv_usb_ids.h
    src/session/omv_usb_packet_sizes.h
    src/session/v1/omv_v1_bootloader_constants.h
    src/session/v1/omv_v1_constants.h
)

set(OPENMV_QT_SESSION_SOURCES
    src/session/omv_pixformat.cpp
    src/session/omv_serial_port_info.cpp
    src/session/omv_serial_thread.cpp
    src/session/omv_serial_thread_p.h
    src/session/omv_serial_thread_v2.cpp
    src/session/omv_serialize.cpp
    src/session/omv_session.cpp
    src/session/omv_session_commands.cpp
    src/session/omv_session_p.h
    src/session/omv_session_timeouts.cpp
    src/session/omv_session_v2_replies.cpp
    src/session/v1/omv_v1_serial.cpp
    src/session/v1/omv_v1_serial_bootloader.cpp
    src/session/v1/omv_v1_session_bootloader.cpp
    src/session/v1/omv_v1_session_replies.cpp
)

add_library(openmv-qt-session ${OPENMV_QT_SESSION_SOURCES} ${OPENMV_QT_SESSION_HEADERS})
add_library(OpenMVQt::session ALIAS openmv-qt-session)

set_target_properties(openmv-qt-session PROPERTIES
    EXPORT_NAME session
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    POSITION_INDEPENDENT_CODE ON
    WINDOWS_EXPORT_ALL_SYMBOLS ON)

target_include_directories(openmv-qt-session PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/session>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/session/v1>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/openmv-qt>)

target_link_libraries(openmv-qt-session PUBLIC openmv-qt)

if(OPENMV_QT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(OPENMV_QT_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(OPENMV_QT_INSTALL)
    include(CMakePackageConfigHelpers)

    install(TARGETS openmv-qt openmv-qt-session EXPORT OpenMVQtTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES ${OPENMV_QT_HEADERS} ${OPENMV_QT_SESSION_HEADERS}
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/openmv-qt)
    install(FILES ${OPENMV_QT_AGENT} DESTINATION ${CMAKE_INSTALL_DATADIR}/openmv-qt)
    install(EXPORT OpenMVQtTargets
        NAMESPACE OpenMVQt::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OpenMVQt)

    configure_package_config_file(cmake/OpenMVQtConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/OpenMVQtConfig.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OpenMVQt)
    write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/OpenMVQtConfigVersion.cmake
        COMPATIBILITY SameMajorVersion)
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/OpenMVQtConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/OpenMVQtConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OpenMVQt)
endif()
