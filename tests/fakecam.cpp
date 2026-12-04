/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * fakecam: a simulated OpenMV Cam on a local TCP port, for trying the examples (and anything else
 * built on the library) with no camera attached.
 *
 *     fakecam [seconds]                      serve until killed; prints the port name to use
 *     fakecam [seconds] -- <command> ...     run the command with {port} in its arguments replaced
 *                                            by the port name, and exit with its exit code
 *
 * It is the tests' FakeDevice with a little life in it: it doesn't run the script it is given, but
 * while one "runs" (for `seconds`, default 2) it prints a line ten times a second and shows a
 * moving bar on its frame buffer, then ends the script as a camera does.
 *
 *     fakecam -- omvrun {port} script.py
 */

#include "fakedevice.h"
#include "fakeserver.h"
#include "omv_image.h"

#include <QtCore/QBuffer>
#include <QtCore/QProcess>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QPainter>

#include <cstdio>

namespace {

QByteArray frameWithBarAt(int x)
{
    QImage image(320, 240, QImage::Format_RGB32);
    image.fill(QColor(20, 40, 60));
    QPainter painter(&image);
    painter.fillRect(x % 320, 0, 24, 240, QColor(230, 180, 40));
    painter.end();
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPG");
    return FakeDevice::frame(320, 240, omv::PIXFORMAT_JPEG, jpeg, true, 20.0f);
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    const int split = args.indexOf(QStringLiteral("--"));
    QStringList command = (split >= 0) ? args.mid(split + 1) : QStringList();
    if (split >= 0) {
        args = args.mid(0, split);
    }
    const int ticksToRun = (args.isEmpty() ? 2 : args.at(0).toInt()) * 20;

    FakeDevice dev;
    FakeServer server([&dev](const QByteArray &bytes) { return dev.feed(bytes); });

    // The "script": 20 ticks a second on the server's thread, where the camera lives.
    int started = 0, tick = 0;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        QByteArray events;
        server.run([&] {
            if (dev.executed.size() != started) { // a script was just started
                started = dev.executed.size();
                tick = 0;
                dev.channel(FakeDevice::STDOUT).data.append(
                    QStringLiteral("fakecam: \"running\" a %1 byte script\n").arg(dev.executed.last().size()).toUtf8());
            }
            if (!dev.running) {
                return;
            }
            ++tick;
            if (tick % 2 == 0) {
                dev.channel(FakeDevice::STDOUT).data.append(QStringLiteral("frame %1\n").arg(tick / 2).toUtf8());
            }
            dev.setFrame(frameWithBarAt(tick * 8));
            if (dev.events) {
                events.append(dev.emitEvent(FakeDevice::STREAM_CH, 0xFFFF));
            }
            if (tick >= ticksToRun) { // the script ends
                dev.running = false;
                if (dev.events) {
                    events.append(dev.emitEvent(FakeDevice::STDIN, 0));
                }
            }
        });
        if (!events.isEmpty()) {
            server.send(events);
        }
    });
    timer.start(50);

    if (command.isEmpty()) {
        std::printf("%s\n", qPrintable(server.portName()));
        std::fflush(stdout);
        return app.exec();
    }

    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    QObject::connect(&process, &QProcess::finished, &app, [&app](int code, QProcess::ExitStatus status) {
        app.exit(status == QProcess::NormalExit ? code : 1);
    });
    QObject::connect(&process, &QProcess::errorOccurred, &app, [&](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            std::fprintf(stderr, "fakecam: can't start %s\n", qPrintable(command.first()));
            app.exit(1);
        }
    });
    const QString program = command.takeFirst();
    command.replaceInStrings(QStringLiteral("{port}"), server.portName());
    process.start(program, command);
    return app.exec();
}
