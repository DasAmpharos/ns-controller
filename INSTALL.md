# Installation

How to set up the Pico controller and the `nsctl` command that drives it.

## You need

- A Raspberry Pi Pico 2 W (other Pico boards work; only the W boards have Bluetooth).
- A Raspberry Pi Debug Probe, or a USB-serial adapter **set to 3.3 V** that can run at 1 Mbaud.
- A Linux machine for `nsctl`, with [uv](https://docs.astral.sh/uv/).

## 1. Flash the firmware

Build it with `make build`, or download it from a CI run. Then hold BOOTSEL while plugging the Pico into the computer
and run `make flash`, or copy the `.uf2` onto the drive that appears. Toolchain setup and details are in
[firmware/README.md](firmware/README.md).

## 2. Wire the serial link

| Pico | Debug Probe / adapter |
|---|---|
| GP0 (pin 1) | RX |
| GP1 (pin 2) | TX |
| GND (pin 3) | GND |

Do not connect VCC: the Pico is powered by the Switch. Plug the probe into the Linux machine.

## 3. Connect to the Switch

Turn on **System Settings → Controllers and Sensors → Pro Controller Wired Communication**, then plug the Pico into
the dock's USB port. The LED turns solid once the Switch accepts it. Other LED patterns are explained in
[firmware/README.md](firmware/README.md#led).

## 4. Check it

```sh
cd nsctl
uv run nsctl ports      # likely serial ports
uv run nsctl status     # firmware version, and whether the Switch is ready
uv run nsctl press A
```

`nsctl` uses the first Debug Probe or USB-serial adapter it finds; choose another with `--port` or `NSCTL_PORT`. If
opening the port is refused, add yourself to the `dialout` group and log in again.

To pair a Bluetooth controller, see [firmware/README.md](firmware/README.md#bluetooth-controller-pico-w--pico-2-w).

## The old Raspberry Pi server

`bin/install.sh` installs the gRPC server that the Pico replaced on a Raspberry Pi with USB gadget support, listening on
port 50051; `bin/uninstall.sh` removes it. Both are due to be removed. Use the Pico for a new setup.
