/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * Network debugging: debugging an OpenMV Cam over WiFi or Ethernet instead of USB.
 *
 * A camera (firmware 6.0.0 or later) is set up for it by a boot.py that bootScript() writes: on
 * power-up it brings up the network, advertises the camera over mDNS as "omv-<serial>.local", and
 * serves the debug protocol on TCP port 43985. The agent that does this is
 * agent/omv_network_agent.py, embedded in the library. To set a camera up:
 *
 *   1. Write bootScript(config) to boot.py on the camera's drive (connected over USB), then reset
 *      the camera. While network debugging is on, USB debugging is off; write a config with
 *      interface Disabled, or delete boot.py, to go back to USB.
 *   2. Find the camera with OMVNetworkDiscovery (or know its address), and open
 *      OMVPortFactory::createPort(camera.portName()) -- an OMVNetworkPort -- like any other port.
 *
 * Code the user adds to boot.py below the "YOUR CODE BELOW" line is theirs: parseBootScript()
 * returns it, and bootScript() writes it back after the agent.
 */

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPair>
#include <QtCore/QString>
#include <QtNetwork/QHostAddress>

class QUdpSocket;

namespace omv {

// The network settings bootScript() bakes into boot.py.
struct OMVNetworkDebugConfig
{
    enum Interface { WiFi, Ethernet, Disabled };

    Interface interface = WiFi;
    QString serial;     // the camera's USB serial number: it is advertised as "omv-<serial>.local"
    QString ssid;       // WiFi only
    QString password;   // WiFi only
    QString security = QStringLiteral("auto"); // a network.WLAN SEC_* name ("wpa2_psk"), or "auto"
    bool staticIp = false;                     // else DHCP
    QString address;
    QString netmask = QStringLiteral("255.255.255.0");
    QString gateway;
    QString dns;
};

// A camera found on the network.
struct OMVNetworkCamera
{
    QString name;           // "omv-<serial>"
    QString serial;
    QHostAddress address;
    quint16 port = 0;

    // The name to open it by: OMVPortFactory::createPort(camera.portName()).
    QString portName() const;
};

class OMVNetworkDebug
{
public:
    // The TCP port the agent serves the debug protocol on.
    static constexpr quint16 DebugPort = 43985;
    // Where the agent's mDNS announcements go.
    static constexpr quint16 MdnsPort = 5353;
    static const char *const MdnsGroup; // "224.0.0.251"

    // The camera's mDNS host name, without ".local": "omv-<serial>", at most 32 characters.
    static QString hostName(const QString &serial);

    // The agent: the part of boot.py that does the work.
    static QString agentScript();

    // A complete boot.py: a header, the config, the agent, and then the user's own code.
    static QString bootScript(const OMVNetworkDebugConfig &config,
                              const QString &userCode = QString());

    // Reads an existing boot.py back: its config (left as is when the file has none) and the
    // user's code after the agent. Returns whether the file is a network debugging boot.py.
    static bool parseBootScript(const QString &text, OMVNetworkDebugConfig *config,
                                QString *userCode);

    // The config as the JSON boot.py carries, and back. Missing fields read as the defaults.
    static QByteArray configToJson(const OMVNetworkDebugConfig &config);
    static OMVNetworkDebugConfig configFromJson(const QByteArray &json);

    // The A records (host name and IPv4 address) in an mDNS packet. The packet came off the
    // network, so it is parsed defensively: a malformed one yields fewer records, never a crash.
    static QList<QPair<QString, QHostAddress>> parseMdnsARecords(const QByteArray &packet);
};

// Listens for cameras announcing themselves (every 2 seconds while network debugging is on).
class OMVNetworkDiscovery : public QObject
{
    Q_OBJECT

public:
    explicit OMVNetworkDiscovery(QObject *parent = nullptr);
    ~OMVNetworkDiscovery() override;

    // Starts listening, on every multicast-capable interface. Returns false if the port can't be
    // bound. The port is only for tests; cameras announce on MdnsPort.
    bool start(quint16 port = OMVNetworkDebug::MdnsPort);
    void stop();
    bool isListening() const;

signals:
    // Once per announcement: a camera that keeps announcing is still there.
    void cameraAnnounced(const omv::OMVNetworkCamera &camera);

private:
    void readPendingDatagrams();

    QUdpSocket *m_socket = nullptr;
};

} // namespace omv

Q_DECLARE_METATYPE(omv::OMVNetworkCamera) // GCOVR_EXCL_BR_LINE: Qt's macro
