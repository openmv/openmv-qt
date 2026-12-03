/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 */

#ifndef OMV_SERIAL_THREAD_H
#define OMV_SERIAL_THREAD_H

#include <QtCore>
#include <QtNetwork>
#include <QtGui/QPixmap>

#include "omv_serial_port_info.h"

#include "omv_camera.h"
#include "omv_port.h"

#include "omv_usb_ids.h"
#include "omv_usb_packet_sizes.h"
#include "omv_v1_constants.h"
#include "omv_v1_bootloader_constants.h"
#include "omv_serialize.h"

namespace omv {
namespace session {

// Whether this is a macOS build (Qt Creator's HostOsInfo answered this in the OpenMV IDE).
static inline bool isMacHost()
{
#ifdef Q_OS_MACOS
    return true;
#else
    return false;
#endif
}

typedef struct profile_record {
    uint32_t address;
    uint32_t caller;
    uint32_t call_count;
    uint32_t min_ticks;
    uint32_t max_ticks;
    uint64_t total_ticks;
    uint64_t total_cycles;
    QList<uint64_t> events;
} profile_record_t;

bool isTouchToReset(const QJsonDocument &settings, const OMVSerialPortInfo &port);

class OMVV1Command
{
public:
    explicit OMVV1Command(const QByteArray &data = QByteArray(),
                                           int responseLen = int(),
                                           int startWait = int(),
                                           int endWait = int(),
                                           bool perCommandWait = true,
                                           bool commandAbortOkay = false,
                                           bool readFlushBeforeCommnad = false,
                                           bool protocolProbe = false) :
        m_data(data),
        m_responseLen(responseLen),
        m_startWait(startWait),
        m_endWait(endWait),
        m_perCommandWait(perCommandWait),
        m_commandAbortOkay(commandAbortOkay),
        m_readFlushBeforeCommnad(readFlushBeforeCommnad),
        m_protocolProbe(protocolProbe)
    {
    }
    QByteArray m_data;
    int m_responseLen;
    int m_startWait; // in ms
    int m_endWait; // in ms
    bool m_perCommandWait;
    bool m_commandAbortOkay;
    bool m_readFlushBeforeCommnad;
    // Part of checkProtocolVerison()'s V1/V2 detection probe (see
    // OMVSerialThreadWorker::m_probeSawV2).
    bool m_protocolProbe;
};

class OMVV1CommandResult
{
public:
    explicit OMVV1CommandResult(bool ok = bool(),
                                                 const QByteArray &data = QByteArray()) :
        m_ok(ok),
        m_data(data)
    {
    }
    bool m_ok;
    QByteArray m_data;
};

class OMVSerialThreadWorker : public QObject
{
    Q_OBJECT

public:

    explicit OMVSerialThreadWorker(const QJsonDocument &settings = QJsonDocument(),
                                            QObject *parent = Q_NULLPTR);
    ~OMVSerialThreadWorker();

public slots:

    // Shared

    void enableV2Protocol(bool enable);
    void open(const QString &portName);

    // V1 protocol
    //
    // Serial thread only implements the transport layer of the protocol.
    // The GUI thread implements the transaction layer.

    void command(const OMVV1Command &command);

    void bootloaderStart(const QString &selectedPort);
    void bootloaderStop();
    void bootloaderReset();

    // V2 protocol
    //
    // Serial thread implements the transport and transaction layer of the protocol.

    void getMemoryStats();
    void getSystemInfo();
    void getProtocolStats();
    void readChannels();
    void writeChannel(const QString &name, const QByteArray &data);
    void getFirmwareVersion();
    void getJPEGPreferred();
    void getFrameReady(); // poll event
    void frameDump();
    void getArchString();
    void scriptExec(const QByteArray &data);
    void scriptStop();
    void getScriptRunning();
    void sysReset(bool enterBootloader = false);
    void fbEnable(bool enable);
    void setStreamSource(uint chipId);
    void jpegEnable(bool enable);
    void getTxBuffer();
    void sensorId();
    void getState();
    void readProfile();
    void setProfileMode(int mode);
    void setEventCounter(int event_num, int event_type);
    void profileReset();
    void close();

signals:

