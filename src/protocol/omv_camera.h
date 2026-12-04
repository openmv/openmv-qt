/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2025-2026 OpenMV, LLC.
 *
 * OMVCamera: an OpenMV Cam with firmware 5.0.0 or later, over the OpenMV protocol (v2). (Older
 * firmware speaks the v1 protocol, which OMVSession in src/session handles.)
 *
 * Give it an open OMVPort (omv_port.h) and call connect(). After that every call is a blocking
 * request to the camera: run a script, read what it prints, read frames, read and write channels.
 *
 *     OMVPort *port = OMVPortFactory::createPort("COM3");
 *     port->open(QIODevice::ReadWrite);
 *     OMVCamera cam(port, true, true, !port->reliableTransport(), true,
 *                   port->readTimeoutMs() / 1000.0, 3, port->maxPayload());
 *     cam.connect();
 *     cam.exec("print('hello')");
 *     QString out = cam.readStdout();
 *
 * Errors. Calls throw: OMVPTimeoutException when the camera stops answering (treat the connection
 * as gone), and OMVPException for anything else the camera refuses or sends malformed. A lost or
 * damaged packet is not an error: the call resynchronizes with the camera and tries again by
 * itself. Wrap what you do with a camera in one try block, as the examples do.
 *
 * Threads. An OMVCamera belongs to one thread: the one its port lives on. Nothing here is
 * thread-safe, and every call blocks for up to the timeout. In a GUI program put the port and the
 * camera on a worker thread -- or use OMVSession (src/session), which does that for you.
 *
 * Polling. The camera sends nothing unless asked, apart from events. A program that shows what a
 * script is doing calls readStdout(), frameReady() and readFrame() in a loop, a millisecond or so
 * apart, as examples/omvstream does. When idle, call pollEvents() instead so events aren't missed.
 *
 * Examples: examples/omvrun (run a script) and examples/omvstream (frames).
 */

#pragma once

#include <functional>

#include <QtCore/QByteArray>
#include <QtCore/QPointer>
#include <QtCore/QHash>
#include <QtCore/QVariantMap>
#include <QtCore/QString>
#include <QtGui/QImage>

#include "omv_exceptions.h"
#include "omv_transport.h"

namespace omv {

// A frame read from the camera's stream (frame buffer) channel.
struct OMVFrame {
    int      width  = 0;
    int      height = 0;
    uint32_t format = 0;  // the PIXFORMAT_* (omv_image.h) the camera sent it in
    uint32_t depth  = 0;  // the depth field of the stream header, as the camera sent it
    QImage   image;   // decoded frame (a QImage, so frames can be read off the GUI thread)
    int      raw_size = 0; // bytes on the wire, before decoding
    float    fps     = 0.0f; // on-camera FPS from the stream header (v5.0.0+)
    bool     has_fps = false; // header carried the fps field (offset >= 24)
};

class OMVCamera
{
public:
    // The port must already be open, and must outlive the camera (or be deleted first: the camera
    // notices). The rest is what to ask the camera for when connecting; it may grant less.
    //
    //   crc, seq     checksum and number every packet. Leave on.
    //   ack          have every packet acknowledged, and resend what isn't. For links that lose
    //                data; pass !port->reliableTransport(). Costs throughput on links that don't.
    //   events       let the camera say unasked that a frame is ready or a script ended, which
    //                saves polling for it. Pass port->fullDuplexTransport() if in doubt.
    //   timeout      seconds to wait for each answer. Pass port->readTimeoutMs() / 1000.0.
    //   max_retry    resends before a call gives up.
    //   max_payload  largest packet payload, in bytes. Pass port->maxPayload().
    //   drop_rate    for testing: the fraction of packets to lose on purpose.
    OMVCamera(OMVPort *serial_,
              bool crc          = true,
              bool seq          = true,
              bool ack          = true,
              bool events       = true,
              double timeout    = 1.0,
              int max_retry     = 3,
              int max_payload   = 4096,
              double drop_rate  = 0.0);

    ~OMVCamera();

    // ---- connecting ----------------------------------------------------------------------------

    // Synchronize with the camera, agree on capabilities, and read its channel list and system
    // info. Throws if the camera doesn't answer within the connect timeout; the camera is then
    // disconnected and connect() can be called again.
    void connect();
    // How long connect() keeps trying before it gives up (default 10 s).
    void setConnectTimeout(int ms) { m_connectTimeoutMs = ms; }
    // Let go of the camera, once what was written has left the port. A script keeps running.
    void disconnect();

    // Connected, and the port is still open.
    bool isConnected() const;

