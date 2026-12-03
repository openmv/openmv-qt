/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * Network debugging: the boot.py it writes and reads back, and finding cameras over mDNS.
 */

#include "omv_netdebug.h"
#include "testlog.h"

#include <QtCore/QFile>
#include <QtNetwork/QUdpSocket>
#include <QtTest/QSignalSpy>
#include <QtTest/QtTest>

using namespace omv;

namespace {

void putName(QByteArray &p, const QByteArray &dotted)
{
    for (const QByteArray &label : dotted.split('.')) {
        p.append(char(label.size()));
        p.append(label);
    }
    p.append('\0');
}

void put16(QByteArray &p, quint16 v)
{
    p.append(char(v >> 8));
    p.append(char(v & 0xFF));
}

void put32(QByteArray &p, quint32 v)
{
    put16(p, quint16(v >> 16));
    put16(p, quint16(v & 0xFFFF));
}

QByteArray header(quint16 questions, quint16 answers, quint16 authorities = 0,
                  quint16 additionals = 0)
{
    QByteArray p;
    put16(p, 0);      // id
    put16(p, 0x8400); // a response
    put16(p, questions);
    put16(p, answers);
    put16(p, authorities);
    put16(p, additionals);
    return p;
}

// A resource record: NAME (already in p), then TYPE, CLASS, TTL and RDATA.
void putRecord(QByteArray &p, quint16 type, const QByteArray &rdata)
{
    put16(p, type);
    put16(p, 0x8001); // IN, cache flush
    put32(p, 120);
    put16(p, quint16(rdata.size()));
    p.append(rdata);
}

QByteArray ipv4(quint8 a, quint8 b, quint8 c, quint8 d)
{
    QByteArray r;
    r.append(char(a)).append(char(b)).append(char(c)).append(char(d));
    return r;
}

// What the agent sends: one answer, "omv-<serial>.local" A <ip>.
QByteArray announcement(const QByteArray &host, const QByteArray &ip)
{
    QByteArray p = header(0, 1);
    putName(p, host);
    putRecord(p, 1, ip);
    return p;
}

OMVNetworkDebugConfig sampleConfig()
{
    OMVNetworkDebugConfig c;
    c.serial = QStringLiteral("004732634236");
    c.ssid = QStringLiteral("My \"Network\"");
    c.password = QStringLiteral("p@ss'word\\");
    c.security = QStringLiteral("wpa2_psk");
    c.staticIp = true;
    c.address = QStringLiteral("192.168.1.50");
    c.netmask = QStringLiteral("255.255.0.0");
    c.gateway = QStringLiteral("192.168.1.1");
    c.dns = QStringLiteral("8.8.8.8");
    return c;
}

void compareConfigs(const OMVNetworkDebugConfig &a, const OMVNetworkDebugConfig &b)
{
    QCOMPARE(a.interface, b.interface);
    QCOMPARE(a.serial, b.serial);
    QCOMPARE(a.ssid, b.ssid);
    QCOMPARE(a.password, b.password);
    QCOMPARE(a.security, b.security);
    QCOMPARE(a.staticIp, b.staticIp);
    QCOMPARE(a.address, b.address);
    QCOMPARE(a.netmask, b.netmask);
    QCOMPARE(a.gateway, b.gateway);
    QCOMPARE(a.dns, b.dns);
}

} // namespace

