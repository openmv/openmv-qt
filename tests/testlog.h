/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * The tests run with the library's logging on, so its logging paths run too. The lines go nowhere,
 * unless OMV_TEST_LOG=1, which prints them. CTest also runs every suite with OMV_TEST_QUIET=1,
 * which turns logging off, so the paths that skip logging run as well; a test that checks the log
 * passes force = true.
 */

#pragma once

#include "omv_debug.h"
#include "omv_transport.h"

#include <QtCore/QString>

#include <cstdio>

inline void enableTestLogging(bool force = false)
{
    const bool on = force || !qEnvironmentVariableIsSet("OMV_TEST_QUIET");
    if (qEnvironmentVariableIsSet("OMV_TEST_LOG")) {
        omv::OMVDebug::setSink([](const QString &l) { std::fprintf(stderr, "%s", qPrintable(l)); });
    } else {
        omv::OMVDebug::setSink([](const QString &) {});
    }
    omv::OMVDebug::setEnabled(on);
    omv::OMVTransport::setLoggingEnabled(on);
    omv::OMVTransport::setFragmentLoggingEnabled(on);
}
