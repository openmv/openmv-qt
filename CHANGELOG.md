# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- The OpenMV protocol (v2) host library, moved out of the OpenMV IDE: `OMVCamera`, the serial and
  network ports, the transport, frame decoding, CRCs and logging.
- A CMake package (`find_package(OpenMVQt)`, target `OpenMVQt::openmv-qt`).
- Unit tests against a simulated camera, with fault injection; coverage; CI on Linux, macOS and
  Windows.
- `examples/omvstream`, a frame-rate benchmark.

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
- The packet log named `PROTO_VERSION` and `SYS_MEMORY` by number.
