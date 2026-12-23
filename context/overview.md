# ns-controller overview

## Purpose

Part of Dylan's Nintendo Switch shiny-hunting automation. A "brain" (a Linux box with a capture card, running the
vision and hunt scripts from the separate `ns-shiny-hunter` repo) decides what to press. This repo supplies the
controller: firmware that makes a Raspberry Pi Pico 2 W appear to the console as a wired Pro Controller, and `nsctl`,
the Python client and CLI the brain uses to drive it.

It replaces a setup that sent every press and release over Wi-Fi as a separate gRPC call, where late or dropped
packets caused missed and stuck inputs.

## Architecture

```text
ns-shiny-hunter (brain) -> nsctl -> Debug Probe UART -> Pico firmware -> USB -> Switch
                                                             ^
                                         Bluetooth controller (optional)
```

- **Split of work:** logic lives in Python on the brain, and everything timing-critical lives on the Pico. The brain
  compiles a macro into a list of timed controller states (keyframes) and the Pico plays it on its own clock.
- **Macro compiler:** `MacroBuilder` is in `ns-shiny-hunter`, not here. This repo only defines the keyframe format.
- **Link:** a framed serial protocol, specified in [`docs/protocol.md`](../docs/protocol.md).
- **Two cores:** core 0 runs USB, the serial link and the player. Core 1 runs the wireless chip; see
  [Bluetooth controller](features/bluetooth-controller.md).
- **Hardware-free modules:** `procon.c`, `player.c`, `link.c` and `gamepad.c` have no Pico dependencies, so host tests
  can cover them.
- **Release path:** `ns-shiny-hunter` installs `nsctl` from this repo's `main` branch, pinned by its lock file. An
  `nsctl` change reaches the brain only after a push here and a lock update there.

## Main features

- [Switch connection](features/switch-connection.md): wired Pro Controller emulation
- [Brain control](features/brain-control.md): direct input, macro playback and safety release
- [Bluetooth controller](features/bluetooth-controller.md) passthrough
- `nsctl` CLI for status, logs, test presses, pairing and reboot
- Built-in test sequences on the BOOTSEL button

## Setup

- Firmware builds need CMake, an Arm toolchain and the Pico SDK version named in `firmware/CMakeLists.txt`, including
  its submodules. See the Build section of [`firmware/README.md`](../firmware/README.md).
- The Makefile defaults to `pico2_w`; plain CMake defaults to `pico_w`. Only the `_w` boards have Bluetooth.
- Hardware, wiring and the brain's host are described under Hardware in [`CLAUDE.md`](../CLAUDE.md).

## Where to look

- `firmware/src/main.c`: main loop on core 0, and how the modules connect.
- `firmware/src/link.c`: the Pico side of the serial protocol.
- `firmware/src/procon.c`: Switch handshake and input reports.
- `firmware/src/bt_host.c`: core 1, Bluetooth pairing and input.
- `firmware/test/`: host tests, with golden vectors recorded from the old Python controller.
- `nsctl/nsctl/client.py`: the `Pico` class that brain code uses.
- `nsctl/nsctl/protocol.py`: the brain side of the message formats.
- `renovate.json5`: dependency update policy; the reasons are in its comments.

## Legacy code

`ns_controller/`, `protos/`, `bin/` and the root `pyproject.toml` and `uv.lock` are the old gRPC server, kept until it
is removed. CI still checks that it installs and imports, and regenerating the firmware's golden vectors needs it.

`bin/install.sh` installs that server on a Raspberry Pi. No current setup uses it.

## Decisions

Settled design choices, the dated decisions log and open items are in [`CLAUDE.md`](../CLAUDE.md). Record decisions
there.
