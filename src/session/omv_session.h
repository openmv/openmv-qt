/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * OMVSession: an OpenMV Cam for a GUI program -- what the OpenMV IDE runs a camera with.
 *
 * Where OMVCamera (src/protocol) blocks, this never does. A command is a slot that returns at
 * once; its result is a signal, later. The port and the protocol live on a thread of their own
 * (OMVSerialThread), and this object, on your thread, queues what you ask for and hands the
 * results back. It also speaks the old (v1) protocol, for cameras with firmware from before v2,
 * behind the same slots and signals.
 *
 *     auto *thread = new OMVSerialThread(settings);   // settings: QJsonDocument(), or the IDE's
 *     auto *camera = new OMVSession(thread);
 *     connect(thread, &OMVSerialThread::openResult, ...);       // "" on success, else the error
 *     emit thread->open("COM3");
 *     // once open:
 *     camera->checkProtocolVerison(false);                      // -> protocolVersionDone()
 *     camera->getFirmwareVersion();                             // -> firmwareVersion(); on v2,
 *                                                               //    this is what connects
 *     camera->scriptExec("print('hello')\n");                   // -> scriptExecDone()
 *     camera->getTxBuffer();                                    // -> printData(), printEmpty()
 *
 * Order. Commands run one at a time, in the order asked. You don't have to wait for one result
 * before asking for the next; queueEmpty() says when everything asked for is done.
 *
 * Polling. Nothing arrives unasked. To follow a running script, ask on a timer: getTxBuffer() for
 * what it printed, frameSizeDump() for a frame, getScriptRunning() for whether it is still going
 * (or getState() for all three at once, on firmware that has it). Before each, check its
 * ...Queued() function, so that requests don't pile up behind a slow link.
 *
 * Failure. A command that gets no answer still gives its signal, with a default value, and sets
 * a flag that getTimeout() returns (and clears). Check it on the same timer: once it is set the
 * port has been let go of, and the thing to do is close() and start again.
 *
 * QPixmap. Frames arrive as QPixmap, so the program needs a QGuiApplication (or QApplication),
 * not a QCoreApplication.
 *
 * Example: examples/omvsession.
 */

#ifndef OMV_SESSION_H
#define OMV_SESSION_H

#include <QtCore>
#include <QtGui>

#include "omv_serial_thread.h"

#include "omv_pixformat.h"

namespace omv {
namespace session {

class OMVSession : public QObject
{
    Q_OBJECT

public:

    // The session doesn't own the thread; delete the session first.
    explicit OMVSession(OMVSerialThread *port, QObject *parent = Q_NULLPTR);
    // Which protocol the camera speaks, once protocolVersionDone() has been emitted.
    bool v2ProtocolEnabled() const { return m_v2ProtocolEnabled; }
    // Whether a command has gone unanswered since this was last called.
    bool getTimeout();
    // Nothing is waiting for an answer.
    bool queueisEmpty() const;
    // Whether each command is still waiting for its answer: don't ask again while it is.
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

    // ---- connecting --------------------------------------------------------------------------
    //
    // After OMVSerialThread::openResult(""): find out which protocol the camera speaks, then ask
    // for its firmware version -- on v2 that is what connects to it, and every other command
    // fails until it has.

    // -> protocolVersionDone(). splitCommand sends the probe in two parts, for the oldest
    // firmware.
    void checkProtocolVerison(bool splitCommand);
    void forceV2Protocol();   // skip the V1/V2 detection probe (network links are always V2)
    void getFirmwareVersion();          // -> firmwareVersion()
    void getArchString();               // -> archString(): the board's name and ID
    void sensorId();                    // -> sensorIdDone()
    void getJPEGPreferred();            // -> jpegPreferred(): whether to ask for JPEG frames
    void learnMTU();                    // -> learnedMTU(). No firmware implements it; don't call
    // Let go of the camera and the port. -> closeResponse()
    void close();

    // ---- scripts -----------------------------------------------------------------------------

    void scriptExec(const QByteArray &data);    // run a script -> scriptExecDone()
    void scriptStop();                          // -> scriptStopDone()
    void getScriptRunning();                    // -> scriptRunning()
    // What the script printed. -> printData() for each piece of text (whole lines; a line with
    // no end yet is held until the next call), then printEmpty().
    void getTxBuffer();
    // Text for a script reading the terminal (only after mainTerminalInputEnable(true)).
    void mainTerminalInput(const QByteArray &data);
    void timeInput();                           // set the camera's clock from this computer's
    // Restart the camera, or restart it into its bootloader. -> sysResetDone()
    void sysReset(bool enterBootloader = false);

    // ---- frames ------------------------------------------------------------------------------

    void fbEnable(bool enable);                 // turn the frame stream on or off -> fbEnableDone()
    void jpegEnable(bool enabled);              // v2: JPEG (true) or raw pixels -> jpegEnableDone()
    void setStreamSource(uint chipId);          // v2: which sensor to stream -> setStreamSourceDone()
    // Read the waiting frame. -> frameBufferData() if there was one, then frameBufferEmpty().
    void frameSizeDump();
    // Script state, printed text and a frame in one request (firmware 4.5.6 and later).
    // -> scriptRunning(), printData()/printEmpty(), frameBufferData()/frameBufferEmpty(),
    // then getStateDone().
    void getState();

    // ---- the camera's state ------------------------------------------------------------------

