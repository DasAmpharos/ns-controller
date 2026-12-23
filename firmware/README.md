# ns-controller firmware

C firmware (Pico SDK + TinyUSB) that makes a Raspberry Pi Pico (2) W appear to a Nintendo Switch as a wired Pro
Controller. The brain drives it over a serial link ([`docs/protocol.md`](../docs/protocol.md)) with `nsctl`, and it
plays the brain's macros on its own clock. **Press the Pico's BOOTSEL button to play a built-in test** (see below).

| File | What it is |
|---|---|
| `src/procon.c` | Handshake (`0x80` commands), UART subcommands, SPI flash reads, input report packing. Hardware-free |
| `src/procon_data.c` | HID report descriptor + SPI flash pages, generated from the old gadget/Python sources |
| `src/usb_descriptors.c` | Device/config/string descriptors (VID `057e`, PID `2009`) |
| `src/main.c` | Main loop: TinyUSB, 8 ms input reports, macro playback, safety release, BOOTSEL tests, LED, watchdog |
| `src/link.c` | Brain link: framing, commands, macro upload. Hardware-free |
| `src/serial.c` | UART0 driver under the link (1 Mbaud) |
| `src/bootsel.c` | Reads the BOOTSEL button |
| `src/bt_host.c` | Bluetooth Classic HID host (BTstack, Pico W / Pico 2 W only): pairing, reconnects, controller input |
| `src/bt_shared.h` | Seqlock that hands the controller's state from core 1 to core 0 |
| `src/gamepad.c` | A Switch-mode Bluetooth controller from the host side: report parsing, setup subcommands, input merge. Hardware-free |
| `src/btstack_config.h` | BTstack sizing for one HID host connection; link keys in the last 8 KB of flash |
| `src/player.c` | Keyframe player (hardware-free): brain macros and the built-in test sequences |
| `sequences/*.txt` | Test sequences in nxbt macro format, compiled at build time by `tools/macro2c.py` |
| `src/log.c` | Log lines, sent over the brain link; dropped rather than stalling USB or a reply |
| `test/` | Host unit tests; golden vectors recorded from the Python `Controller` that worked on the consoles |

## Build