    // Shared

    void enableV2ProtocolResponse();
    void openResult(const QString &errorMessage);

    // V1 protocol
    //
    // Serial thread only implements the transport layer of the protocol.
    // The GUI thread implements the transaction layer.

    void commandResult(const OMVV1CommandResult &commandResult);

    void bootloaderStartResponse(bool ok, int version, int highspeed);
    void bootloaderStopResponse();
    void bootloaderResetResponse();

    // V2 protocol
    //
    // Serial thread implements the transport and transaction layer of the protocol.

    void memoryStats(bool timeout, bool error, const QVariantList &entries);
    void systemInfo(bool timeout, bool error, const QVariantMap &info);
    void protocolStats(bool timeout, bool error, const QVariantMap &host,
                       const QVariantMap &device, const QVariantList &channels);
    void channelsData(bool timeout, bool error, const QVariantList &channels);
    void writeChannelDone(bool timeout);
    void firmwareVersion(bool timeout, int major, int minor, int patch);
    void jpegPreferred(bool timeout, bool preferred);
    void frameReady(bool ready); // poll event
    void frameBufferData(bool timeout, const QPixmap &data);
    void cameraFrameRate(double fps); // on-camera FPS from the v5.0.0 stream header
    void frameBufferFormat(uint format); // pixel format of the last received frame
    void archString(bool timeout, const QString &arch);
    void scriptExecDone(bool timeout);
    void scriptStopDone(bool timeout);
    void scriptRunning(bool timeout, bool running);
    void sysResetDone(bool timeout);
    void fbEnableDone(bool timeout);
    void setStreamSourceDone(bool timeout);
    void jpegEnableDone(bool timeout);
    void printData(bool timeout, const QByteArray &data);
    void sensorIdDone(bool timeout, QList<int> ids);
    void getStateDone(bool timeout, bool running, bool profileEnabled, bool hasPMU,
                      const QByteArray &data, const QPixmap &img);
    void readProfileDone(bool timeout, const QList<profile_record_t> &records);
    void setProfileModeDone(bool timeout);
    void setEventCounterDone(bool timeout);
    void profileResetDone(bool timeout);
    void closeResponse(bool timeout);

private:

    void write(const QByteArray &data, int startWait, int stopWait, int timeout);

    // A step of open().
    void createCamera();

    // The steps of bootloaderStart().
    void resetCameraIntoBootloader(const QJsonObject &obj);
    QStringList bootloaderPortNames();
    void openBootloaderPort(const QString &portName);
    bool startBootloader(int bootloader_write_timeout, int bootloader_read_timeout, int bootloader_read_stall_timeout);

    // The steps of command().
    void learnMTU();
    void drainBeforeCommand(const OMVV1Command &command, const QJsonObject &obj);
    void answerProbeAsV2(const OMVV1Command &command);
    void logSend(const OMVV1Command &command, int dbgOp, int dbgLevel);
    void readResponse(const OMVV1Command &command, const QJsonObject &obj, bool dbgLog, int dbgLevel);
    void waitAfterCommand(const QJsonObject &obj);

    QTimer *m_idleTimer;
    QPointer<OMVPort> m_port;
    OMVCamera *m_camera;
    bool m_v2ProtocolEnabled;
    // Set by the protocol probe's pre-command drain when it sees a CRC-valid V2
    // packet header: the camera is already in V2 debug mode and talking (it sends
    // unsolicited events, e.g. a stdout notify every 50 ms while a script prints),
    // so the probe is answered locally as V2 instead of being written - the drain
    // would otherwise never see the port go idle. Reset by each probe's drain.
    bool m_probeSawV2;
    bool m_bootloaderStop;
    QJsonDocument m_firmwareSettings;
};

class OMVSerialThread : public QObject
{
    Q_OBJECT

public:

