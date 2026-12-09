# ns-controller: Pico controller firmware + nsctl

Part of Dylan's Nintendo Switch shiny-hunting automation. A **brain** (Linux box with a capture card, running vision
and hunt scripts: the `ns-shiny-hunter` repo) drives this repo's **controller emulator**: a Raspberry Pi Pico 2 W
that appears to the Switch as a wired Pro Controller. The old setup sent each press and release over Wi-Fi as
separate gRPC calls; dropped or late packets caused missed and stuck inputs. This repo replaces it.

| Path | What it is |
|---|---|
| `firmware/` | C firmware (Pico SDK 2.2.0 + TinyUSB): Pro Controller over USB, framed serial link, keyframe player. Build, flash and test commands in `firmware/README.md` |
| `nsctl/` | Python package: the brain side of the link (`client.py`, `protocol.py`) and the `nsctl` CLI (`status`, `ping`, `press`, `monitor`, `reboot`) |
| `docs/protocol.md` | The brain ↔ Pico serial protocol (v1), as implemented |
| `ns_controller/`, `bin/`, root `pyproject.toml` | The old Python gRPC server for the Pi Zero USB gadget (to be removed, see open items) |

ns-shiny-hunter depends on nsctl as a uv git dependency (`subdirectory = "nsctl"`, branch `main`, commit pinned by
its `uv.lock`). After changing nsctl: push here, then `uv lock --upgrade-package nsctl` in ns-shiny-hunter.

## Design (settled; don't re-litigate without a reason)

- **Controller = Raspberry Pi Pico 2 W** (any RP2040/RP2350 Pico builds), C firmware, Pro Controller over USB
  (VID `057e`, PID `2009`). The Pico's Wi-Fi is not used; its Bluetooth pairs a physical controller (below).
- **Brain ↔ Pico link = UART** at 1 Mbaud, framed with COBS + CRC16. No network, no gRPC/protobuf.
- **Macros are compiled on the brain into a flat keyframe timeline**; the Pico only plays it on its hardware timer.
  Everything timing-critical is on the Pico, all logic in Python on the brain.
