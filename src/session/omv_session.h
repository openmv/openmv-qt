/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 */

#ifndef OPENMVPLUGINIO_H
#define OPENMVPLUGINIO_H

#include <QtCore>
#include <QtGui>

#include "omv_serial_thread.h"

#include "omv_pixformat.h"

namespace OpenMV {
namespace Internal {

class OpenMVPluginIO : public QObject
{
    Q_OBJECT

public:

    explicit OpenMVPluginIO(OpenMVPluginSerialPort *port, QObject *parent = Q_NULLPTR);
    bool v2ProtocolEnabled() const { return m_v2ProtocolEnabled; }
    bool getTimeout();
    bool queueisEmpty() const;
    bool frameSizeDumpQueued() const;
    bool getScriptRunningQueued() const;
    bool getAttributeQueued() const;
    bool getTxBufferQueued() const;
    bool getStateQueued() const;
    bool readProfileQueued() const;
    bool getMemoryStatsQueued() const;
    bool getSystemInfoQueued() const;
    bool getProtocolStatsQueued() const;
    bool readChannelsQueued() const;

public slots:

    void checkProtocolVerison(bool splitCommand);
    void forceV2Protocol();   // skip the V1/V2 detection probe (network links are always V2)
    void getMemoryStats();
    void getSystemInfo();
    void getProtocolStats();
    void readChannels();
    void writeChannel(const QString &name, const QByteArray &data);
    void getFirmwareVersion();
    void getJPEGPreferred();
    void frameSizeDump();
    void getArchString();
    void learnMTU();
    void scriptExec(const QByteArray &data);
    void scriptStop();
    void getScriptRunning();
    void templateSave(int x, int y, int w, int h, const QByteArray &path);
    void descriptorSave(int x, int y, int w, int h, const QByteArray &path);
    void getAttribute(int attr);
    void setAttribute(int attr, int value);
    void sysReset(bool enterBootloader = false);
    void fbEnable(bool enable);
    void setStreamSource(uint chipId);
    void jpegEnable(bool enabled);
    void getTxBuffer();
    void sensorId();
    void mainTerminalInput(const QByteArray &data);
    void timeInput();
    void getState();
    void readProfile();
    void setProfileMode(int mode);
    void setEventCounter(int event_num, int event_type);
    void profileReset();
    void bootloaderStart();
    void bootloaderReset();
    void flashErase(int sector);
    void flashWrite(const QByteArray &data);
    void bootloaderQuery();
    void bootloaderQSPIFErase(int sector);
    void bootloaderQSPIFWrite(const QByteArray &data);
    void bootloaderQSPIFLayout();
    void bootloaderQSPIFMemtest();
    void close();

public slots: // private

    void command();
    void commandResult(const OpenMVPluginSerialPortCommandResult &commandResult);
    void breakUpGetAttributeCommand(bool on) { m_breakUpGetAttributeCommand = on; }
    void breakUpSetAttributeCommand(bool on) { m_breakUpSetAttributeCommand = on; }
    void breakUpFBEnable(bool on) { m_breakUpFBEnable = on; }
    void breakUpJPEGEnable(bool on) { m_breakUpJPEGEnable = on; }
    void rgb565ByteReservedEnable(bool on) { m_rgb565ByteReversed = on; }
    void newPixformatEnable(bool on) { m_newPixformat = on; }
    void mainTerminalInputEnable(bool on) { m_mainTerminalInput = on; }
    void bootloaderHS(bool on) { m_bootloaderHS = on; }
    void bootloaderFastMode(bool on) { m_bootloaderFastMode = on; }
    void setHighSpeed(bool on) { m_hsOn = on; }
    void setGetStateVariableSize(bool on) { m_getStateVariableSize = on; }
    bool getProfileEnabled() const { return m_profileEnabled; }

signals:

    void protocolVersionDone();
    void memoryStats(const QVariantList &entries);
    void systemInfo(const QVariantMap &info);
    void protocolStats(const QVariantMap &host, const QVariantMap &device,
                       const QVariantList &channels);
    void channelsData(const QVariantList &channels);
    void writeChannelDone();
    void firmwareVersion(int major, int minor, int patch);
    void jpegPreferred(bool preferred);
    void frameBufferData(const QPixmap &data);
    void cameraFrameRate(double fps); // on-camera FPS from the v5.0.0 stream header
    void frameBufferFormat(uint format); // pixel format of the last received frame
    void frameBufferEmpty(bool ok);
    void archString(const QString &arch);
    void learnedMTU(bool ok);
    void scriptExecDone();
    void scriptStopDone();
    void scriptRunning(bool running);
    void templateSaveDone();
    void descriptorSaveDone();
    void attribute(int);
    void setAttrributeDone();
    void sysResetDone();
    void fbEnableDone();
    void setStreamSourceDone();
    void jpegEnableDone();
    void printData(const QByteArray &data);
    void printEmpty(bool ok);
    void sensorIdDone(QList<int> ids);
    void getStateDone();
    void readProfileDone(const QList<profile_record_t> &records);
    void setProfileModeDone();
    void setEventCounterDone();
    void profileResetDone();
    void gotBootloaderStart(bool ok, int version);
    void bootloaderResetDone(bool ok);
    void flashEraseDone(bool ok);
    void flashWriteDone(bool ok);
    void bootloaderQueryDone(int all_start, int start, int last);
    void bootloaderQSPIFEraseDone(bool ok);
    void bootloaderQSPIFWriteDone(bool ok);
    void bootloaderQSPIFLayoutDone(int start_block, int max_block, int block_size_in_bytes);
    void bootloaderQSPIFMemtestDone(bool ok);
    void queueEmpty();
    void closeResponse();

private:

    void doFrameSizeCpl(int w, int h, int bpp);
    void doTxBufCpl();
    QByteArray pasrsePrintData(const QByteArray &data);

    OpenMVPluginSerialPort *m_port;
    QQueue<OpenMVPluginSerialPortCommand> m_postedQueue;
    QQueue<int> m_completionQueue;
    int m_frameSizeW, m_frameSizeH, m_frameSizeBPP, m_mtu;
    int m_record_count, m_record_size, m_event_count;
    QByteArray m_pixelBuffer, m_lineBuffer;
    bool m_timeout;
    bool m_breakUpGetAttributeCommand;
    bool m_breakUpSetAttributeCommand;
    bool m_breakUpFBEnable;
    bool m_breakUpJPEGEnable;
    bool m_rgb565ByteReversed;
    bool m_newPixformat;
    bool m_mainTerminalInput;
    bool m_bootloaderHS;
    bool m_bootloaderFastMode;
    bool m_hsOn;
    bool m_getStateVariableSize;
    bool m_profileEnabled;
    bool m_hasPMU;
    QString m_archString;
    int m_firmwareMajor, m_firmwareMinor, m_firmwarePatch;
    uint m_sensorID;
    uint m_sentPackets;
    uint m_receivedPackets;
    uint m_receivedImages;

    // V2 protocol
    bool m_v2ProtocolEnabled;
};

} // namespace Internal
} // namespace OpenMV

#endif // OPENMVPLUGINIO_H