    explicit OMVSerialThread(const QJsonDocument &settings = QJsonDocument(),
                                    QObject *parent = Q_NULLPTR);

    // Serial-terminal debug-logging level for the v1 protocol (0 off .. 3 fragments).
    // Set on the GUI thread; read on the serial thread, so it's an atomic.
    static void setDebugLevel(int level);

    void terminate();

signals:

    // Shared

    void enableV2Protocol(bool enable);
    void enableV2ProtocolResponse();
    void open(const QString &portName);
    void openResult(const QString &errorMessage);

    // V1 protocol
    //
    // Serial thread only implements the transport layer of the protocol.
    // The GUI thread implements the transaction layer.

    void command(const OMVV1Command &command);
    void commandResult(const OMVV1CommandResult &commandResult);

    void bootloaderStart(const QString &selectedPort);
    void bootloaderStop();
    void bootloaderReset();

    void bootloaderStartResponse(bool ok, int version, int highspeed);
    void bootloaderStopResponse();
    void bootloaderResetResponse();

    void updateSettings(bool unstuckWithGetState);
    void settingsUpdated();

    // V2 protocol
    //
    // Serial thread implements the transport and transaction layer of the protocol.

    void getMemoryStats();
    void getSystemInfo();
    void getProtocolStats();
    void readChannels();
    void writeChannel(const QString &name, const QByteArray &data);
    void getFirmwareVersion();
    void getJPEGPreferred();
    void getFrameReady(); // poll event
    void frameDump();
    void getArchString();
    void scriptExec(const QByteArray &data);
    void scriptStop();
    void getScriptRunning();
    void sysReset(bool enterBootloader = false);
    void fbEnable(bool enable);
    void setStreamSource(uint chipId);
    void jpegEnable(bool enable);
    void getTxBuffer();
    void sensorId();
    void getState();
    void readProfile();
    void setProfileMode(int mode);
    void setEventCounter(int event_num, int event_type);
    void profileReset();
    void close();

    void memoryStats(bool timeout, bool error, const QVariantList &entries);
    void systemInfo(bool timeout, bool error, const QVariantMap &info);
    void protocolStats(bool timeout, bool error, const QVariantMap &host,
                       const QVariantMap &device, const QVariantList &channels);
    void channelsData(bool timeout, bool error, const QVariantList &channels);
    void writeChannelDone(bool timeout);
    void firmwareVersion(bool timeout, int major, int minor, int patch);
    void jpegPreferred(bool timeout, bool preferred);
    void frameReady(bool ready); // poll event
    void frameBufferData(bool timeout, const QPixmap &data);
    void cameraFrameRate(double fps); // on-camera FPS from the v5.0.0 stream header
    void frameBufferFormat(uint format); // pixel format of the last received frame
    void archString(bool timeout, const QString &arch);
    void scriptExecDone(bool timeout);
    void scriptStopDone(bool timeout);
    void scriptRunning(bool timeout, bool running);
    void sysResetDone(bool timeout);
    void fbEnableDone(bool timeout);
    void setStreamSourceDone(bool timeout);
    void jpegEnableDone(bool timeout);
    void printData(bool timeout, const QByteArray &data);
    void sensorIdDone(bool timeout, QList<int> ids);
    void getStateDone(bool timeout, bool running, bool profileEnabled, bool hasPMU,
                      const QByteArray &data, const QPixmap &img);
    void readProfileDone(bool timeout, const QList<profile_record_t> &records);
    void setProfileModeDone(bool timeout);
    void setEventCounterDone(bool timeout);
    void profileResetDone(bool timeout);
    void closeResponse(bool timeout);

private:

    QThread *m_thread;
    OMVSerialThreadWorker *m_port;
};

} // namespace session
} // namespace omv

#endif // OMV_SERIAL_THREAD_H