    void getMemoryStats();              // v2 -> memoryStats()
    void getSystemInfo();               // -> systemInfo()
    void getProtocolStats();            // -> protocolStats()
    // The channels a script publishes (v2). -> channelsData(), writeChannelDone()
    void readChannels();
    void writeChannel(const QString &name, const QByteArray &data);
    // Sensor settings on v1 firmware (ATTR_* in omv_v1_constants.h). -> attribute(),
    // setAttrributeDone()
    void getAttribute(int attr);
    void setAttribute(int attr, int value);
    // Save what the camera sees in a rectangle of the frame as a template image or as keypoints,
    // to a path on the camera (v1 firmware). -> templateSaveDone(), descriptorSaveDone()
    void templateSave(int x, int y, int w, int h, const QByteArray &path);
    void descriptorSave(int x, int y, int w, int h, const QByteArray &path);

    // ---- the profiler (firmware built with it) -----------------------------------------------

    void readProfile();                                 // -> readProfileDone()
    void setProfileMode(int mode);                      // -> setProfileModeDone()
    void setEventCounter(int event_num, int event_type); // -> setEventCounterDone()
    void profileReset();                                // -> profileResetDone()

    // ---- the old serial bootloader (v1), for firmware updates --------------------------------
    //
    // Once OMVSerialThread::bootloaderStart() has found the bootloader's port. Each gives its
    // ...Done() signal.

    void bootloaderStart();
    void bootloaderReset();
    void flashErase(int sector);
    void flashWrite(const QByteArray &data);
    void bootloaderQuery();
    void bootloaderQSPIFErase(int sector);
    void bootloaderQSPIFWrite(const QByteArray &data);
    void bootloaderQSPIFLayout();
    void bootloaderQSPIFMemtest();

public slots: // private

    // What the session needs to be told about the camera's firmware, which the caller works out
    // from its version (the OpenMV IDE's connect() is the reference): which older forms of the v1
    // commands to use, how its frames and state replies are laid out, and its USB speed.

    void command();
    void commandResult(const OMVV1CommandResult &commandResult);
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

    // Each command's result. A command that failed still gives its signal, with a default value;
    // see getTimeout().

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
    void frameBufferEmpty(bool ok); // a frame read ended: ok is false if there was a frame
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
    void printEmpty(bool ok); // a text read ended: ok is false if there was text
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
    void queueEmpty(); // every command asked for has been answered
    void closeResponse();

private:

    void connectV2Results();
    void commandSucceeded(const OMVV1CommandResult &commandResult);
    void commandTimedOut();

    // The reply to each command, by its completion code.
    void doCheckProtocolVersionCpl(QByteArray &data);
    void doCheckProtocolVersionCplSplit(QByteArray &data);
    void doUsbdbgFwVersionCpl(QByteArray &data);
    void doUsbdbgFrameSizeCpl(QByteArray &data);
    void doUsbdbgFrameDumpCpl(QByteArray &data);
    void doUsbdbgFrameDumpUnlockCpl();
    void doUsbdbgArchStrCpl(QByteArray &data);
    void doUsbdbgLearnMtuCpl(QByteArray &data);
    void doUsbdbgScriptExecCpl0();
    void doUsbdbgScriptExecCpl1();
    void doUsbdbgScriptStopCpl();
    void doUsbdbgScriptRunningCpl(QByteArray &data);
    void doUsbdbgTemplateSaveCpl0();
    void doUsbdbgTemplateSaveCpl1();
    void doUsbdbgDescriptorSaveCpl0();
    void doUsbdbgDescriptorSaveCpl1();
    void doUsbdbgAttrReadCpl(QByteArray &data);
    void doUsbdbgAttrReadCpl0();
    void doUsbdbgAttrReadCpl1(QByteArray &data);
    void doUsbdbgAttrWriteCpl0();
    void doUsbdbgAttrWriteCpl1();
    void doUsbdbgAttrWriteCpl();
    void doUsbdbgSysResetCpl();
    void doUsbdbgFbEnableCpl();
    void doUsbdbgFbEnableCpl0();
    void doUsbdbgFbEnableCpl1();
    void doUsbdbgJpegEnableCpl();
    void doUsbdbgJpegEnableCpl0();
    void doUsbdbgJpegEnableCpl1();
    void doUsbdbgTxBufLenCpl(QByteArray &data);
    void doUsbdbgTxBufCpl(QByteArray &data);
    void doUsbdbgSensorIdCpl(QByteArray &data);
    void doUsbdbgTxInputCpl0();
    void doUsbdbgTxInputCpl1();
    void doUsbdbgTimeInputCpl0();
    void doUsbdbgTimeInputCpl1();
    void doUsbdbgGetStateCpl(QByteArray &data);
    void doUsbdbgProfileSizeCpl(QByteArray &data);
    void doUsbdbgProfileDumpCpl(QByteArray &data);
    void doUsbdbgSetProfileMode0Cpl();
    void doUsbdbgSetProfileMode1Cpl();
    void doUsbdbgSetEvtCntr0Cpl();
    void doUsbdbgSetEvtCntr1Cpl();
    void doUsbdbgProfileResetCpl();
    void doBootldrStartCpl(QByteArray &data);
    void doBootldrResetCpl();
    void doBootldrEraseCpl();
    void doBootldrWriteCpl();
    void doBootldrQueryCpl(QByteArray &data);
    void doBootldrQspifEraseCpl();
    void doBootldrQspifWriteCpl();
    void doBootldrQspifLayoutCpl(QByteArray &data);
    void doBootldrQspifMemtestCpl(QByteArray &data);
    void doCloseCpl();

    void doFrameSizeCpl(int w, int h, int bpp);
    void doTxBufCpl();
    QByteArray pasrsePrintData(const QByteArray &data);

    OMVSerialThread *m_port;
    QQueue<OMVV1Command> m_postedQueue;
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

} // namespace session
} // namespace omv

#endif // OMV_SESSION_H
