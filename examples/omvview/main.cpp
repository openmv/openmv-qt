/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * omvview: a window on an OpenMV Cam -- its frame buffer, and what its script prints. A small
 * OpenMV IDE, to show how a GUI program uses the library: through OMVSession, which never blocks.
 *
 *     omvview <port> [script.py] [--for <seconds>]
 *
 * <port> is a serial port (COM3, /dev/ttyACM0) or a network camera as name:address:port. With no
 * script it runs a capture loop. --for closes the window by itself after that long.
 *
 * How it goes: every request to the camera is a slot on OMVSession that returns at once, and the
 * answer is a signal, later. So the program is a chain -- open the port, find the protocol,
 * connect, run the script -- and after that a timer that keeps asking for text and frames.
 *
 * This handles firmware 5.0.0 and later (the v2 protocol). For older firmware (v1), OMVSession
 * also has to be told what that firmware version does differently (see "public slots: // private"
 * in omv_session.h, and connect() in the OpenMV IDE).
 */

#include "omv_session.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QTimer>
#include <QtGui/QCloseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStatusBar>

#include <cstdio>

using namespace omv::session;

namespace {

const char captureLoop[] =
    "import csi, time\n"
    "c = csi.CSI()\n"
    "c.reset()\n"
    "c.pixformat(csi.RGB565)\n"
    "c.framesize(csi.QVGA)\n"
    "clock = time.clock()\n"
    "while True:\n"
    "    clock.tick()\n"
    "    c.snapshot()\n"
    "    print(clock.fps())\n";

class Viewer : public QMainWindow
{
public:
    Viewer(const QString &portName, const QByteArray &script)
        : m_script(script),
          // The thread owns the port and speaks the protocol. Its settings are the OpenMV IDE's
          // settings.json (timeouts to override, and the table of known boards); none are needed.
          m_thread(new OMVSerialThread(QJsonDocument())),
          m_camera(new OMVSession(m_thread)),
          m_frame(new QLabel),
          m_output(new QPlainTextEdit)
    {
        m_frame->setAlignment(Qt::AlignCenter);
        m_frame->setMinimumSize(320, 240);
        m_output->setReadOnly(true);
        m_output->setMaximumBlockCount(1000);
        auto *splitter = new QSplitter(Qt::Vertical);
        splitter->addWidget(m_frame);
        splitter->addWidget(m_output);
        setCentralWidget(splitter);
        setWindowTitle(QStringLiteral("omvview - %1").arg(portName));
        statusBar()->showMessage(QStringLiteral("Opening %1...").arg(portName));

        // The chain: each answer asks the next question.
        connect(m_thread, &OMVSerialThread::openResult, this, [this](const QString &error) {
            if (!error.isEmpty()) {
                return fail(error);
            }
            m_camera->checkProtocolVerison(false);
        });
        connect(m_camera, &OMVSession::protocolVersionDone, this, [this] {
            m_camera->getFirmwareVersion(); // on v2 this is what connects to the camera
        });
        connect(m_camera, &OMVSession::firmwareVersion, this, [this](int major, int minor, int patch) {
            if (m_camera->getTimeout()) {
                return fail(QStringLiteral("the camera didn't answer"));
            }
            m_firmware = QStringLiteral("Firmware %1.%2.%3").arg(major).arg(minor).arg(patch);
            statusBar()->showMessage(m_firmware);
            // Commands queue: these three run in order, with no waiting in between.
            m_camera->scriptStop();
            m_camera->fbEnable(true);
            m_camera->scriptExec(m_script);
        });
        connect(m_camera, &OMVSession::scriptExecDone, this, [this] {
            m_fpsTimer.start();
            m_poll.start(5);
        });

        // What comes back from the polling.
        connect(m_camera, &OMVSession::printData, this, [this](const QByteArray &text) {
            m_output->moveCursor(QTextCursor::End);
            m_output->insertPlainText(QString::fromUtf8(text));
            m_output->moveCursor(QTextCursor::End);
        });
        connect(m_camera, &OMVSession::frameBufferData, this, [this](const QPixmap &frame) {
            m_frame->setPixmap(frame.scaled(m_frame->size(), Qt::KeepAspectRatio));
            if (++m_frames, m_fpsTimer.elapsed() >= 1000) {
                statusBar()->showMessage(QStringLiteral("%1 - %2 fps")
                    .arg(m_firmware).arg(m_frames * 1000.0 / m_fpsTimer.restart(), 0, 'f', 1));
                m_frames = 0;
            }
        });
        connect(m_camera, &OMVSession::scriptRunning, this, [this](bool running) {
            if (!running && m_poll.isActive()) {
                statusBar()->showMessage(m_firmware + QStringLiteral(" - the script ended"));
            }
        });

        // The polling: ask again only once the last answer is in, so that requests can't pile up
        // behind a slow link. A command that went unanswered sets the timeout flag; the port is
        // gone by then.
        connect(&m_poll, &QTimer::timeout, this, [this] {
            if (m_camera->getTimeout()) {
                return fail(QStringLiteral("the camera stopped answering"));
            }
            if (!m_camera->getTxBufferQueued()) {
                m_camera->getTxBuffer();
            }
            if (!m_camera->frameSizeDumpQueued()) {
                m_camera->frameSizeDump();
            }
            if (!m_camera->getScriptRunningQueued()) {
                m_camera->getScriptRunning();
            }
        });

        connect(m_camera, &OMVSession::closeResponse, qApp, &QCoreApplication::quit);

        // The thread's slots are reached through its signals: this is how to call open().
        emit m_thread->open(portName);
    }

