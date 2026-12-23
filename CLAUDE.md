# ns-controller: Pico controller firmware + nsctl

Part of Dylan's Nintendo Switch shiny-hunting automation. A **brain** (Linux box with a capture card, running vision
and hunt scripts: the `ns-shiny-hunter` repo) drives this repo's **controller emulator**: a Raspberry Pi Pico 2 W
that appears to the Switch as a wired Pro Controller. The old setup sent each press and release over Wi-Fi as
separate gRPC calls; dropped or late packets caused missed and stuck inputs. This repo replaces it.

| Path | What it is |
|---|---|
| `firmware/` | C firmware (Pico SDK 2.3.1 + TinyUSB): Pro Controller over USB, framed serial link, keyframe player. Build, flash and test commands in `firmware/README.md` |
| `nsctl/` | Python package: the brain side of the link (`client.py`, `protocol.py`) and the `nsctl` CLI (`status`, `ping`, `press`, `monitor`, `pair`, `forget`, `reboot`, `ports`) |
| `docs/protocol.md` | The brain ↔ Pico serial protocol (v1), as implemented |
| `context/` | Architecture overview and feature notes; `context/routes.md` lists them |
| `Makefile` | Common tasks: `build`, `test`, `lint`, `check`, `flash` (USB, BOOTSEL), `status`/`monitor` (nsctl on the brain); `make` lists them |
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
  submodules); `firmware/CMakeLists.txt` finds it there. Renovate watches the pin. (Since then:
  2.3.1 from 2026-11-28, and Bluetooth added the `btstack` submodule.)
- 2026-11-02: the firmware's handshake deviates from the Python/Go ports in two places: unknown UART subcommands get
  a plain ACK, and unmapped SPI reads return 0xFF. Everything else matches byte for byte (golden vectors recorded
  from the Python `Controller`, `firmware/test/`).
- 2026-11 (Phase 2): the serial protocol, keyframe player, safety release and watchdog are implemented and drive
  the user's Switch 2 in production hunts. nsctl replies return as soon as they arrive (0.6 ms round trip).
- 2026-11-23: the `firmware` branch was fast-forwarded into `main`; Renovate configured (`renovate.json`: weekly
  grouped minor/patch, lock file maintenance, Pico SDK custom manager). The protocol spec moved here from the
  ns-automation coordination repo (now retired) and was corrected to match the code.

- 2026-11-24: CI added, and Renovate moved to a self-hosted workflow with `renovate.json5` (replacing `renovate.json`):
  updates merge into `main` without pull requests once CI passes, except a new Pico SDK.

- 2026-12-08: Bluetooth controller passthrough on the Pico itself (BTstack Classic HID host on the CYW43,
  `src/bt_host.c` + hardware-free `src/gamepad.c`). Chosen over an `nsctl gamepad` on the brain so
  no PC is in the loop. Controllers must be in Switch mode (Pro Controller reports; the Pico asks for full 0x30
  reports). Input merges with the brain's, macros included (see the next entry). Protocol v1 gained `BT_PAIR` (0x40),
  `BT_FORGET` (0x41) and status bits 6/7 without a version bump (additive; old nsctl ignores them). nsctl: `pair`,
  `forget`.
