/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 */

#include "omv_constants.h"
#include "omv_debug.h"
#include "omv_exceptions.h"

#include <QtTest/QtTest>

using namespace omv;

class TestMisc : public QObject
{
    Q_OBJECT

private slots:
    // A QDebug manipulator of the library's own (QDebug &(*)(QDebug &)) is applied.
    void debugManipulators()
    {
        QStringList lines;
        OMVDebug::setSink([&lines](const QString &line) { lines.append(line); });
        OMVDebug::setEnabled(true);
        omvDebug() << static_cast<QDebug &(*)(QDebug &)>([](QDebug &d) -> QDebug & { return d << "tagged"; });
        OMVDebug::setEnabled(false);
        omvDebug() << static_cast<QDebug &(*)(QDebug &)>([](QDebug &d) -> QDebug & { return d << "hidden"; });
        OMVDebug::setSink(nullptr);
        QCOMPARE(lines.size(), 1);
        QVERIFY(lines.at(0).contains(QStringLiteral("tagged")));
    }

    void opcodeNames()
    {
        const QList<QPair<quint8, QString>> names = {
            {OMVPOpcode::PROTO_SYNC, "PROTO_SYNC"}, {OMVPOpcode::PROTO_GET_CAPS, "PROTO_GET_CAPS"},
            {OMVPOpcode::PROTO_SET_CAPS, "PROTO_SET_CAPS"}, {OMVPOpcode::PROTO_STATS, "PROTO_STATS"},
            {OMVPOpcode::PROTO_VERSION, "PROTO_VERSION"}, {OMVPOpcode::SYS_MEMORY, "SYS_MEMORY"},
            {OMVPOpcode::SYS_RESET, "SYS_RESET"}, {OMVPOpcode::SYS_BOOT, "SYS_BOOT"},
            {OMVPOpcode::SYS_INFO, "SYS_INFO"}, {OMVPOpcode::SYS_EVENT, "SYS_EVENT"},
            {OMVPOpcode::CHANNEL_LIST, "CHANNEL_LIST"}, {OMVPOpcode::CHANNEL_POLL, "CHANNEL_POLL"},
            {OMVPOpcode::CHANNEL_LOCK, "CHANNEL_LOCK"}, {OMVPOpcode::CHANNEL_UNLOCK, "CHANNEL_UNLOCK"},
            {OMVPOpcode::CHANNEL_SHAPE, "CHANNEL_SHAPE"}, {OMVPOpcode::CHANNEL_SIZE, "CHANNEL_SIZE"},
            {OMVPOpcode::CHANNEL_READ, "CHANNEL_READ"}, {OMVPOpcode::CHANNEL_WRITE, "CHANNEL_WRITE"},
            {OMVPOpcode::CHANNEL_IOCTL, "CHANNEL_IOCTL"}, {OMVPOpcode::CHANNEL_EVENT, "CHANNEL_EVENT"},
        };
        for (const auto &n : names) {
            QCOMPARE(opcodeName(n.first), n.second);
        }
        QVERIFY(opcodeName(0xEE).isEmpty());
    }

    void eventTypeNames()
    {
        QCOMPARE(eventTypeName(OMVPEventType::CHANNEL_REGISTERED), QStringLiteral("CHANNEL_REGISTERED"));
        QCOMPARE(eventTypeName(OMVPEventType::CHANNEL_UNREGISTERED), QStringLiteral("CHANNEL_UNREGISTERED"));
        QCOMPARE(eventTypeName(OMVPEventType::SOFT_REBOOT), QStringLiteral("SOFT_REBOOT"));
        QVERIFY(eventTypeName(0x1234).isEmpty());
    }

    void debugGoesToTheSinkOnlyWhenEnabled()
    {
        QStringList lines;
        OMVDebug::setSink([&lines](const QString &line) { lines.append(line); });

        OMVDebug::setEnabled(false);
        QVERIFY(!OMVDebug::isEnabled());
        omvDebug() << "hidden";
        omvDebug().noquote().nospace() << QStringLiteral("a") << 1;
        omvDebug().space() << "x" << Qt::hex << 255;
        omvDebug(true) << "gated on";   // the same strings as below, with logging on
        omvDebug(false) << "gated off";
        QVERIFY(lines.isEmpty());

        OMVDebug::setEnabled(true);
        QVERIFY(OMVDebug::isEnabled());
        omvDebug() << "shown" << 42;
        omvDebug().noquote().nospace() << QStringLiteral("a") << QStringLiteral("b");
        omvDebug().space() << "x" << Qt::hex << 255;
        omvDebug(false) << "gated off";
        omvDebug(true) << "gated on";
        QCOMPARE(lines.size(), 4);
        // One message per line (QDebug's spacing leaves a trailing space).
        QVERIFY(lines.at(0).endsWith(QLatin1Char('\n')));
        QCOMPARE(lines.at(0).trimmed(), QStringLiteral("shown 42"));
        QCOMPARE(lines.at(1).trimmed(), QStringLiteral("ab"));
        QCOMPARE(lines.at(2).trimmed(), QStringLiteral("x ff"));
        QCOMPARE(lines.at(3).trimmed(), QStringLiteral("gated on"));

        omvDebug(); // nothing said: nothing sent
        QCOMPARE(lines.size(), 4);

        OMVDebug::setSink(nullptr);
        omvDebug() << "no sink"; // dropped, not printed
        OMVDebug::setEnabled(false);
    }

    void exceptions()
    {
        // Every protocol error is an OMVPException (and a std::runtime_error) carrying its text.
        try { throw OMVPTimeoutException("t"); } catch (const OMVPException &e) { QCOMPARE(QString(e.what()), QStringLiteral("t")); }
        try { throw OMVPChecksumException("c"); } catch (const std::runtime_error &e) { QCOMPARE(QString(e.what()), QStringLiteral("c")); }
        try { throw OMVPSequenceException("s"); } catch (const OMVPException &e) { QCOMPARE(QString(e.what()), QStringLiteral("s")); }
        try { throw OMVPResyncException("r"); } catch (const OMVPException &e) { QCOMPARE(QString(e.what()), QStringLiteral("r")); }
    }
};

QTEST_GUILESS_MAIN(TestMisc)
#include "tst_misc.moc"
