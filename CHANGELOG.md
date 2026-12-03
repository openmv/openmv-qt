# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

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

[1.0.0]: https://github.com/openmv/openmv-qt/releases/tag/v1.0.0