- **Reliability rules on the Pico:** safety release after 2 s of silence (a dead brain can't leave a button held),
  hardware watchdog, one macro at a time, full states only (a resend can't double a press), `BOOT` on every reset.
- **Fallback:** if Pico emulation ever fails on a console, a Pi Zero W runs a small Go daemon speaking the same
  serial protocol over GPIO UART and writing `/dev/hidg0` (start from branch `go-server`). Brain code wouldn't change.

## Hardware

- Pico 2 W: firmware build `-DPICO_BOARD=pico2_w` → `firmware/build-pico2w/`. Powered by, and plugged into, the
  Switch dock's USB.
- Raspberry Pi Debug Probe: its UART is the link (Pico GP0 TX → probe RX, GP1 RX ← probe TX, GND; never VCC), seen
  on the brain as `/dev/serial/by-id/usb-Raspberry_Pi_Debug_Probe__CMSIS-DAP__E665D0C59B5F1031-if01`. Its SWD side
  can flash the Pico. Firmware logs travel on the same link (`LOG` frames; `nsctl monitor` prints them).
- Console: **Switch 2** (confirmed 2026-11-13). Switch 1 support is assumed but not yet tested with the Pico.
- The brain is the homelab ThinkCentre M715q (`homelab.lan`); its deploy installs `/usr/local/bin/nsctl` (refuses
  while a hunt is using the port).

## Decisions log

- 2026-11-02: stale branches archived as tags: `archive/presplit-brain` (`8af2cc5`, last commit with the old brain
  code), `archive/python-server` (`c09f524`), `archive/go-server` (`25bf2ab`), `archive/{bdsp,frame-refactor,legacy,
  sync,usb-gadget,wip}`. Remote branches: `main`, `go-server` (the Go port of the server, the Zero W fallback base).
- 2026-11-02: Pico SDK pinned to 2.2.0, installed at `~/.pico-sdk/sdk/2.2.0` (only the `tinyusb` and `cyw43-driver`
  submodules); `firmware/CMakeLists.txt` finds it there. Renovate watches the pin.
- 2026-11-02: the firmware's handshake deviates from the Python/Go ports in two places: unknown UART subcommands get
  a plain ACK, and unmapped SPI reads return 0xFF. Everything else matches byte for byte (golden vectors recorded
  from the Python `Controller`, `firmware/test/`).
- 2026-11 (Phase 2): the serial protocol, keyframe player, safety release and watchdog are implemented and drive
  the user's Switch 2 in production hunts. nsctl replies return as soon as they arrive (0.6 ms round trip).
- 2026-11-23: the `firmware` branch was fast-forwarded into `main`; Renovate configured (`renovate.json`: weekly
  grouped minor/patch, lock file maintenance, Pico SDK custom manager). The protocol spec moved here from the
  ns-automation coordination repo (now retired) and was corrected to match the code.

- 2026-12-08: Bluetooth controller passthrough on the Pico itself (BTstack Classic HID host on the CYW43, polled
  from the main loop, `src/bt_host.c` + hardware-free `src/gamepad.c`). Chosen over an `nsctl gamepad` on the brain so
  no PC is in the loop. Controllers must be in Switch mode (Pro Controller reports; the Pico asks for full 0x30
  reports). Input merges with the brain's (macros included since 2026-12-09). Protocol v1 gained `BT_PAIR` (0x40),
  `BT_FORGET` (0x41) and status bits 6/7 without a version bump (additive; old nsctl ignores them). nsctl: `pair`,
  `forget`. Built and unit-tested only; not yet tried with a controller on the Pico.
- 2026-12-09: PR #5 had replaced, not extended, an earlier Bluetooth build that worked (flashed 2026-12-04 as
  `0.2.0+06505e4-dirty`; source never committed and now lost; its logs are in homelab's `hunt.log`: ~98 reports/s,
  max gap ~45 ms). The rewrite stuttered and held presses too long. Root cause: the 500 ms stale check compared the
  main loop's start time with a report stamped later in the same pass; the unsigned difference wrapped and released
  every held button until the next report (reports come in bursts ~40 ms apart). Also: BTstack now runs in poll mode
  (`pico_cyw43_arch_none` had run it from a background interrupt, racing the main loop's state and log buffer); the
  controller also counts while a macro plays (the RNG page runs ~10 min macros); per-press and 10 s report-timing
  logs; LED no longer blinks per press while a controller is connected. The Pico's frequent `power-on` boots are the
  Switch 2 power-cycling the dock's USB port during sleep, not crashes.

## Open items

- Remove the gRPC era from `main`: `ns_controller/`, protos, `bin/install.sh` + USB gadget script, the root
  `pyproject.toml`/`uv.lock` (ns-shiny-hunter's `legacy/` still uses the gRPC client via tag `archive/presplit-brain`,
  which stays). Reusable bits are already ported: the descriptor hex, handshake and SPI blobs live in `firmware/src/`.
- Update the docs: `firmware/README.md` still describes the Phase 1 spike ("no brain link yet"); the root `README.md`,
  `INSTALL.md` and `.github/copilot-instructions.md` describe the old server (some of it never existed: TCP port
  9000, FastAPI, poetry).
- Test on a Switch 1, including sleep/wake and dock vs. direct.
- Timing precision for GBA RNG macros: align keyframe playback to USB host polls so each edge lands in a predictable
  poll; compare `bInterval` 1 vs 8 on both consoles.
- Burn-in: press every button on **System Settings → Controllers → Test Input Devices** and verify via the capture
  card, then a 24 h reset loop.
- Bluetooth controller: both 8BitDos (`E4:17:D8:E9:9C:13`, `E4:17:D8:B2:CA:F8`) pair and connect. Still to check on
  the poll-mode build: no stutter or late releases (compare its `bt: 10 s window` lines with the Dec 4 build's), stick
  ranges (the lost build read the factory stick calibration; this one passes raw values) and Y direction (the 0x3F
  fallback path is unverified), and whether a hunt's USB timing suffers while the radio is on.

## Working rules

- Ask before pushing, force-pushing, deleting branches, or creating/changing anything on GitHub.
- Python: uv, ruff (line length 120, rules E,F,I,B,UP,C90), `loguru` in library code, not `print()`.
- Keep `docs/protocol.md` in step with `firmware/src/link.h` and `nsctl/nsctl/protocol.py`; bump the protocol
  version on both sides for incompatible changes.
- Record new decisions in the log above.