class TestNetDebug : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { enableTestLogging(); }

    void hostNames()
    {
        QCOMPARE(OMVNetworkDebug::hostName(QStringLiteral("004732634236")),
                 QStringLiteral("omv-004732634236"));
        // The agent caps its name at 32 characters; so does this.
        QCOMPARE(OMVNetworkDebug::hostName(QString(40, QLatin1Char('a'))).size(), 32);
    }

    void portNames()
    {
        OMVNetworkCamera camera;
        camera.name = QStringLiteral("omv-1234");
        camera.address = QHostAddress(QStringLiteral("192.168.4.29"));
        camera.port = OMVNetworkDebug::DebugPort;
        QCOMPARE(camera.portName(), QStringLiteral("omv-1234:192.168.4.29:43985"));
    }

    // The embedded agent is the file in agent/, byte for byte (with LF line endings).
    void agentIsEmbedded()
    {
        QFile file(QStringLiteral(OMV_AGENT_PATH));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString expected = QString::fromUtf8(file.readAll()).remove(QLatin1Char('\r'));
        QCOMPARE(OMVNetworkDebug::agentScript(), expected);
        QVERIFY(expected.contains(QStringLiteral("_cfg = json.loads(_WIFI_DEBUG_CONFIG)")));
    }

    void bootScriptLayout()
    {
        const QString boot = OMVNetworkDebug::bootScript(sampleConfig());
        const qsizetype config = boot.indexOf(QStringLiteral("_WIFI_DEBUG_CONFIG = \"\"\""));
        const qsizetype agent = boot.indexOf(OMVNetworkDebug::agentScript());
        const qsizetype user = boot.indexOf(QStringLiteral("# ===== OPENMV WIFI DEBUG: YOUR CODE BELOW"));
        QVERIFY(boot.startsWith(QStringLiteral("# OpenMV network debugging boot.py")));
        QVERIFY(config > 0);
        QVERIFY(agent > config);
        QVERIFY(user > agent);
        QVERIFY(boot.endsWith(QStringLiteral("# Your application code goes here.\n")));
    }

    void bootScriptRoundTrips()
    {
        const OMVNetworkDebugConfig in = sampleConfig();
        const QString code = QStringLiteral("import time\nprint('mine')\n");

        OMVNetworkDebugConfig out;
        QString userCode;
        QVERIFY(OMVNetworkDebug::parseBootScript(OMVNetworkDebug::bootScript(in, code), &out,
                                                 &userCode));
        compareConfigs(out, in);
        QCOMPARE(userCode, code);
    }

    void interfacesRoundTrip_data()
    {
        QTest::addColumn<int>("interface");
        QTest::newRow("wifi") << int(OMVNetworkDebugConfig::WiFi);
        QTest::newRow("ethernet") << int(OMVNetworkDebugConfig::Ethernet);
        QTest::newRow("disabled") << int(OMVNetworkDebugConfig::Disabled);
    }

    void interfacesRoundTrip()
    {
        QFETCH(int, interface);
        OMVNetworkDebugConfig in;
        in.interface = OMVNetworkDebugConfig::Interface(interface);
        const OMVNetworkDebugConfig out =
            OMVNetworkDebug::configFromJson(OMVNetworkDebug::configToJson(in));
        compareConfigs(out, in);
    }

    // With DHCP the static addresses aren't written at all.
    void dhcpLeavesOutTheAddresses()
    {
        OMVNetworkDebugConfig c = sampleConfig();
        c.staticIp = false;
        const QByteArray json = OMVNetworkDebug::configToJson(c);
        QVERIFY(json.contains("\"dhcp\""));
        QVERIFY(!json.contains("192.168.1.50"));
    }

    void missingFieldsReadAsDefaults()
    {
        const OMVNetworkDebugConfig defaults;
        compareConfigs(OMVNetworkDebug::configFromJson(QByteArray()), defaults);
        compareConfigs(OMVNetworkDebug::configFromJson("not json"), defaults);
        compareConfigs(OMVNetworkDebug::configFromJson("{\"interface\": \"carrier pigeon\"}"),
                       defaults);
    }

    void parsingOtherFiles()
    {
        OMVNetworkDebugConfig config = sampleConfig();
        QString userCode = QStringLiteral("untouched");

        // Somebody else's boot.py: not ours, nothing read.
        QVERIFY(!OMVNetworkDebug::parseBootScript(QStringLiteral("print('hi')\n"), &config,
                                                  &userCode));
        compareConfigs(config, sampleConfig());
        QCOMPARE(userCode, QStringLiteral("untouched"));

        // Markers without the config string between them.
        const QString noQuotes = QStringLiteral("# >>> OPENMV WIFI DEBUG CONFIG (auto-generated) >>>\n"
                                                "# <<< OPENMV WIFI DEBUG CONFIG <<<\n");
        QVERIFY(!OMVNetworkDebug::parseBootScript(noQuotes, &config, &userCode));
        const QString oneQuote = QStringLiteral("# >>> OPENMV WIFI DEBUG CONFIG (auto-generated) >>>\n"
                                                "x = \"\"\"\n"
                                                "# <<< OPENMV WIFI DEBUG CONFIG <<<\n");
        QVERIFY(!OMVNetworkDebug::parseBootScript(oneQuote, &config, &userCode));

        // The end marker before the begin marker.
        const QString backwards = QStringLiteral("# <<< OPENMV WIFI DEBUG CONFIG <<<\n"
                                                 "# >>> OPENMV WIFI DEBUG CONFIG (auto-generated) >>>\n");
        QVERIFY(!OMVNetworkDebug::parseBootScript(backwards, &config, &userCode));

        // The user line as the file's last line: no user code.
        const QString boot = OMVNetworkDebug::bootScript(OMVNetworkDebugConfig());
        const QString cut = boot.left(boot.indexOf(QStringLiteral("(preserved across edits) =====")) + 30);
        QVERIFY(OMVNetworkDebug::parseBootScript(cut, &config, &userCode));
        QVERIFY(userCode.isEmpty());
    }

    void mdnsAnnouncement()
    {
        const auto records = OMVNetworkDebug::parseMdnsARecords(
            announcement("omv-004732634236.local", ipv4(192, 168, 4, 29)));
        QCOMPARE(records.size(), 1);
        QCOMPARE(records.at(0).first, QStringLiteral("omv-004732634236.local"));
        QCOMPARE(records.at(0).second, QHostAddress(QStringLiteral("192.168.4.29")));
    }

    // Questions are skipped, other record types are stepped over, and a compressed name resolves.
    void mdnsMixedPacket()
    {
        QByteArray p = header(1, 2, 0, 1);
        putName(p, "omv-x.local");
        put16(p, 1);
        put16(p, 1); // the question
        const int nameOffset = p.size();
        putName(p, "cam.local");
        putRecord(p, 16, QByteArray("\x05hello", 6)); // TXT: skipped
        p.append(char(0xC0 | (nameOffset >> 8))).append(char(nameOffset & 0xFF)); // -> "cam.local"
        putRecord(p, 1, ipv4(10, 0, 0, 7));
        putName(p, "v6.local");
        putRecord(p, 28, QByteArray(16, '\x01')); // AAAA: skipped

        const auto records = OMVNetworkDebug::parseMdnsARecords(p);
        QCOMPARE(records.size(), 1);
        QCOMPARE(records.at(0).first, QStringLiteral("cam.local"));
        QCOMPARE(records.at(0).second, QHostAddress(QStringLiteral("10.0.0.7")));
    }

    void mdnsMalformedPackets()
    {
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(QByteArray()).isEmpty());
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(QByteArray(5, '\0')).isEmpty());

        // Cut short inside a label, inside the record fields, and inside the address.
        const QByteArray full = announcement("omv-1.local", ipv4(1, 2, 3, 4));
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(full.left(15)).isEmpty());
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(full.left(full.size() - 8)).isEmpty());
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(full.left(full.size() - 2)).isEmpty());

        // Cut short inside the first of two questions.
        QByteArray question = header(2, 1);
        putName(question, "omv-1.local");
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(question.left(question.size() - 3)).isEmpty());

        // Cut short inside a compression pointer.
        QByteArray pointer = header(0, 1);
        pointer.append(char(0xC0));
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(pointer).isEmpty());

        // An A record whose address isn't 4 bytes is skipped.
        QByteArray odd = header(0, 1);
        putName(odd, "omv-1.local");
        putRecord(odd, 1, QByteArray(6, '\x01'));
        QVERIFY(OMVNetworkDebug::parseMdnsARecords(odd).isEmpty());

        // A compression pointer to itself: followed a bounded number of times, then given up on.
        QByteArray loop = header(0, 1);
        loop.append(char(0xC0)).append(char(12));
        putRecord(loop, 1, ipv4(1, 1, 1, 1));
        const auto records = OMVNetworkDebug::parseMdnsARecords(loop);
        QCOMPARE(records.size(), 1);
        QVERIFY(records.at(0).first.isEmpty());
    }

    void discoveryFindsCameras()
    {
        const quint16 port = freeUdpPort();
        OMVNetworkDiscovery discovery;
        QVERIFY(!discovery.isListening());
        QVERIFY(discovery.start(port));
        QVERIFY(discovery.isListening());

        QSignalSpy spy(&discovery, &OMVNetworkDiscovery::cameraAnnounced);
        QUdpSocket sender;
        // Not a camera, then a camera: only the camera is reported.
        sender.writeDatagram(announcement("printer.local", ipv4(127, 0, 0, 2)),
                             QHostAddress::LocalHost, port);
        sender.writeDatagram(announcement("omv-abc.lan", ipv4(127, 0, 0, 3)),
                             QHostAddress::LocalHost, port);
        sender.writeDatagram(announcement("OMV-004732634236.local", ipv4(127, 0, 0, 1)),
                             QHostAddress::LocalHost, port);
        QTRY_COMPARE(spy.size(), 1);

        const auto camera = spy.at(0).at(0).value<OMVNetworkCamera>();
        QCOMPARE(camera.name, QStringLiteral("OMV-004732634236"));
        QCOMPARE(camera.serial, QStringLiteral("004732634236"));
        QCOMPARE(camera.address, QHostAddress(QHostAddress::LocalHost));
        QCOMPARE(camera.port, OMVNetworkDebug::DebugPort);

        discovery.stop();
        QVERIFY(!discovery.isListening());
    }

    void discoveryReportsABindFailure()
    {
        // A port held exclusively can't be shared.
        QUdpSocket holder;
        QVERIFY(holder.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::DontShareAddress));
        OMVNetworkDiscovery discovery;
        QVERIFY(!discovery.start(holder.localPort()));
        QVERIFY(!discovery.isListening());
    }

private:
    static quint16 freeUdpPort()
    {
        QUdpSocket probe;
        probe.bind(QHostAddress::AnyIPv4, 0);
        return probe.localPort();
    }
};

QTEST_GUILESS_MAIN(TestNetDebug)
#include "tst_netdebug.moc"
