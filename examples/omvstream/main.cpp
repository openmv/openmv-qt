/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * omvstream: connect to an OpenMV Cam, run a capture script, stream frames for a while and report
 * the frame rate -- the same loop the OpenMV IDE runs.
 *
 *     omvstream <port> [seconds] [framesize]
 *
 * <port> is a serial port (COM3, /dev/ttyACM0) or a network camera as name:address:port
 * (cam:192.168.1.20:43985). framesize is any csi frame size name (QVGA, VGA, HD, ...).
 * Set OMV_LOG=1 to print the library's packet log to stderr.
 */

#include "omv_camera.h"
#include "omv_debug.h"
#include "omv_exceptions.h"
#include "omv_port.h"
#include "omv_transport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>

#include <algorithm>
#include <cstdio>

using namespace omv;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 2) {
        std::fprintf(stderr, "usage: omvstream <port> [seconds] [framesize]\n");
        return 2;
    }
    const QString portName = args.at(1);
    const int seconds = args.size() > 2 ? args.at(2).toInt() : 10;
    const QString frameSize = args.size() > 3 ? args.at(3) : QStringLiteral("QVGA");

    if (qEnvironmentVariableIsSet("OMV_LOG")) {
        OMVDebug::setSink([](const QString &line) { std::fprintf(stderr, "%s", qPrintable(line)); });
        OMVDebug::setEnabled(true);
        OMVTransport::setLoggingEnabled(true);
    }

    OMVPort *port = OMVPortFactory::createPort(portName);
    port->setReadBufferSize(64 * 1024 * 1024);
    if (!port->open(QIODevice::ReadWrite) || !port->setDataTerminalReady(true)) {
        std::fprintf(stderr, "can't open %s: %s\n", qPrintable(portName), qPrintable(port->errorString()));
        return 1;
    }

    // ACKs only on links that need them; see OMVPort::reliableTransport().
    OMVCamera cam(port, true, true, !port->reliableTransport(), true,
                  port->readTimeoutMs() / 1000.0, 3, port->maxPayload());

    try {
        cam.connect();
        std::printf("%s\n", qPrintable(cam.systemInfoString()));

        if (cam.scriptRunning(true)) {
            cam.stop();
        }
        cam.exec(QStringLiteral(
            "import csi, time\n"
            "c = csi.CSI()\n"
            "c.reset()\n"
            "c.pixformat(csi.RGB565)\n"
            "c.framesize(csi.%1)\n"
            "while True:\n"
            "    c.snapshot()\n").arg(frameSize));
        cam.streaming(true); // JPEG

        int frames = 0;
        qint64 bytes = 0;
        QList<qint64> gaps;
        QElapsedTimer run, gap;
        run.start();
        gap.start();
        while (run.elapsed() < seconds * 1000) {
            const QString out = cam.readStdout();
            if (!out.isEmpty()) {
                std::printf("%s", qPrintable(out));
            }
            OMVFrame frame;
            if (cam.frameReady() && cam.readFrame(frame)) {
                gaps.append(gap.restart());
                ++frames;
                bytes += frame.raw_size;
            }
            QThread::msleep(1);
        }

        std::sort(gaps.begin(), gaps.end());
        const double secs = run.elapsed() / 1000.0;
        std::printf("%s: %d frames, %.1f fps, %.1f KB/frame, %.0f KB/s, median gap %lld ms, worst %lld ms\n",
                    qPrintable(frameSize), frames, frames / secs,
                    frames ? bytes / 1024.0 / frames : 0.0, bytes / 1024.0 / secs,
                    gaps.isEmpty() ? 0 : gaps.at(gaps.size() / 2), gaps.isEmpty() ? 0 : gaps.last());

        cam.stop();
        cam.disconnect();
    } catch (const OMVPException &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
