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
channels a script publishes. It is what the [OpenMV IDE](https://github.com/openmv/openmv-ide) talks
to a camera with, packaged so other applications can use it.

It implements the host side of the OpenMV protocol (v2), the same protocol as the
[openmv Python package](https://pypi.org/project/openmv/). Firmware 5.0.0 and later speaks v2;
firmware before 5.0.0 speaks the old v1 protocol, which only the session library below handles.

- [Examples](#examples)
- [Which library](#which-library)
- [Building](#building)
- [Ports](#ports)
- [Network debugging](#network-debugging)
- [What's in the library](#whats-in-the-library)
- [Testing](#testing)
- [Contributing to the project](#contributing-to-the-project)
  + [Contribution guidelines](#contribution-guidelines)

## Examples

The examples are the documentation: each is one short, commented `main.cpp`. Start with `omvrun`.

| Example | Shows | Run it |
|---|---|---|
| [`omvrun`](examples/omvrun/main.cpp) | The basics, in order: open a port, connect, run a script, print what it prints | `omvrun COM3 examples/hello.py` |
| [`omvstream`](examples/omvstream/main.cpp) | Reading frames, and measuring a link's frame rate | `omvstream COM3 10 VGA` |
| [`omvview`](examples/omvview/main.cpp) | A GUI: a window with the camera's frame buffer and its script's output, using the non-blocking `OMVSession` | `omvview COM3` |
| [`omvnet`](examples/omvnet/main.cpp) | Setting a camera up for WiFi or Ethernet debugging, and finding cameras on the network | `omvnet find` |

A port is a serial port name (`COM3`, `/dev/ttyACM0`) or a network camera as `name:address:port`.

No camera to hand? `fakecam` (built with the tests) is a simulated one:

```sh
fakecam -- omvview {port}      # {port} becomes the simulated camera's port name
```

## Which library

There are two, and the headers say how to use each:

- **`OpenMVQt::openmv-qt`**, [`omv_camera.h`](src/protocol/omv_camera.h): `OMVCamera`, for
  cameras with firmware 5.0.0 or later (the v2 protocol). Every call
  blocks until the camera answers, and throws if it doesn't. Right for a command-line tool, a
  test rig, or a worker thread of your own.

  ```cpp
  OMVPort *port = OMVPortFactory::createPort(QStringLiteral("/dev/ttyACM0"));
  port->open(QIODevice::ReadWrite);
  OMVCamera cam(port, true, true, !port->reliableTransport(), port->fullDuplexTransport(),
                port->readTimeoutMs() / 1000.0, 3, port->maxPayload());
  cam.connect();
  cam.exec(QStringLiteral("print('hello')"));
  QString text = cam.readStdout();
  ```

- **`OpenMVQt::session`**, [`omv_session.h`](src/session/omv_session.h): `OMVSession`. Nothing
  blocks: commands are slots, answers are signals, and the port lives on a thread of its own. Right
  for a GUI. It is the OpenMV IDE's own camera layer, moved here as it was, and it also speaks the
  v1 protocol of cameras with firmware before 5.0.0.

## Building

Needs Qt 6.5 or later (Core, Gui, Network, SerialPort; Widgets for the `omvview` example only), a
C++17 compiler and CMake 3.21 or later.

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

In your project, installed:

```cmake
find_package(OpenMVQt REQUIRED)
target_link_libraries(myapp PRIVATE OpenMVQt::openmv-qt)   # and/or OpenMVQt::session
```

Or vendored, as a submodule (this is how the OpenMV IDE uses it):

```cmake
add_subdirectory(openmv-qt)
target_link_libraries(myapp PRIVATE OpenMVQt::openmv-qt)
```

## Ports

| Port | Name | Notes |
|---|---|---|
| `OMVSerialPort` | `COM3`, `/dev/ttyACM0`, ... | USB (CDC) or a UART |
| `OMVNetworkPort` | `name:address:port` | One TCP connection, to a camera set up for [network debugging](#network-debugging) |

`OMVPortFactory::createPort()` picks the right one from the name. To carry the protocol over
something else, subclass `OMVPort` and hand it to the factory with `OMVPortFactory::setCreator()`.

## Network debugging

An OpenMV Cam (firmware 6.0.0 or later) can be debugged over WiFi or Ethernet instead of USB. The
camera runs an agent from its `boot.py` that brings up the network, announces itself over mDNS as
`omv-<serial>.local`, and serves the debug protocol on TCP port 43985. While network debugging is
on, the camera's USB debugging is off.

```sh
omvnet setup E: wifi "My Network" secret   # writes boot.py to the camera's drive; or: ethernet, disabled
omvnet find                                # omv-004732634236:192.168.1.20:43985
omvrun omv-004732634236:192.168.1.20:43985 examples/hello.py
```

[`examples/omvnet`](examples/omvnet/main.cpp) is how a program does the same with
[`omv_netdebug.h`](src/protocol/omv_netdebug.h): `OMVNetworkDebug` writes and reads the `boot.py`
(keeping any code of the user's in it), and `OMVNetworkDiscovery` finds cameras. The agent itself
is [`agent/omv_network_agent.py`](agent/omv_network_agent.py).

## What's in the library

`OpenMVQt::openmv-qt` (`src/protocol`):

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

`OpenMVQt::session` (`src/session`):

| | |
|---|---|
| `omv_session.h` | `OMVSession`: the camera API the IDE calls. For v2 it forwards each command to the serial thread; for v1 it builds the commands and handles the replies itself |
| `omv_serial_thread.h` | `OMVSerialThread`: owns the port on its own thread. Runs v2 commands through `OMVCamera`, and carries v1 commands |
| `omv_serial_port_info.h` | `OMVSerialPortInfo`: `QSerialPortInfo`, with the right USB IDs and strings on Linux |
| `omv_pixformat.h` | Pixel format codes, old and new, and decoding a frame in either |
| `omv_usb_ids.h`, `omv_usb_packet_sizes.h` | USB vendor and product IDs; endpoint and chunk sizes |
| `v1/` | The v1 protocol's constants, its transport (on the serial thread), its replies and its bootloader commands |

## Testing

No hardware is needed. The tests run both libraries against simulated cameras (`tests/fake*`) that
implement the device side of the protocol the way the firmware does -- v2, v1 and the v1
bootloader -- with faults on request: lost, corrupted, stale and duplicated packets, ports that
fail to open, cut writes short or throw. The examples are run against the simulated camera too.

```sh
ctest --test-dir build --output-on-failure
```

Set `OMV_TEST_LOG=1` to see the library's log while they run. CTest runs every suite twice, with
the library's logging on and off. The tests cover every line, function and branch of the protocol
library, and every line and function of the session layer that can run (what can't is marked in
the code, with the reason); CI fails below 95%. For coverage, configure with
`-DOPENMV_QT_COVERAGE=ON`, run the tests, then run gcovr as
[the CI job](.github/workflows/ci.yml) does. Another test compiles the camera agent with CPython,
to catch a syntax error before a camera does.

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
