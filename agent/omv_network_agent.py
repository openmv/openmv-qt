# OpenMV network debugging agent.
#
# SPDX-License-Identifier: MIT
# Copyright (c) 2025-2026 OpenMV, LLC.
#
# This is the body of the boot.py that OMVNetworkDebug::bootScript() writes to a camera. It runs at
# power-up, reads the config dict the generated boot.py defines above it (_WIFI_DEBUG_CONFIG),
# brings up WiFi or Ethernet, advertises the camera as "omv-<serial>.local" over mDNS, and carries
# the OpenMV debug protocol over one TCP connection on port 43985 -- the camera's side of
# OMVNetworkPort. The link is treated like a slow USB cable: every packet rides the same reliable,
# in-order byte stream.
#
# Scripts run in boot.py's own foreground loop via a dynamic "stdin" shadow channel, NOT through the
# firmware's stdin-exec path (which soft-resets the camera after every run -- over the network that
# would tear down the link and drop the host). boot.py never returns, so that reset path never runs,
# and Stop is delivered as an ordinary KeyboardInterrupt so the VM stays alive between runs.
#
# Memory: cameras with a very large GC heap (the N6 has 25 MB) stall for tens of milliseconds when a
# collection finally runs over a heap full of garbage. So the transport allocates all of its buffers
# once, up front, and moves data with slice stores into them (which allocate nothing); and the heap
# is collected little and often -- by a GC threshold and by the idle loop -- so no single collection
# has much to sweep.
#
# Needs firmware 6.0.0 or later (the protocol module's Python transports).
import json, network, socket, struct, time, machine, errno, micropython, select, sys, gc, io

try:
    import protocol
except ImportError:
    protocol = None

_cfg = json.loads(_WIFI_DEBUG_CONFIG)

_DEBUG_PORT = 0xABD1            # TCP port the IDE connects to (fixed; matches the IDE)
_MDNS_ADDR  = ("224.0.0.251", 5353)
_HOSTNAME   = ("omv-" + _cfg.get("serial", "000000000000"))[:32]

# Protocol wire header byte offsets: SYNC[2] SEQ[1] CHAN[1] FLAGS[1] OPCODE[1] LEN[2] HCRC[2].
_FLAG_EVENT = 0x20
_CH_STDOUT  = 2
_EVT_MS     = 50                # min interval between forwarded stdout events (see flush)

_RX_SIZE    = 8192              # host -> cam: commands and script uploads
_TX_SIZE    = 8192              # cam -> host: one packet (header + up to 4 KB payload + CRC)
_SEND_TIMEOUT_S = 3             # a send stuck this long means the IDE is gone

_GC_THRESHOLD = 256 * 1024      # collect after this much allocation, so each collection is small
_GC_IDLE_MS   = 1000            # and collect while idle at least this often

# stdin channel ioctl commands (mirror omv_channel_ioctl_stdin_t) -- the IDE's Run/Stop/Reset.
_STDIN_STOP  = 0x01
_STDIN_EXEC  = 0x02
_STDIN_RESET = 0x03


def _nic():
    if _cfg.get("interface") == "ethernet":
        # Not every cam has an Ethernet interface (e.g. the Alif build has no network.LAN). Fail
        # with a clear message instead of a raw AttributeError; the caller's guard keeps USB alive.
        if not hasattr(network, "LAN"):
            raise OSError("this camera has no Ethernet interface")
        return network.LAN()
    return network.WLAN(network.STA_IF)