    // Take in whatever the camera has sent unasked (events). Call it regularly while making no
    // other calls; every other call does this as part of waiting for its answer.
    void pollEvents();

    // ---- what the camera is --------------------------------------------------------------------

    // The system info read by connect(), without asking again. Keys:
    //   firmware_version, protocol_version, bootloader_version   lists of three numbers
    //   cpu_id, device_id (three numbers), sensor_chip_id (up to three, 0 for none)
    //   usb_vid, usb_pid, usb_highspeed
    //   flash_size_kb, ram_size_kb, framebuffer_size_kb, stream_buffer_size_kb
    //   gpu_present, npu_present, isp_present, venc_present, jpeg_present, dram_present,
    //   crc_present, pmu_present, pmu_eventcnt, wifi_present, bt_present, sd_present,
    //   eth_present, multicore_present
    const QVariantMap &cachedSystemInfo() const { return sysinfo; }
    // The same, read from the camera again.
    QVariantMap systemInfo();    // SYS_INFO
    // The system info as text, a line per item; printSystemInfo() sends it to the debug log.
    QString systemInfoString();
    void printSystemInfo();

    // Memory use: one map for the GC heap, then one per memory pool, with mem_type ("gc" or
    // "uma"), flags, total, used, free, persist and peak, in bytes. Empty on firmware whose
    // protocol is older than 1.0.2.
    QVariantList memoryStats();  // SYS_MEMORY (protocol >= 1.0.2)

    // Packet counts, for judging a link: sent, received, checksum (errors), sequence (errors).
    // hostStats() is this end's and asks nothing; deviceStats() is the camera's, which adds
    // retransmit, transport, sent_events and max_ack_queue_depth.
    QVariantMap hostStats() const;
    QVariantMap deviceStats();   // PROTO_STATS
    // How many events each channel has sent since connect(): maps of id, name and events.
    QVariantList channelEventCounts() const; // per-channel event totals (id order)

    // ---- scripts -------------------------------------------------------------------------------

    // Run a script, in place of any that is running. Returns once the camera has it, not when it
    // ends; what it prints comes back through readStdout().
    void exec(const QString &script);
    // Stop the running script.
    void stop();
    // Whether a script is running. With events on, the answer is what the camera last said, and
    // the camera is only asked again once a second; alwaysPoll asks it now.
    bool scriptRunning(bool alwaysPoll = false);
    // What the script has printed since the last call (empty if nothing). Call it often: the
    // camera only holds so much.
    QString readStdout();

    // Restart the camera. It drops off USB; the connection is gone afterwards.
    void reset();
    // Restart the camera into its bootloader, for a firmware update.
    void boot();

    // ---- frames --------------------------------------------------------------------------------

    // Turn the frame stream on or off. With raw off the camera sends each frame as a JPEG, which
    // is what you want on anything but a fast link. With raw on it sends pixels as they are,
    // scaled to fit `res` (leave it invalid for the camera's choice); a frame too big for the
    // camera's stream buffer still comes as a JPEG, and readFrame() then drops it and asks for a
    // size that fits.
    void streaming(bool enable, bool raw = false, const QSize &res = QSize());
    // On a camera with more than one sensor, the one to stream, by its chip ID (see
    // sensor_chip_id). Ignored by firmware whose protocol is older than 1.0.1.
    void setStreamSource(uint32_t chip_id); // STREAM_SOURCE ioctl (protocol >= 1.0.1)
    // Whether a new frame is waiting. With events on, the answer is what the camera last said and
    // the camera is asked at most once a second; checkEvent only ever reports the event.
    bool frameReady(bool checkEvent = false);
    // Read the waiting frame. False when there is none, when it couldn't be decoded, or when it
    // was lost on the way -- a frame is never worth an exception; the next one is coming.
    bool readFrame(OMVFrame &outFrame);
    // frameReady() and scriptRunning() in one request.
    QPair<bool, bool> frameReadyAndScriptRunning();

    // What streaming() was last called with (and, for the resolution, what readFrame() has since
    // settled on).
    bool streamingEnabledState() const { return streamingEnabled; }
    bool rawStreamingState() const { return rawStreaming; }
    QSize streamingResolution() const { return streamingRes; }

    // ---- channels ------------------------------------------------------------------------------
    //
    // Everything above goes over channels the firmware provides ("stdin", "stdout", "stream",
    // "profile"). A script can publish its own (the `protocol` module on the camera), and these
    // read and write them by name. A name the camera doesn't have reads as empty and writes as
    // false; it is not an error.

