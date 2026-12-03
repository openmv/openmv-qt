/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * The tests run with the library's logging on, so its logging paths run too. The lines go nowhere,
 * unless OMV_TEST_LOG=1, which prints them.
 */

#pragma once

#include "omv_debug.h"
#include "omv_transport.h"

#include <QtCore/QString>

#include <cstdio>

inline void enableTestLogging()
{
    if (qEnvironmentVariableIsSet("OMV_TEST_LOG")) {
        omv::OMVDebug::setSink([](const QString &l) { std::fprintf(stderr, "%s", qPrintable(l)); });
    } else {
        omv::OMVDebug::setSink([](const QString &) {});
    }
    omv::OMVDebug::setEnabled(true);
    omv::OMVTransport::setLoggingEnabled(true);
    omv::OMVTransport::setFragmentLoggingEnabled(true);
}