def _join(nic):
    # Join the configured WiFi network (WiFi only -- Ethernet needs no join).
    wifi = _cfg.get("wifi", {})
    sec = wifi.get("security", "auto")
    # Map the config's security name to the driver's security constant. The CYW43 radios name
    # these network.WLAN.SEC_* while the WINC1500 names them network.WLAN.OPEN / WPA_PSK. "open"
    # MUST resolve to the open constant -- otherwise the WINC falls back to its WPA/WPA2 default
    # and can't join a passwordless network -- so try both names (and test "is None", since the
    # open constant can be 0). Any mode a radio doesn't define (WEP/WPA3 on the WINC) stays None
    # and lets connect() pick, rather than raising AttributeError and aborting boot.
    if sec == "auto":
        sec_const = None
    elif sec == "open":
        sec_const = getattr(network.WLAN, "SEC_OPEN", None)
        if sec_const is None:
            sec_const = getattr(network.WLAN, "OPEN", None)   # WINC1500 naming
    else:
        sec_const = getattr(network.WLAN, "SEC_" + sec.upper(), None)
    if sec_const is None:
        nic.connect(wifi.get("ssid", ""), wifi.get("password", ""))
    else:
        nic.connect(wifi.get("ssid", ""), wifi.get("password", ""), security=sec_const)


def _bring_up():
    # Hostname must be set before the interface comes up so mDNS/DHCP pick it up.
    try:
        network.hostname(_HOSTNAME)
    except Exception:
        pass

    nic = _nic()
    nic.active(True)

    if _cfg.get("interface") != "ethernet":
        # Keep the radio awake. In its power-saving mode it dozes between beacons, which makes a
        # TCP stream crawl -- measured on the N6: about 1.5 MB/s awake, next to nothing dozing.
        try:
            nic.config(pm=nic.PM_NONE)
        except Exception:
            pass
        _join(nic)

    ip = _cfg.get("ip", {})
    if ip.get("mode") == "static":
        nic.ifconfig((ip.get("address", "0.0.0.0"),
                      ip.get("netmask", "255.255.255.0"),
                      ip.get("gateway", "0.0.0.0"),
                      ip.get("dns", "0.0.0.0")))

    for _ in range(200):       # up to ~20s for association + DHCP
        try:
            if nic.isconnected() and nic.ifconfig()[0] != "0.0.0.0":
                break
        except Exception:
            pass
        time.sleep_ms(100)
    return nic


def _mdns_packet(name, ip):
    # Minimal mDNS response: one A record for <name>.local -> ip.
    pkt = struct.pack(">HHHHHH", 0, 0x8400, 0, 1, 0, 0)
    for label in (name, "local"):
        pkt += bytes([len(label)]) + label.encode()
    pkt += b"\x00"
    pkt += struct.pack(">HHIH", 1, 0x8001, 120, 4)   # type A, class IN (flush), ttl, rdlen
    pkt += bytes(int(o) for o in ip.split("."))
    return pkt


