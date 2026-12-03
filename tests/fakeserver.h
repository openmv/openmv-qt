/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * A fake camera on a local TCP port: whatever a client sends goes to feed(), and what feed()
 * returns goes back. It runs on its own thread, so a test can block on the client side. The
 * session layer opens ports by name, so a network port is how a test hands it a fake camera.
 */

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <functional>

class FakeServer : public QObject
{
    Q_OBJECT

public:
    using Feed = std::function<QByteArray(const QByteArray &)>;

    explicit FakeServer(Feed feed) : m_feed(std::move(feed))
    {
        moveToThread(&m_thread);
        m_thread.start();
        QMetaObject::invokeMethod(this, "listen", Qt::BlockingQueuedConnection);
    }

    ~FakeServer() override
    {
        QMetaObject::invokeMethod(this, "shutdown", Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
    }

    quint16 port() const { return m_port; }

    // The name to open it by: an OMVNetworkPort, "name:address:port".
    QString portName() const { return QStringLiteral("fake:127.0.0.1:%1").arg(m_port); }

    // Run something on the server's thread, where the fake camera lives.
    void run(const std::function<void()> &f)
    {
        QMetaObject::invokeMethod(this, [f] { f(); }, Qt::BlockingQueuedConnection);
    }

    // Push bytes at the client unasked, as a camera sending an event does.
    void send(const QByteArray &bytes)
    {
        run([this, bytes] {
            if (m_socket) {
                m_socket->write(bytes);
                m_socket->flush();
            }
        });
    }

    // Drop the connection, as an unplugged camera does.
    void disconnectClient()
    {
        run([this] {
            if (m_socket) {
                m_socket->abort();
            }
        });
    }

private slots:
    void listen()
    {
        m_server = new QTcpServer(this);
        m_server->listen(QHostAddress::LocalHost, 0);
        m_port = m_server->serverPort();
        connect(m_server, &QTcpServer::newConnection, this, [this] {
            m_socket = m_server->nextPendingConnection();
            QTcpSocket *s = m_socket;
            connect(s, &QTcpSocket::readyRead, s, [this, s] {
                const QByteArray reply = m_feed(s->readAll());
                if (!reply.isEmpty()) {
                    s->write(reply);
                    s->flush();
                }
            });
            connect(s, &QTcpSocket::disconnected, s, [this, s] {
                if (m_socket == s) {
                    m_socket = nullptr;
                }
                s->deleteLater();
            });
        });
    }

    void shutdown()
    {
        delete m_server;
        m_server = nullptr;
        m_socket = nullptr;
    }

private:
    Feed m_feed;
    QThread m_thread;
    QTcpServer *m_server = nullptr;
    QTcpSocket *m_socket = nullptr;
    quint16 m_port = 0;
};
