# Bluetooth controller

## What it does

On a Pico W or Pico 2 W, a physical controller in Switch mode can pair with the Pico. Its input reaches the Switch
mixed with the brain's, so a person can play or move during a hunt without a PC relaying the input.

Pairing steps, controller modes and log lines are in [`firmware/README.md`](../../firmware/README.md). The merge,
release and pairing rules are rule 6 of [`docs/protocol.md`](../../docs/protocol.md).

## Requirements

- The brain's presses still land on time while a controller is connected. The controller stays live during macros,
  because some RNG macros run for about ten minutes.
- A controller that disconnects or goes quiet cannot leave a button held.
- The radio must not delay USB reports to the Switch.
- Only one controller at a time, and only paired ones outside a pairing window.

## How it works

- **Core 1 owns the wireless chip:** the driver, BTstack and the LED all run there in poll mode. Core 0 must not call
  them. It leaves requests (pair, forget, LED) in flags that core 1 picks up.
- **State crosses cores through a seqlock**, so neither core waits for the other. Core 1's log lines go through a
  queue, because only core 0 may write to the serial link.
- **Flash stops both cores.** Storing or deleting link keys pauses core 0, and reading BOOTSEL parks core 1. Core 0's
  check that core 1 is alive leaves those pauses out.
- **Report mode is never given up on.** Controllers start in a simple mode that only reports changes, so silence means
  nothing there. The stale-input release works only in full report mode, so the Pico keeps asking for it.
- **Timestamps can be out of order.** A report may be stamped later than the loop pass that checks it. Compare times
  in a way that cannot wrap; an earlier version released held buttons because of this.
- **Stick calibration is only logged.** Raw stick values are passed on.

## Where to look

- `firmware/src/bt_host.c`: both sides of the core split, pairing and connections.
- `firmware/src/bt_shared.h`: the seqlock.
- `firmware/src/gamepad.c`: report parsing, controller setup, stale release and the merge with the brain's input.
- `firmware/src/btstack_config.h`: BTstack limits and link key storage.
- `firmware/test/test_gamepad.c`, `firmware/test/test_bt_shared.c`: host tests.

## Not covered

- `ns_controller/gamepad_input.py` is the old server's gamepad support and is unrelated.
- What is still to be verified on hardware is under Open items in [`CLAUDE.md`](../../CLAUDE.md).