class _NetworkTransport:
    # Backs protocol channel 0 (PHYSICAL) with one accepted TCP connection. Every buffer is
    # allocated here, once: received bytes land in _rx with readinto(), outgoing packets are
    # gathered in _tx with slice stores, and the sockets are polled with ipoll(), which reuses its
    # result tuple -- so moving a frame allocates (almost) nothing and never wakes the GC.

    def __init__(self, port):
        self._lsock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            self._lsock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        except OSError:
            # Some offloaded stacks (the WINC1500) close a socket handed an option they don't
            # support -- start over without it.
            self._lsock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._lsock.bind(("0.0.0.0", port))
        self._lsock.listen(1)
        self._lsock.setblocking(False)
        self._poller = select.poll()            # readable: new connections and incoming bytes
        self._poller.register(self._lsock, select.POLLIN)
        self._wpoller = select.poll()           # writable: room in the send buffer again
        self._conn = None
        self._rx = bytearray(_RX_SIZE)
        self._rx_mv = memoryview(self._rx)
        self._rx_head = 0       # next byte the protocol engine reads
        self._rx_tail = 0       # end of the bytes received so far
        self._tx = bytearray(_TX_SIZE)
        self._tx_len = 0
        self._stdout_evt_ms = 0
        self._on_data_cb = self._on_data        # bound once (binding allocates)

    def _drop(self):
        if self._conn is not None:
            try:
                self._poller.unregister(self._conn)
                self._wpoller.unregister(self._conn)
            except Exception:
                pass
            try:
                self._conn.close()
            except Exception:
                pass
        self._conn = None
        # Keep the received bytes: the IDE sends SYS_RESET and closes at once, so the command and
        # the close arrive together -- dropping _rx here would lose the reset.
        self._tx_len = 0

    def _accept(self):
        try:
            conn, addr = self._lsock.accept()
        except OSError:
            return
        # A new connection replaces the old one: an IDE that vanished without closing (sleep,
        # cable pulled, crash) must not lock the camera out until a send to it times out.
        self._drop()
        self._rx_head = self._rx_tail = 0
        # Non-blocking: readinto() would otherwise wait to fill the whole buffer.
        conn.setblocking(False)
        try:
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except Exception:
            pass
        self._conn = conn
        self._poller.register(conn, select.POLLIN)
        self._wpoller.register(conn, select.POLLOUT)
        try:
            # lwIP calls this (from the scheduler) as soon as data arrives, so a command is answered
            # at once rather than at the protocol's next timed poll -- each command saves up to a
            # poll period, and the IDE sends several per frame. Stacks without it just keep polling.
            conn.setsockopt(socket.SOL_SOCKET, 20, self._on_data_cb)
        except Exception:
            pass

    def _on_data(self, _sock):
        try:
            protocol.poll()
        except Exception:
            pass

    def _service(self):
        # Take a new connection and pull in whatever the IDE has sent, without blocking. Note what
        # is ready first, then act: accepting or dropping changes the poller being iterated.
        accept = False
        ready = 0
        for sock, events in self._poller.ipoll(0):
            if sock is self._lsock:
                accept = True
            elif sock is self._conn:
                ready = events
        if ready:
            self._receive()             # also takes a last command (SYS_RESET) sent before a close
            if ready & (select.POLLHUP | select.POLLERR):
                self._drop()
        if accept:
            self._accept()

    def _receive(self):
        if self._conn is None:
            return
        if self._rx_head == self._rx_tail:
            self._rx_head = self._rx_tail = 0
        if self._rx_tail == _RX_SIZE:
            return                      # full -- TCP holds the rest until the engine catches up
        try:
            n = self._conn.readinto(self._rx_mv[self._rx_tail:])
        except OSError:
            self._drop()
            return
        if n is None:
            return                      # nothing after all
        if n == 0:
            self._drop()                # the IDE closed the connection
            return
        self._rx_tail += n

    # is_active() also takes new connections: the protocol engine polls the transport only while
    # it reports active, so the first connection has to be accepted here.
    def is_active(self):
        self._service()
        # Stay active while received bytes remain, so a command that arrived just before a
        # disconnect (SYS_RESET) is still processed.
        return self._conn is not None or self._rx_head != self._rx_tail

    def size(self):
        if self._rx_head == self._rx_tail and self._conn is not None:
            self._service()
        return self._rx_tail - self._rx_head

    def read(self, offset, size):
        start = self._rx_head
        self._rx_head = min(start + size, self._rx_tail)
        return self._rx_mv[start:self._rx_head]

    def write(self, offset, data):
        # The engine writes each packet as header, payload and CRC, then flush()es once. Gather
        # them so a packet leaves in one send.
        n = len(data)
        if self._tx_len + n > _TX_SIZE:
            if self._send_all(self._tx, self._tx_len) < 0:
                return -1
            self._tx_len = 0
            if n > _TX_SIZE:
                return self._send_all(data, n)
        self._tx[self._tx_len:self._tx_len + n] = data
        self._tx_len += n
        return n

    def flush(self):
        n = self._tx_len
        if not n:
            return 0
        self._tx_len = 0
        tx = self._tx
        # Forward at most one stdout event per _EVT_MS: a script printing faster than its buffer
        # drains re-arms the event on every overflow, hundreds a second, queued ahead of the IDE's
        # commands. The IDE polls stdout anyway, so the event is only a hint. (Frame events are
        # forwarded as they come: the IDE waits for them before reading a frame, so delaying one
        # costs frame rate.)
        if (tx[4] & _FLAG_EVENT) and tx[3] == _CH_STDOUT:
            now = time.ticks_ms()
            if time.ticks_diff(now, self._stdout_evt_ms) < _EVT_MS:
                return 0
            self._stdout_evt_ms = now
        return 0 if self._send_all(tx, n) >= 0 else -1

    def _send_all(self, buf, n):
        # Send buf[0:n], waiting for room in the send buffer as needed -- like a slow USB cable.
        # write(buf, offset, length) sends part of buf without slicing it; on a non-blocking socket
        # it returns None when the send buffer is full. Only a send stuck for _SEND_TIMEOUT_S, or a
        # socket error, ends the connection (the IDE reconnects).
        if self._conn is None:
            return n                    # no IDE connected -- nothing to deliver to
        off = 0
        deadline = time.ticks_add(time.ticks_ms(), _SEND_TIMEOUT_S * 1000)
        while off < n:
            try:
                w = self._conn.write(buf, off, n - off)
            except OSError:
                self._drop()
                return -1
            if w:
                off += w
                continue
            if time.ticks_diff(deadline, time.ticks_ms()) <= 0:
                self._drop()
                return -1
            for _ in self._wpoller.ipoll(10):
                pass                    # wait (up to 10 ms) for the send buffer to drain
        return n


