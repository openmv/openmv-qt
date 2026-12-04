# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [1.1.0] - 2026-12-03

### Added

- `OpenMVQt::session` (`src/session`): a second library, the OpenMV IDE's own camera layer. It
  puts the port on a thread of its own behind a non-blocking API (`OMVSession`: commands in as
  slots, results out as signals), and also speaks the v1 protocol of cameras with firmware before
  5.0.0. Moved from the IDE as it was and renamed (`OMVSession`, `OMVSerialThread`,
  `OMVSerialPortInfo`, in `omv::session`), with its sources split by what each part does, the v1
  protocol in `v1/`, and its long functions cut into named steps. No logic changes beyond the
  fixes below.
- Examples: `omvrun` (run a script and print its output: the place to start) and `omvview` (a
  window with the frame buffer and the script's output, on `OMVSession`). The README now leads
  with the examples, and `omv_camera.h` and `omv_session.h` say how to use what they declare.
- `fakecam` (built with the tests): a simulated camera on a local TCP port, for trying the
  examples with no camera. CTest runs each example against it.
- `OMVPortFactory::setCreator()`: have the factory make ports of your own -- another transport, or
  a test's.
- `OMVSerialPortInfo::availablePorts()` and `fromPortName()`, which the session finds ports with,
  and `setPortListSource()` and a constructor from plain values to put a list of your own in the
  system's place.
- Tests for the session layer: it runs, with its real thread and queue, against simulated v1 and
  v2 cameras (and a v1 bootloader) on a local TCP port, through ports that fail on request. They
  cover every line of it that can run; what can't (disabled commands, a retry loop compiled to one
  pass, macOS-only lines) is marked in the code with the reason. CI gates its line and function
  coverage at 95%, alongside the protocol library's gate.

### Fixed

- A failed command's resync could nest without limit when the camera answered the sync but
  refused or lost everything after it, until the stack ran out. The nesting, which is what retries
  a lost capabilities packet, now stops at the retry count.
- An `OMVCamera` destroyed while its port throws no longer passes the exception out of its
  destructor (which ends the program); it lets go of the transport and carries on.

In the session layer, against the code as it was in the OpenMV IDE:

- The wait after each v1 command (1 ms; 2 ms on macOS) applies again. Its override was read
  without the "not set" default the other overrides have, so with no setting the wait was 0.
- A v1 frame read in more than one piece (an MTU smaller than the frame) is put together; each
  piece used to discard the ones before it. No firmware implements `LEARN_MTU`, so this could not
  happen in the field.
- A board-table entry without `boardVidPid` is skipped when the session looks a camera up by its
  USB IDs. It was indexed past its end.
- It builds with MSVC: the v1 profiler record was packed with a GCC-only attribute.

### Changed

- The protocol library's sources moved to `src/protocol`. Include paths and the
  `OpenMVQt::openmv-qt` target are unchanged.

## [1.0.1] - 2026-12-03

### Fixed

Everything the camera sends is now treated as untrusted:

- A max payload below the protocol's minimum (52 bytes), from the camera or the caller, is
  refused. Writes were chunked by it, and a tiny one made them loop forever.
- The stream size is fitted to the camera's buffer size in a bounded search with 64-bit math. An
  absurd buffer size overflowed an `int`, and made the search take billions of steps.
- A frame header's width and height must be 0 to 32768 (`kMaxDimension`) before they reach any
  size arithmetic.
- Lock replies are checked without indexing past their end.

And:

- The stream size is picked by the frame's pixel format rather than by its name, and the JPEG
  decoder is asked once instead of twice.
- `memoryStats()` and `setStreamSource()` on a camera that isn't connected report "unsupported"
  instead of failing.

### Changed

- The tests cover every branch of the library as well as every line and function, and run with the
  library's logging both on and off. Codecov reports the CI's coverage numbers.

## [1.0.0] - 2026-12-03

### Added

- The OpenMV protocol (v2) host library, moved out of the OpenMV IDE: `OMVCamera`, the serial and
  network ports, the transport, frame decoding, CRCs and logging.
- A CMake package (`find_package(OpenMVQt)`, target `OpenMVQt::openmv-qt`).
- Unit tests against a simulated camera, with fault injection; coverage; CI on Linux, macOS and
  Windows.
- `examples/omvstream`, a frame-rate benchmark.
- Network debugging (`omv_netdebug.h`): the camera-side agent (`agent/omv_network_agent.py`), the
  boot.py that sets a camera up for WiFi or Ethernet debugging and reading it back
  (`OMVNetworkDebug`), and finding cameras by their mDNS announcements (`OMVNetworkDiscovery`).
  Moved out of the OpenMV IDE.
- `examples/omvnet`, which sets a camera up for network debugging and finds cameras.
- `OMVCamera::setConnectTimeout()`.
- `OMVTransport::set_max_message_size()`.

### Changed

- Frames decode to a `QImage` (`OMVFrame::image`) instead of a `QPixmap`, so they can be read off
  the GUI thread and without a `QGuiApplication`.
- The serial port flushes each write itself, so the library works without a running event loop.
- The serial port defaults to 921600 baud, the rate an OpenMV Cam's USB port answers at (Qt's
  default, 9600, got no answer).
- The network port carries the whole protocol over one TCP connection.

### Fixed

- Reconnecting with the same `OMVCamera` appended the firmware, protocol and bootloader versions to
  the cached ones instead of replacing them, which hid them from `systemInfoString()`.
- The packet log named `PROTO_VERSION` and `SYS_MEMORY` by number, and wrote unknown values as
  `0X..`.
- After a soft reboot the camera didn't announce (stopping a `main.py` after a cold boot), the
  session kept its negotiated settings while the camera went back to its defaults. On the N6 the
  first frame then timed out (3 s) into a resync. The "wrong sequence" reply that follows such a
  reboot now resyncs straight away.
- An ACK carried the host's expected sequence instead of the acknowledged packet's, so after a
  sequence gap the camera didn't recognize it.
- A response reassembled from fragments to a multiple of 64 KB read as a bare ACK (its size
  wrapped in the 16-bit length field), losing e.g. every raw 256x256 grayscale frame.
- A bare ACK came back from a command as the bytes `true` instead of an empty payload.

[1.1.0]: https://github.com/openmv/openmv-qt/releases/tag/v1.1.0
[1.0.1]: https://github.com/openmv/openmv-qt/releases/tag/v1.0.1
[1.0.0]: https://github.com/openmv/openmv-qt/releases/tag/v1.0.0
