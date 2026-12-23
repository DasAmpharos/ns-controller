# Brain control and macros

## What it does

Python code on the brain opens the serial link with `nsctl`, then either sets the controller state directly or uploads
a macro for the Pico to play. The `nsctl` CLI uses the same client for checks and one-off presses.

Message formats, resends, limits and timeouts are in [`docs/protocol.md`](../../docs/protocol.md).

## Requirements

- A dead brain or a lost message cannot leave a button held or press it twice.
- Macro timing does not depend on the brain or the link once the macro has started.
- One macro at a time. Starting another, or setting state directly, is refused rather than queued.

## How it works

- **Macros are absolute timelines.** Each keyframe has its time from the start of the macro and the full controller
  state. If several are due in one pass, only the last takes effect.
- **Short edges can be lost.** The Switch polls every 8 ms, so a press or release shorter than about 24 ms may be
  missed. `firmware/tools/macro2c.py` uses that minimum, as does the brain's `MacroBuilder`.
- **Macros should end neutral.** The Pico does not add a final release itself. If the last keyframe holds something,
  it stays held until the brain changes it or the safety release fires.
- **What stops a macro:** `ABORT`, the Switch connection dropping, or a press of BOOTSEL. Losing the brain does not;
  the safety release waits for the macro to finish. A macro started with no Switch connected is accepted, then aborted.
- **Closing `Pico` sends `ABORT`**, which stops a running macro and releases the brain's input.
- **Reboots:** when the Pico announces a boot, `nsctl` greets it again before the next command. Anything waiting on a
  macro gets a `LinkError`.
- **One user of the port:** `nsctl` and a hunt cannot share the serial port.

## Where to look

- `nsctl/nsctl/client.py`: connection, heartbeat, resends, `start`, `wait` and `run`.
- `nsctl/nsctl/protocol.py`: encoding, button names and stick conversion.
- `firmware/src/link.c`: decoding, duplicate detection and macro upload.
- `firmware/src/player.c`: keyframe playback.
- `firmware/src/main.c`: safety release, abort causes and status flags.

## Not covered

- Building macros and hunt logic are in the `ns-shiny-hunter` repo.
- The macros in `firmware/sequences/` are BOOTSEL tests compiled into the firmware, not brain macros.