From the repository root, `make build` (Pico 2 W into `build-pico2w/`; `BOARD=pico_w` and so on for the others),
`make test` (host unit tests), `make build-all`; `make` lists every target. The Makefile picks up the Arm toolchain
under `~/.pico-sdk/toolchain` and the host `cc` wrappers in `~/.pico-sdk/bin` (the VS Code Pico extension's layout).

Needs `gcc-arm-none-eabi`, `cmake`, and the Pico SDK with the `tinyusb`, `cyw43-driver` and `btstack` submodules.
CMake finds the SDK at `$PICO_SDK_PATH` or `~/.pico-sdk/sdk/<PICO_SDK_VERSION>` (`CMakeLists.txt`, now 2.3.1).
By hand:

```sh
git clone --depth 1 --branch 2.3.1 https://github.com/raspberrypi/pico-sdk ~/.pico-sdk/sdk/2.3.1
git -C ~/.pico-sdk/sdk/2.3.1 submodule update --init --depth 1 lib/tinyusb lib/cyw43-driver lib/btstack

cmake -S . -B build-pico2w -DPICO_BOARD=pico2_w && cmake --build build-pico2w -j   # Pico 2 W
cmake -S . -B build && cmake --build build -j     # Pico W (default); pico / pico2 for boards without wireless
cmake -S test -B build-test && cmake --build build-test && ctest --test-dir build-test --output-on-failure
```

Regenerate the golden vectors with `../../ns-shiny-hunter/.venv/bin/python test/gen_vectors.py > test/vectors.h`.
This needs the gRPC-era `ns_controller` package.

## Flash

Hold **BOOTSEL** while plugging the Pico into a computer. It mounts as `RP2350` (Pico 2 W) or `RPI-RP2` (Pico W).
Copy the matching `ns_controller_fw.uf2` onto it and it reboots into the firmware. `make flash` builds, mounts the
drive if needed and copies it.

No toolchain needed: every CI run keeps the built firmware as artifacts, `ns_controller_fw-pico2_w` and
`ns_controller_fw-pico_w` (the `.uf2`, plus the `.elf` for flashing over SWD with the Debug Probe). Download one from
the run's summary page, or `gh run download <run-id> -n ns_controller_fw-pico2_w`.

## Test sequences (BOOTSEL)

Once the LED is solid (connected to the Switch), tap the BOOTSEL button:

| Presses | Sequence | Start on | What it does |
|---|---|---|---|
| 1 | `input-test` (19 s) | System Settings → Controllers and Sensors → Test Input Devices → Test Controller Buttons | Every button except HOME/CAPTURE one at a time (L+R together too), then each stick in a circle. B, MINUS and PLUS come last because they may leave the screen |
| 2 | `nxbt-demo` (25 s) | HOME → Controllers → Change Grip/Order | nxbt's own demo macro, verbatim: backs out to HOME, opens System Settings → Controllers and Sensors and circles each stick on the stick screen. **Switch 1 menu layout**; on a Switch 2 it will wander |

Any press while a sequence is playing stops it and releases everything. The log shows `test: playing ...` and
`test: ... done`. To add a sequence, drop an nxbt-format file into `sequences/` (number prefix = press count) and
rebuild.

## Bluetooth controller (Pico W / Pico 2 W)

The Pico can pair with a Bluetooth controller in **Switch mode** (an 8BitDo, or a real Pro Controller) and pass its
input on to the Switch, mixed with the brain's: its buttons are ORed in and a deflected stick wins. That holds while a
brain macro plays too, so you can move during a long timed wait; the macro's button presses still land on time (a
deflected controller stick does replace the macro's stick).

The radio runs on the Pico's **second core** (core 1): the wireless driver, BTstack and the LED live there, and the
USB side on core 0 only reads the latest controller state through a seqlock (`src/bt_shared.h`). Core 1's log lines
go through a 16-line queue that core 0 forwards (`log_drop=` in the 60 s `stats:` line counts lines lost when it was
full). If core 1 stops for 500 ms the controller's input is released (`bt: core 1 stopped ...`). Writing a link key
(pairing, `nsctl forget`) pauses core 0 for tens of milliseconds, because flash writes stop both cores.

When a controller connects the log shows how long after it paged the Pico the connection opened and the setup
finished, its device info, and its factory (and any user) stick calibration; the raw stick values are passed on, the
calibration is only logged. While it is connected the log shows a `bt: in ...` line for every press and release, and
every 10 s a `bt: 10 s window: ...` line (report rate, shortest and longest gap between reports, longest Bluetooth
poll) and a `timing: ...` line (longest main loop pass on core 0). An 8BitDo in full report mode sends about 98
reports a second with gaps of at most about 45 ms; much longer gaps mean a weak or crowded radio link, and show up on
the Switch as stutter and late releases.

To pair: open a pairing window, then put the controller in pairing mode (8BitDo: switch on in Switch mode with
START+Y, then hold the pair button 3 s). The Pico connects to the first gamepad it finds and remembers it in flash.

- `nsctl pair` (waits up to 60 s and says when the controller connects), or
- hold **BOOTSEL** for 3 s (the LED double-flashes while the window is open), or
- nothing at all on first boot: while no controller is paired, a 60 s window opens by itself.

A controller paired with another host (a PC, the Switch) has to be paired again with the Pico; most 8BitDo pads
remember one host per mode. Afterwards it reconnects by itself when switched on. Only paired controllers are accepted,
and only one at a time. `nsctl forget` drops all of them. The log shows `bt: ...` lines for each step
(`nsctl monitor`).

## Logs

The log travels over the brain link as protocol frames, so read it with `nsctl monitor`; a plain serial terminal shows
unreadable data. From this repository, `make monitor` runs it on the brain. Wiring is in
[`INSTALL.md`](../INSTALL.md#2-wire-the-serial-link).

A healthy connection logs roughly this:

```
     0.012 ns-controller firmware 0.2.0+<hash> (pico2_w)
     0.240 usb: configured by host (mount #1)
     ...   rx [64] 80 01 ...      / tx [64] 81 01 00 03 ...   (status, handshake, baud, handshake)
     ...   usb 80 04: input reports on
     ...   sub 02: device info / sub 10: spi read 0x6000 ... / sub 30: player lights 0x01
     ...   test: playing 'input-test' (54 keyframes, 18.800 s)
    60.000 stats: flags=0x0d lights=0x01 rx=... rumble=... replies=... inputs=... link_bad=0 rx_overflow=0 log_drop=0
```

The first line after a hang says `rebooted by WATCHDOG`.

## LED

| Pattern | Meaning |
|---|---|
| Fast blink (5 Hz) | Not configured by a host (no USB, or enumeration failed) |
| Slow blink (1 Hz) | Configured, waiting for the Switch to start input reports (handshake stuck?) |
| Solid | Input reports flowing; blinks off while a button is held (by the brain or the Bluetooth controller) |
| Short flash every 2 s | USB suspended (console asleep) |
| Double flash every 1 s | Bluetooth pairing window open |

## Player 1

Single-player games (FireRed/LeafGreen, ...) only read player 1. If your Joy-Cons are connected, the Pico joins as
player 2 and its presses are ignored even though the log shows them being sent. Fix: HOME -> Controllers -> Change
Grip/Order, then press L+R on the Pico (`nsctl press L R`) and A to confirm.

## Console test checklist

Before you start:
- On each console, turn on **System Settings → Controllers and Sensors → Pro Controller Wired Communication**.
- With the Joy-Cons, open **Controllers and Sensors → Test Input Devices → Test Controller Buttons**, where an A
  press is harmless and visible.
- Then plug in the Pico and wait for a solid LED.

For each setup (Switch 1 docked via dock USB-A, Switch 1 handheld via USB-C OTG adapter, Switch 2 docked,
Switch 2 handheld):

1. **Enumerates:** the LED goes from fast blink to slow blink to solid. Log shows `usb: configured by host`.
2. **Handshake:** log shows `input reports on`, the SPI reads, and `player lights`. A player LED is assigned on screen.
3. **Input:** press BOOTSEL once. Every button shows on the test screen exactly once, then both sticks circle.
   Nothing stays held afterwards. Repeat a few times. On a Switch 1, also try the nxbt demo (2 presses).
4. **Sleep/wake:** put the console to sleep for at least 1 minute, then wake it with the Joy-Cons. Log shows
   `suspend`, then `resume` (and possibly a fresh handshake). The input test works again afterwards.
5. **Replug:** unplug and replug the Pico while the console is on. It comes back without touching the console.
6. **Cold start:** power the console fully off, plug in the Pico, power on. It is picked up after boot.
7. **Dock/undock** (docked setups): undock and redock with the Pico connected. Pokémon Automation reports this
   can reset or hang Pico boards; note whether it recovers on its own.

Record the result and any odd log lines per setup. If the handshake stalls, the last `rx`/`tx` lines show where.