    bool hasChannel(const QString &channel) const;
    // Bytes waiting to be read.
    qsizetype channelSize(const QString &channel);
    // Read `size` bytes, or with -1 all that are waiting.
    QByteArray channelRead(const QString &channel, qsizetype size = -1);
    bool channelWrite(const QString &channel, const QByteArray &data);
    // Read every channel a script has published, in one go: maps of name, flags and data (as the
    // script wrote it, usually CBOR).
    QVariantList readDynamicChannels(); // every script-published channel's raw CBOR
    // Which channels have something to read, by name.
    QVariantMap readStatus();

    // ---- the profiler (firmware built with it) -------------------------------------------------

    // One map per profiled function: address, caller, call_count, min_ticks, max_ticks,
    // total_ticks, total_cycles, and events (one count per event counter; see pmu_eventcnt).
    // Empty when there is no profiler, nothing to report, or the read was lost.
    QVariantList readProfile();
    void profilerReset();
    // Exclusive: a function's time leaves out the functions it calls. Inclusive: it counts them.
    void profilerMode(bool exclusive);
    // Which hardware event counter `counter_num` counts.
    void profilerEventType(uint32_t counter_num, uint32_t event_id);

    // ---- for the library's own use -------------------------------------------------------------

    // Agree on capabilities with the camera again. connect() does this; so does any call that
    // finds the camera has restarted.
    void updateCapabilities();

private:
    struct ChannelInfo {
        QString name;
        uint8_t flags = 0;
    };

    // Configuration / capabilities
    bool     caps_crc;
    bool     caps_seq;
    bool     caps_ack;
    bool     caps_events;
    uint16_t caps_max_payload;

    // Connection / protocol state
    QPointer<OMVPort> serial;
    double       timeoutSec;
    int          maxRetry;
    double       dropRate;

    // Protocol components
    QMap<QString, uint8_t> channelsByName;
    QMap<uint8_t, ChannelInfo> channelsById;
    QMap<uint8_t, quint32> eventCounts; // per-channel event totals this session
    int          pendingChannelEvents;
    QVariantMap  sysinfo;
    OMVTransport *transport;
    bool         resyncPending;
    int          resyncDepth;
    bool         frameEvent;
    bool         scriptState;
    bool         streamingEnabled;
    bool         rawStreaming;
    QSize        streamingRes;
    int stream_buffer_size_kb;
    QVariantList fw_v;
    QVariantList proto_v;
    QVariantList boot_v;
    QElapsedTimer lastFrameReady;
    QElapsedTimer lastScriptRunning;
    QElapsedTimer lastframeReadyAndScriptRunning;

private:
    // Overall wall-clock bound for connect(): the handshake churns under heavy loss (each step can
    // resync, and steps retry), so cap the whole thing. Active only during connect().
    QElapsedTimer m_connectDeadline;
    bool m_connectDeadlineActive = false;
    int m_connectTimeoutMs = 10000;
    void checkConnectDeadline(); // throws OMVPTimeoutException once the connect budget is spent

    // Helper: retry-on-resync (decorator equivalent)
    // Runs f; if it ends in a resync (OMVPResyncException), runs it once more.
    void retryIfFailedVoid(const std::function<void()> &f);

    template <typename F>
    auto retryIfFailed(F f) -> decltype(f())
    {
        decltype(f()) result{};
        retryIfFailedVoid([&result, &f]() { result = f(); });
        return result;
    }

    void handleEvent(uint8_t channel_id, uint16_t event);
    void resync(bool grace_timeout = true);

    // Bodies of readFrame()/readProfile(); the public wrappers absorb a second consecutive
    // lost read (OMVPResyncException) because bulk reads are best-effort.
    bool readFrameInner(OMVFrame &outFrame);
    QVariantList readProfileInner();

    QByteArray sendCmdWaitResp(uint8_t opcode,
                               uint8_t channel = 0,
                               const QByteArray &data = QByteArray());

    bool channelLock(uint8_t channel_id);
    bool channelUnlock(uint8_t channel_id);
    uint32_t channelSizeRaw(uint8_t channel_id);
    QVector<uint32_t> channelShape(uint8_t channel_id);
    QByteArray channelReadRaw(uint8_t channel_id, uint32_t offset, uint32_t length);
    void channelWriteRaw(uint8_t channel_id, const QByteArray &data, uint32_t offset = 0);
    QByteArray channelIoctl(uint8_t channel_id, uint32_t cmd,
                            const char *fmt = nullptr,
                            const QList<uint32_t> &args = QList<uint32_t>());

    QMap<uint8_t, ChannelInfo> channelList();
    void updateChannels();

    // Helpers: get channel id/name
    uint8_t getChannelId(const QString &name);

    QSize bestFitAspect(qint64 maxBytes, int bpp, QSize ratio);
};

} // namespace omv