class _ScriptChannel:
    # A dynamically-registered shadow of the built-in C "stdin" channel. The IDE resolves the
    # Run/Stop channel by name and prefers this dynamic one, so scripts are driven through here and
    # never touch the C stdin channel's resetting exec path.
    def __init__(self):
        self._buf = bytearray()
        self._pending = None     # script text handed to the foreground loop
        self._running = False    # reported to the IDE as scriptState (poll bit + events)
        self.handle = None       # ProtocolChannel handle (set after register) for send_event()

    def write(self, offset, data):
        # Script uploads only (rare), so growing a buffer here is fine.
        if offset == 0:
            self._buf = bytearray()
        self._buf.extend(data)
        return len(data)

    def poll(self):
        return self._running

    def ioctl(self, cmd, length, arg):
        r = 0
        if cmd == _STDIN_EXEC:
            if not self._buf:
                r = -1
            else:
                self._pending = bytes(self._buf)  # the foreground loop picks this up and runs it
                if self._running:
                    # Run-while-running replaces the current script (matching the USB path): kill
                    # the running one; the loop then picks up _pending. Without this, the upload
                    # sat latent in _pending and surprise-ran after the NEXT Stop.
                    micropython.schedule(micropython.kbd_intr, None)
        elif cmd == _STDIN_STOP:
            self._pending = None   # a stop also cancels anything queued to run next
            if self._running:
                # Deliver a KeyboardInterrupt to the foreground script. schedule(kbd_intr, None) is
                # a special case in MicroPython: it queues a node that raises KeyboardInterrupt in
                # the script's own frame, where _run_one catches it. (A Python callback that
                # raised would only die in the scheduler.)
                micropython.schedule(micropython.kbd_intr, None)
        elif cmd == _STDIN_RESET:
            self._buf = bytearray()
        return r

    def _set_running(self, running):
        self._running = running
        if self.handle is not None:
            try:
                self.handle.send_event(1 if running else 0)   # drives the IDE's scriptState
            except Exception:
                pass


def _print_exception(e):
    # The traceback as the USB path prints it: without this file's own frames, which are of no use
    # to the user.
    buf = io.StringIO()
    sys.print_exception(e, buf)
    for line in buf.getvalue().split("\n"):
        if line and not line.startswith('  File "boot.py"'):
            print(line)


