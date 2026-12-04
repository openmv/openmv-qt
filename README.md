[![CI](https://github.com/openmv/openmv-qt/actions/workflows/ci.yml/badge.svg)](https://github.com/openmv/openmv-qt/actions/workflows/ci.yml)
[![codecov](https://codecov.io/gh/openmv/openmv-qt/graph/badge.svg?token=IWJ70B916L)](https://codecov.io/gh/openmv/openmv-qt)
[![GitHub license](https://img.shields.io/github/license/openmv/openmv-qt?label=license%20%E2%9A%96)](https://github.com/openmv/openmv-qt/blob/main/LICENSE)
![GitHub release (latest SemVer)](https://img.shields.io/github/v/release/openmv/openmv-qt?sort=semver)
[![GitHub forks](https://img.shields.io/github/forks/openmv/openmv-qt?color=green)](https://github.com/openmv/openmv-qt/network)
[![GitHub stars](https://img.shields.io/github/stars/openmv/openmv-qt?color=yellow)](https://github.com/openmv/openmv-qt/stargazers)
[![GitHub issues](https://img.shields.io/github/issues/openmv/openmv-qt?color=orange)](https://github.com/openmv/openmv-qt/issues)

<img  width="480" src="https://raw.githubusercontent.com/openmv/openmv-media/master/logos/openmv-logo/logo.png">

# OpenMV Qt

A Qt library for talking to [OpenMV Cams](https://openmv.io): connect over USB, a serial port, WiFi
or Ethernet, run scripts, read their output, stream the frame buffer, and read and write the
channels a script publishes. It is the protocol layer of the
[OpenMV IDE](https://github.com/openmv/openmv-ide), packaged so other applications can use it.

It implements the host side of the OpenMV protocol (v2), the same protocol as the
[openmv Python package](https://pypi.org/project/openmv/).

- [Requirements](#requirements)
- [Building](#building)
- [Using it](#using-it)
- [Ports](#ports)
- [Network debugging](#network-debugging)
- [What's in the library](#whats-in-the-library)
- [Testing](#testing)
- [Contributing to the project](#contributing-to-the-project)
  + [Contribution guidelines](#contribution-guidelines)

## Requirements

- Qt 6.5 or later: Core, Gui (for `QImage`), Network and SerialPort.
- A C++17 compiler and CMake 3.21 or later.

## Building

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/<compiler>
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix /where/to/install
```

Built on its own, the tests and examples come along. Options:

| Option | Default | |
|---|---|---|
| `OPENMV_QT_BUILD_TESTS` | on when top-level | Build the unit tests |
| `OPENMV_QT_BUILD_EXAMPLES` | on when top-level | Build the examples |
| `OPENMV_QT_COVERAGE` | off | Instrument for coverage (GCC/Clang) |
| `OPENMV_QT_INSTALL` | on when top-level | Install headers, library and the CMake package |
| `BUILD_SHARED_LIBS` | off | Build a shared library |

### In your project

Installed:

```cmake
find_package(OpenMVQt REQUIRED)
target_link_libraries(myapp PRIVATE OpenMVQt::openmv-qt)
```

Or vendored, as a submodule (this is how the OpenMV IDE uses it):

```cmake
add_subdirectory(openmv-qt)
target_link_libraries(myapp PRIVATE OpenMVQt::openmv-qt)
```

## Using it

```cpp
#include <omv_camera.h>
#include <omv_port.h>

using namespace omv;

// A serial port name, or a network camera as name:address:port.
OMVPort *port = OMVPortFactory::createPort(QStringLiteral("/dev/ttyACM0"));
port->open(QIODevice::ReadWrite);
port->setDataTerminalReady(true);

// CRC and sequence numbers on; ACKs only where the link needs them.
OMVCamera cam(port, true, true, !port->reliableTransport(), true,
              port->readTimeoutMs() / 1000.0, 3, port->maxPayload());
cam.connect();
qInfo().noquote() << cam.systemInfoString();

cam.exec(QStringLiteral("import csi\n"
                        "c = csi.CSI()\n"
                        "c.reset()\n"
                        "while True:\n"
                        "    c.snapshot()\n"));
cam.streaming(true); // JPEG frames

for (;;) {
    QString text = cam.readStdout();         // the script's print() output
    OMVFrame frame;
    if (cam.frameReady() && cam.readFrame(frame)) {
        // frame.image is a QImage; frame.fps is the camera's own frame rate
    }
}
```

The calls block until the camera answers, so drive the camera from a worker thread in a GUI
application. Protocol errors are thrown as `OMVPException` and its subclasses; the library resyncs
the link and retries once on its own before giving up. [`examples/omvstream`](examples/omvstream)
is a complete program: it streams from a camera and reports the frame rate.

## Ports

| Port | Name | Notes |
|---|---|---|
| `OMVSerialPort` | `COM3`, `/dev/ttyACM0`, ... | USB (CDC) or a UART |
| `OMVNetworkPort` | `name:address:port` | One TCP connection, to a camera set up for [network debugging](#network-debugging). |

`OMVPortFactory::createPort()` picks the right one from the name. To carry the protocol over
something else, subclass `OMVPort`.

## Network debugging

An OpenMV Cam (firmware 6.0.0 or later) can be debugged over WiFi or Ethernet instead of USB. The
camera runs an agent from its `boot.py` that brings up the network, announces itself over mDNS as
`omv-<serial>.local`, and serves the debug protocol on TCP port 43985. The agent is
[`agent/omv_network_agent.py`](agent/omv_network_agent.py); `omv_netdebug.h` writes the `boot.py`
around it with the camera's network settings, so a program sets a camera up like this:

```cpp
#include <omv_netdebug.h>

OMVNetworkDebugConfig config;
config.interface = OMVNetworkDebugConfig::WiFi; // or Ethernet, or Disabled to go back to USB
config.serial = usbSerialNumber;                // names the camera omv-<serial>.local
config.ssid = QStringLiteral("My Network");
config.password = QStringLiteral("secret");

// Write it to boot.py on the camera's USB drive, then reset the camera.
QFile boot(drive + QStringLiteral("/boot.py"));
boot.open(QIODevice::WriteOnly);
boot.write(OMVNetworkDebug::bootScript(config, userCode).toUtf8());
```

`OMVNetworkDebug::parseBootScript()` reads a `boot.py` back: its settings, and any code the user
added below the agent, which `bootScript()` keeps. While network debugging is on, the camera's USB
debugging is off.

Then find the camera and connect to it like to any other port:

```cpp
OMVNetworkDiscovery discovery;
QObject::connect(&discovery, &OMVNetworkDiscovery::cameraAnnounced, [](const OMVNetworkCamera &camera) {
    OMVPort *port = OMVPortFactory::createPort(camera.portName()); // "omv-<serial>:<address>:43985"
    // ...
});
discovery.start();
```

[`examples/omvnet`](examples/omvnet) does both from the command line:

```sh
omvnet setup E: wifi "My Network" secret   # or: ethernet, disabled
omvnet find                                # omv-004732634236:192.168.1.20:43985
omvstream omv-004732634236:192.168.1.20:43985
```

## What's in the library

Two libraries. `OpenMVQt::openmv-qt` (`src/protocol`) is the protocol: blocking calls that do one
thing each, the same commands as the openmv Python package.

| | |
|---|---|
| `omv_camera.h` | `OMVCamera`: the camera API -- connect, scripts, stdout, frames, channels, profiler, system and memory info |
| `omv_port.h` | `OMVPort` and its serial and network implementations |
| `omv_transport.h` | `OMVTransport`: packet framing, CRCs, sequence numbers, fragments, ACKs and events |
| `omv_netdebug.h` | Network debugging: the camera's `boot.py` (`OMVNetworkDebug`) and finding cameras (`OMVNetworkDiscovery`) |
| `omv_image.h` | Frame decoding (binary, grayscale, RGB565, ARGB8, JPEG, PNG) to `QImage` |
| `omv_constants.h` | Protocol opcodes, flags, status codes and channel ioctls |
| `omv_crc.h` | The protocol's CRC-16 and CRC-32 |
| `omv_exceptions.h` | The exceptions the library throws |
| `omv_debug.h` | Optional packet- and event-level logging, to a sink you provide |

`OpenMVQt::session` (`src/session`) is what the OpenMV IDE runs a camera with, moved here from the
IDE as it was. It links the protocol library and adds a thread and an asynchronous API: commands in
as slots, results out as signals. It also speaks the old (v1) protocol, for cameras with firmware
from before v2. Its tests run it against simulated v1 and v2 cameras over a local TCP port, through
ports that fail on request and a made-up list of serial ports, and cover every line of it that can
run. The few that can't (disabled commands, a retry loop compiled to one pass, macOS-only lines) are
marked in the code with the reason.

| | |
|---|---|
| `omv_session.h` | `OMVSession`: the camera API the IDE calls. For v2 it forwards each command to the serial thread; for v1 it builds the commands and handles the replies itself |
| `omv_serial_thread.h` | `OMVSerialThread`: owns the port on its own thread. Runs v2 commands through `OMVCamera`, and carries v1 commands |
| `omv_serial_port_info.h` | `OMVSerialPortInfo`: `QSerialPortInfo`, with the right USB IDs and strings on Linux |
| `omv_pixformat.h` | Pixel format codes, old and new, and decoding a frame in either |
| `omv_usb_ids.h`, `omv_usb_packet_sizes.h` | USB vendor and product IDs; endpoint and chunk sizes |
| `v1/` | The v1 protocol's constants, its transport (on the serial thread), its replies and its bootloader commands |

## Testing

The tests run the library against a simulated camera (`tests/fakedevice.*`) that implements the
device side of the protocol the way the firmware does, including fault injection for lost,
corrupted, stale and duplicated packets, so no hardware is needed:

```sh
ctest --test-dir build --output-on-failure
```

Set `OMV_TEST_LOG=1` to see the library's log while they run. CTest runs every suite twice, with
the library's logging on and off. The tests cover every line, function and branch of the protocol
library and every line and function of the session layer, and CI fails below 95%. For coverage, configure with `-DOPENMV_QT_COVERAGE=ON`, run the tests,
then run gcovr as [the CI job](.github/workflows/ci.yml) does. Another test compiles the camera
agent with CPython, to catch a syntax error before a camera does.

## Contributing to the project

Contributions are most welcome. If you are interested in contributing to the project, start by
creating a fork of the following repository:

* https://github.com/openmv/openmv-qt

Clone the forked repository, and add a remote to the main repository:

```bash
git clone https://github.com/<username>/openmv-qt.git
git -C openmv-qt remote add upstream https://github.com/openmv/openmv-qt.git
```

Now the repository is ready for pull requests. To send a pull request, create a new feature
branch and push it to origin, and use GitHub to create the pull request from the forked repository
to the upstream openmv/openmv-qt repository. For example:

```bash
git checkout -b <some_branch_name>
<commit changes>
git push origin -u <some_branch_name>
```

### Contribution guidelines

Please follow the [best practices](https://developers.google.com/blockly/guides/modify/contribute/write_a_good_pr)
when sending pull requests upstream. In general, the pull request should:

* Fix one problem. Don't try to tackle multiple issues at once.
* Split the changes into logical groups using git commits.
* Pull request title should be less than 78 characters, and match this pattern:
  * `<scope>:<1 space><description><.>`
* Commit subject line should be less than 78 characters, and match this pattern:
  * `<scope>:<1 space><description><.>`
* Come with tests for what it changes; CI must pass.