- 2026-12-08: two Bluetooth implementations combined into one PR (#7 + #8). #8 is the Dec 4 build (flashed as
  `0.2.0+06505e4-dirty`, ~98 reports/s, max gap ~45 ms), written on the laptop before #5 and committed later: BTstack
  on **core 1**, input handed to core 0 through a seqlock, logs through a queue, factory/user stick calibration read
  at connect. #5 had rewritten it to run on the main loop; #7 fixed that rewrite's stutter (the 500 ms stale check
  compared the loop's start time with a report stamped later in the same pass; the unsigned difference wrapped and
  released every held button until the next report). Kept: #8's core 1 split (core 0 never touches the CYW43, so the
  radio can't delay USB reports; the LED is driven from core 1 too), its handshake extras (wait for the first report,
  device info, calibration logs, "Pro Controller" name match, reconnect timing) and its BOOTSEL lockout of core 1;
  #5/#7's protocol (`BT_PAIR`/`BT_FORGET`, status bits 6/7), nsctl commands, `gamepad.c` merge, stale fix, BTstack
  poll mode, per-press and 10 s timing logs, and merging during macros (the RNG page runs ~10 min macros). Dropped:
  #8's `NS_BT_HOST`/`NS_BT_PASSTHROUGH` build flags (Bluetooth is always built for W boards) and its status bit 6
  meaning. New: core 0 releases the controller's input if core 1's heartbeat stops for 500 ms of core 0 running time
  (flash-write pauses don't count), and report mode is asked for once a second until it takes (the stale release needs
  full reports; the other setup steps are still given up after 5 tries). The combined build is unit-tested and builds
  for all four boards; first run on the Pico the same day (`0.2.0+47bc7b6`). The Pico's frequent `power-on` boots are
  the Switch 2 power-cycling the dock's USB port during sleep, not crashes.

- 2026-12-08: Makefiles in both repos for the common tasks. Here: firmware build/test, nsctl lint, `flash` (copy the
  .uf2 to a BOOTSEL drive on this machine), nsctl `status`/`monitor` on homelab. The laptop has no host C compiler:
  the SDK's picotool/pioasm builds use the `~/.pico-sdk/bin` zig `cc` wrappers, which the Makefile puts on PATH (the
  picotool built that way has no USB support, so `flash` copies the .uf2 instead). homelab's login shell is fish:
  remote commands in the Makefiles run anything sh-specific under `sh`. The Pico SDK pin is now 2.3.1 (Renovate).
  Flashing over SWD from homelab (Pico left in the dock) was tried and shelved as too much work for now: Ubuntu's
  openocd 0.12.0 has no RP2350 target, Raspberry Pi's prebuilt (pico-sdk-tools `openocd-0.12.0+dev`) also needs
  `libhidapi-hidraw0` from apt plus sudo for the probe's USB node, and the SWD lead's wiring is unchecked.

## Open items

- Remove the gRPC era from `main`: `ns_controller/`, protos, `bin/install.sh` + USB gadget script, the root
  `pyproject.toml`/`uv.lock` (ns-shiny-hunter's `legacy/` still uses the gRPC client via tag `archive/presplit-brain`,
  which stays). Reusable bits are already ported: the descriptor hex, handshake and SPI blobs live in `firmware/src/`.
- Test on a Switch 1, including sleep/wake and dock vs. direct.
- Timing precision for GBA RNG macros: align keyframe playback to USB host polls so each edge lands in a predictable
  poll; compare `bInterval` 1 vs 8 on both consoles.
- Burn-in: press every button on **System Settings → Controllers → Test Input Devices** and verify via the capture
  card, then a 24 h reset loop.
- Bluetooth controller: both 8BitDos (`E4:17:D8:E9:9C:13`, `E4:17:D8:B2:CA:F8`) pair and connect. The combined core 1
  build has run in hunts since 2026-12-08 (homelab's hunt logs to 12-19 show no watchdog resets; the latest boots are
  `0.2.0+d18aed2-dirty`). Those logs hold no `bt:` lines, so still check with `nsctl monitor`: pairing, reconnect,
  BOOTSEL hold (core 1 lockout), no stutter or late releases (`bt: 10 s window` lines vs. the Dec 4 build's),
  `timing:` loop max on core 0 with the radio busy, `log_drop=`. Then stick ranges (the calibration is logged at
  connect; apply it if the raw range is off) and Y direction (the 0x3F fallback path is unverified).

## Working rules

- Ask before pushing, force-pushing, deleting branches, or creating/changing anything on GitHub.
- Python: uv, ruff (line length 120, rules E,F,I,B,UP,C90), `loguru` in library code, not `print()`.
- Keep `docs/protocol.md` in step with `firmware/src/link.h` and `nsctl/nsctl/protocol.py`; bump the protocol
  version on both sides for incompatible changes.
- Record new decisions in the log above.

@AGENTS.md