def _run_one(ch, script, name="<stdin>"):
    # Run one script to completion in the foreground. print()/tracebacks reach the IDE via the C
    # stdout channel and frames via the stream channel -- both serviced by the background protocol
    # poll, which keeps running between this script's bytecodes. IDE scripts are named <stdin>, as
    # over USB, which is how the IDE knows a traceback points into its editor.
    ch._set_running(True)
    try:
        # Fresh namespace each run so globals don't leak between runs (hardware state persists).
        exec(compile(script, name, "exec"), {"__name__": "__main__"})
    except BaseException as e:      # Stop (KeyboardInterrupt), errors, and sys.exit() alike
        _print_exception(e)
    finally:
        ch._set_running(False)
        gc.collect()


def _serve_scripts(ch):
    # Own the foreground forever. Returning would let the firmware main loop take over and soft-reset
    # the cam on the next run. main.py is run once here at power-up (the firmware would normally do
    # that) before serving IDE Run/Stop.
    try:
        with open("main.py") as f:
            main_py = f.read()
    except OSError:
        main_py = None
    if main_py:
        _run_one(ch, main_py, "main.py")

    last_gc = time.ticks_ms()
    while True:
        try:
            script = ch._pending
            if script is None:
                # Idle: the background poll services the IDE. Collect now and then while nothing
                # is running, so garbage never piles up into a long collection later.
                if time.ticks_diff(time.ticks_ms(), last_gc) >= _GC_IDLE_MS:
                    gc.collect()
                    last_gc = time.ticks_ms()
                time.sleep_ms(20)
                continue
            ch._pending = None
            _run_one(ch, script)
        except KeyboardInterrupt:
            # A Stop that landed between scripts (the script ended in the delivery window, or a
            # replace-EXEC's interrupt outlived its target). KeyboardInterrupt is a BaseException,
            # so without this it would unwind past boot.py's `except Exception` and kill the agent.
            pass


class _SafeIface:
    # Wraps the live WLAN/LAN so a debug script's own network setup can't tear down the link carrying
    # the session. Config calls are ignored; queries report the live state so setup code proceeds.
    def __init__(self, real):
        self._real = real

    def active(self, *a):
        return True

    def connect(self, *a, **k):
        pass

    def disconnect(self, *a):
        pass

    def isconnected(self, *a):
        return True

    def ifconfig(self, *a):
        return self._real.ifconfig()          # report the live config; ignore any set

    def config(self, *a, **k):
        if len(a) == 1 and not k:
            return self._real.config(a[0])     # allow reads like config("mac")
        return None                            # ignore sets (e.g. pm=PM_NONE)

    def __getattr__(self, name):
        return getattr(self._real, name)       # status(), scan(), PM_NONE, ... pass through


class _IfaceFactory:
    # Callable stand-in for network.WLAN / network.LAN that also exposes the class constants (SEC_*,
    # PM_NONE, ...) so scripts referencing e.g. network.WLAN.SEC_WPA_WPA2 keep working.
    def __init__(self, real_cls):
        self._cls = real_cls

    def __call__(self, *a, **k):
        return _SafeIface(self._cls(*a, **k))

    def __getattr__(self, name):
        return getattr(self._cls, name)


class _SafeNetwork:
    # Drop-in for the `network` module seen by user scripts: interface constructors return guarded
    # wrappers and hostname() ignores sets, while everything else (STA_IF, SEC_*, ...) passes through.
    def __init__(self, real):
        self._real = real
        if hasattr(real, "WLAN"):
            self.WLAN = _IfaceFactory(real.WLAN)
        if hasattr(real, "LAN"):
            self.LAN = _IfaceFactory(real.LAN)

    def hostname(self, *a):
        return self._real.hostname() if not a else None   # ignore sets (would move mDNS)

    def __getattr__(self, name):
        return getattr(self._real, name)