    ~Viewer() override
    {
        delete m_camera; // the session first, then the thread it uses
        delete m_thread;
    }

protected:
    // Closing the window: stop the script, let go of the camera, then quit (on closeResponse).
    void closeEvent(QCloseEvent *event) override
    {
        if (!m_closing) {
            m_closing = true;
            m_poll.stop();
            m_camera->scriptStop();
            m_camera->close();
            event->ignore();
            QTimer::singleShot(3000, qApp, &QCoreApplication::quit); // ...or the camera is gone
        }
    }

private:
    void fail(const QString &why)
    {
        m_poll.stop();
        statusBar()->showMessage(QStringLiteral("Error: %1").arg(why));
        std::fprintf(stderr, "error: %s\n", qPrintable(why));
        m_failed = true;
    }

public:
    bool failed() const { return m_failed; }

private:
    QByteArray m_script;
    OMVSerialThread *m_thread;
    OMVSession *m_camera;
    QLabel *m_frame;
    QPlainTextEdit *m_output;
    QTimer m_poll;
    QElapsedTimer m_fpsTimer;
    QString m_firmware;
    int m_frames = 0;
    bool m_closing = false;
    bool m_failed = false;
};

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);

    int seconds = 0;
    const int forAt = args.indexOf(QStringLiteral("--for"));
    if (forAt >= 0 && forAt + 1 < args.size()) {
        seconds = args.at(forAt + 1).toInt();
        args.remove(forAt, 2);
    }
    if (args.isEmpty() || args.size() > 2) {
        std::fprintf(stderr, "usage: omvview <port> [script.py] [--for <seconds>]\n");
        return 2;
    }

    QByteArray script(captureLoop);
    if (args.size() == 2) {
        QFile file(args.at(1));
        if (!file.open(QIODevice::ReadOnly)) {
            std::fprintf(stderr, "can't read %s: %s\n", qPrintable(args.at(1)), qPrintable(file.errorString()));
            return 1;
        }
        script = file.readAll();
    }

    Viewer viewer(args.at(0), script);
    viewer.resize(660, 640);
    viewer.show();
    if (seconds > 0) {
        QTimer::singleShot(seconds * 1000, &viewer, &QWidget::close);
    }
    const int code = app.exec();
    return viewer.failed() ? 1 : code;
}
