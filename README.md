# ns-controller

Firmware that makes a Raspberry Pi Pico 2 W appear to a Nintendo Switch as a wired Pro Controller, and `nsctl`, the
Python client and command line tool that drives it over a serial link.

## Features

- **Wired Pro Controller** over USB, with no changes to the console
- **Macros played on the Pico's own clock**, so timing does not depend on the computer or the link
- **Safety release:** if the computer goes quiet, held buttons are let go
- **Bluetooth controller passthrough** (W boards): pair a controller in Switch mode and play alongside the macros
- **`nsctl`:** status, logs, test presses, pairing and reboot from a terminal, and a Python API

## Getting started

See [INSTALL.md](INSTALL.md) to flash, wire and check a Pico.

```sh
nsctl status            # firmware version and connection state
nsctl press A           # press a button
nsctl monitor           # the Pico's log
nsctl pair              # pair a Bluetooth controller
```

From Python:

```python
from nsctl import NEUTRAL, Keyframe, Pico, State, button_bits

with Pico("/dev/serial/by-id/usb-Raspberry_Pi_Debug_Probe...") as pico:
    # Times are microseconds from the start of the macro: hold A for 100 ms.
    pico.run([Keyframe(0, State(button_bits(["A"]))), Keyframe(100_000, NEUTRAL)])
```

## Repository

| Path | What it is |
|---|---|
| [`firmware/`](firmware/README.md) | Pico firmware: building, flashing, Bluetooth pairing, LED patterns, console tests |
| `nsctl/` | Python client and command line tool |
| [`docs/protocol.md`](docs/protocol.md) | The serial protocol between them |
| [`context/`](context/overview.md) | Architecture and feature notes |
| `ns_controller/`, `protos/`, `bin/` | The old gRPC server for a Raspberry Pi, replaced by the Pico and due to be removed |

`make` lists the build, test and lint commands.

## Dependency updates

Renovate keeps both uv projects (`uv.lock` and `nsctl/uv.lock`), the Pico SDK version in
`firmware/CMakeLists.txt` and the GitHub Actions pins current, with **no pull requests**. It runs daily from
`.github/workflows/renovate.yml` and starts updates on Saturdays: routine Python updates share one
`renovate/...` branch, and releases must be a week old. It merges a branch into `main` itself after CI passes
there. CI covers nsctl's lint, both locked installs, the firmware host tests, and the firmware built for the
Pico W and Pico 2 W. An update that fails stays on its branch and shows on the Dependency Dashboard issue.
Settings are in `renovate.json5`.

A new Pico SDK opens a pull request instead: install that version under `~/.pico-sdk/sdk/` before merging it,
since the local build looks for the SDK there.

One-time setup: the workflow needs the repository secret `RENOVATE_TOKEN`, a fine-grained personal access
token (github.com/settings/personal-access-tokens) with access to this repository and **Contents**,
**Pull requests**, **Issues**, **Commit statuses** and **Workflows** set to *Read and write*. One token
can serve every repository that runs Renovate (homelab, gmail-cleanup and the others): give it access to
this one, then `gh secret set RENOVATE_TOKEN --repo DasAmpharos/ns-controller` and run the workflow once from the
Actions tab. The token expires (at most a year): when the workflow starts failing, make a new one and set it
again.

## Contributing

Pull requests and issues are welcome! Please open an issue to discuss major changes.

## License

MIT License

## Contact

Author: Dylan Meadows (<dylmeadows@gmail.com>)