def _start_wifi_debug():
    if _cfg.get("interface") == "disabled":
        return   # WiFi debugging turned off -- leave the USB debug transport in place
    if protocol is None:
        return   # no protocol module on this build -> nothing to bridge

    nic = _bring_up()
    ip = nic.ifconfig()[0]

    # Allocate the transport's buffers before anything else churns the heap.
    transport = _NetworkTransport(_DEBUG_PORT)

    # Collect little and often (see the header): a collection after every _GC_THRESHOLD bytes of
    # allocation sweeps only that much garbage, where waiting for a 25 MB heap to fill would stall
    # the camera for a long time. This applies to the user's scripts too.
    try:
        gc.threshold(_GC_THRESHOLD)
    except Exception:
        pass

    # Re-initialize the protocol with a faster poll for the network link. Drops the USB transport
    # from channel 0 (replaced by our network transport below) and re-registers the
    # stdin/stdout/stream channels.
    protocol.init(crc=True, seq=True, ack=False, events=True, poll_ms=10)
    micropython.kbd_intr(-1)   # keep the C stdin EXEC/STOP ioctls from soft-resetting the cam

    protocol.register(name="network", backend=transport, flags=protocol.CHANNEL_FLAG_PHYSICAL)

    # Shadow "stdin": the IDE prefers this dynamically-registered channel over the built-in one, so
    # Run/Stop come here instead of the C stdin channel (whose exec path resets the cam). Scripts run
    # in our foreground loop (_serve_scripts) below.
    script_ch = _ScriptChannel()
    script_ch.handle = protocol.register(name="stdin", backend=script_ch,
                                         flags=protocol.CHANNEL_FLAG_WRITE)

    # Re-announce our A record periodically (well under the IDE's retire window) so a late-starting
    # IDE finds us and the entry stays fresh. 2s keeps the retire window short (fast removal of a
    # cam that left) while tolerating several lost multicasts on a weak link. Bind the source to our
    # interface IP so the multicast egresses the active network interface, not lwIP's default one.
    def _announcer(ip):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.bind((ip, 0))
        except OSError:
            pass
        return [sock, _mdns_packet(_HOSTNAME, ip)]

    ann = _announcer(ip)
    wifi = _cfg.get("interface") != "ethernet"
    down = [0]      # announce ticks the link has been down (0 = up)

    def _announce(_t):
        # Also watches the link: if the access point drops the camera, rejoin every ~10s, and once
        # back, announce the (possibly new, DHCP-assigned) address. While up this only checks
        # isconnected(), which allocates nothing.
        try:
            if not nic.isconnected():
                down[0] += 1
                if wifi and (down[0] % 5) == 1:
                    _join(nic)
                return
            if down[0]:
                new_ip = nic.ifconfig()[0]
                if new_ip == "0.0.0.0":
                    return                  # associated, but DHCP isn't done yet
                down[0] = 0
                ann[0].close()
                ann[:] = _announcer(new_ip)
            ann[0].sendto(ann[1], _MDNS_ADDR)
        except Exception:
            pass

    _announce(None)
    machine.Timer(-1, period=2000, callback=_announce)

    # Shield the debug link: a user script's own WiFi setup (active/connect/ifconfig/hostname) must
    # not reconfigure or tear down the interface the debug session rides on. Swap in a guarded
    # `network` so those calls no-op while queries report the live state; sockets are untouched. Our
    # agent keeps its real `network` (captured at import), so this only affects code that imports it
    # later -- i.e. user scripts.
    try:
        sys.modules["network"] = _SafeNetwork(network)
    except Exception:
        pass

    _serve_scripts(script_ch)   # owns the foreground forever -- never returns (see the function)


try:
    _start_wifi_debug()
except Exception as _e:
    # A setup failure must never brick the cam. Because the USB debug transport is only replaced on
    # success (after the link is up, just before returning), any error here leaves USB debugging
    # working -- so the IDE can still connect over the cable to fix the configuration.
    print("OpenMV WiFi debug: setup failed:", _e)
