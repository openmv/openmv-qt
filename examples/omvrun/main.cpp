/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * omvrun: run a script on an OpenMV Cam and print what it prints, until it ends or Ctrl+C.
 * The place to start: everything a program does with a camera is here, in order.
 *
 *     omvrun <port> <script.py>
 *
 * <port> is a serial port (COM3, /dev/ttyACM0) or a network camera as name:address:port
 * (see examples/omvnet).
 */

#include "omv_camera.h"
#include "omv_exceptions.h"
#include "omv_port.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QThread>

#include <atomic>
#include <csignal>
#include <cstdio>

using namespace omv;

namespace {

std::atomic<bool> interrupted{false};

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() != 3) {
        std::fprintf(stderr, "usage: omvrun <port> <script.py>\n");
        return 2;
    }

    QFile file(args.at(2));
    if (!file.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "can't read %s: %s\n", qPrintable(args.at(2)), qPrintable(file.errorString()));
        return 1;
    }
    const QString script = QString::fromUtf8(file.readAll());

    // 1. A port. The factory makes a serial port or a network port, by the name.
    OMVPort *port = OMVPortFactory::createPort(args.at(1));
    port->setReadBufferSize(64 * 1024 * 1024); // QSerialPort misbehaves with no limit set
    if (!port->open(QIODevice::ReadWrite) || !port->setDataTerminalReady(true)) {
        std::fprintf(stderr, "can't open %s: %s\n", qPrintable(args.at(1)), qPrintable(port->errorString()));
        return 1;
    }

    // 2. A camera on it. The port knows what kind of link it is, so ask it: acknowledgements
    //    only where data can be lost, events only where the camera can send unasked.
    OMVCamera cam(port, true, true, !port->reliableTransport(), port->fullDuplexTransport(),
                  port->readTimeoutMs() / 1000.0, 3, port->maxPayload());

    std::signal(SIGINT, [](int) { interrupted = true; });

    // 3. Everything else, in one try block. A call throws when the camera stops answering
    //    (unplugged, reset) or refuses something; lost packets are retried inside the call.
    try {
        cam.connect();

        if (cam.scriptRunning(true)) { // main.py, or what somebody left running
            cam.stop();
        }
        cam.readStdout(); // ...and throw away what it printed

        cam.exec(script);

        // 4. The camera sends nothing unasked, so ask: a millisecond or so apart is how the
        //    OpenMV IDE does it. Leave once the script has ended and its output has been read.
        bool running = true;
        while (running && !interrupted) {
            running = cam.scriptRunning();
            const QString text = cam.readStdout();
            if (!text.isEmpty()) {
                std::fputs(qPrintable(text), stdout);
                std::fflush(stdout);
            }
            QThread::msleep(1);
        }

        if (interrupted) {
            cam.stop();
        }
        cam.disconnect();
    } catch (const OMVPException &e) {
        std::fprintf(stderr, "\nerror: %s\n", e.what());
        delete port;
        return 1;
    }

    delete port;
    return 0;
}
