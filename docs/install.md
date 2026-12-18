# Install the driver

## Install with apt

Released packages (`vscpl2drv-wire1`) are served by the signed VSCP apt repository
[apt.vscp.org](https://apt.vscp.org), for Debian and Raspberry Pi OS (bullseye, bookworm and trixie) and Ubuntu (jammy and noble).
Add the repository once:

```bash
curl -fsSL https://apt.vscp.org/vscp-archive-keyring.gpg \
  | sudo tee /usr/share/keyrings/vscp-archive-keyring.gpg >/dev/null
. /etc/os-release
echo "deb [signed-by=/usr/share/keyrings/vscp-archive-keyring.gpg] https://apt.vscp.org/ $VERSION_CODENAME main" \
  | sudo tee /etc/apt/sources.list.d/vscp.list
sudo apt update
```

then install with

```bash
sudo apt install vscpl2drv-wire1
```

and `sudo apt upgrade` brings new releases. Not every release is built for
every distribution and architecture: if apt does not find the package or the
newest version, take it from the
[releases page](https://github.com/grodansparadis/vscpl2drv-wire1/releases). See the
[VSCP apt repository](https://github.com/grodansparadis/vscp/wiki/VSCP-apt-repository) wiki page for more.

## Debian package

Download the package for your computer from the [releases](https://github.com/grodansparadis/vscpl2drv-wire1/releases):

| Computer | Package |
|----------|---------|
| Raspberry Pi with 64-bit Raspberry Pi OS (Pi 3, 4, 5, Zero 2 W) | `vscpl2drv-wire1_x.y.z_arm64.deb` |
| Raspberry Pi with 32-bit Raspberry Pi OS (all models) | `vscpl2drv-wire1_x.y.z_armhf.deb` |
| Other Linux PC (x86-64) | `vscpl2drv-wire1_x.y.z_amd64.deb` |

`uname -m` tells which one: `aarch64` is arm64, `armv7l` or `armv6l` is armhf, `x86_64` is amd64. The armhf package is built for ARMv7; build from source on a Pi 1 or Pi Zero (ARMv6).

```bash
sudo apt install ./vscpl2drv-wire1_x.y.z_arm64.deb
```

The driver is installed to */var/lib/vscp/drivers/level2/libvscpl2drv-wire1.so* and a sample configuration file to */usr/local/share/vscpl2drv-wire1/wire1.json*.

## The 1-Wire bus on a GPIO pin (Raspberry Pi)

Connect the sensors in parallel: VDD to 3.3 V, GND to ground and DQ (data) to GPIO 4, with a 4.7 kΩ pull-up resistor from DQ to 3.3 V.

| DS18B20 pin | Raspberry Pi header |
|-------------|---------------------|
| GND | pin 6 (GND) |
| DQ (data) | pin 7 (GPIO 4), and 4.7 kΩ to 3.3 V |
| VDD | pin 1 (3.3 V) |

Add this line to */boot/firmware/config.txt* (*/boot/config.txt* on older systems) and reboot:

```
dtoverlay=w1-gpio
```

`dtoverlay=w1-gpio,gpiopin=17` uses another pin, and the line can be there more than once, with different pins, for more buses. On a Pi 5 the same line works: the firmware uses the Pi 5 version of the overlay (`w1-gpio-pi5`) by itself. The sensors then show up:

```bash
ls /sys/bus/w1/devices/
cat /sys/bus/w1/devices/28-*/w1_slave
```

## DS2490 USB adapter

Plug it in: the kernel loads the ds2490 module and the sensors show up in */sys/bus/w1/devices* as above. Nothing more is needed.

## DS2482 I2C bridge

Turn on I2C with `sudo raspi-config` (*Interface Options*, *I2C*) and check the address of the bridge (0x18-0x1B for a DS2482-100, 0x18-0x1F for a DS2482-800):

```bash
sudo i2cdetect -y 1
```

The driver talks to the DS2482 itself (`"type" : "ds2482"` in [buses](./configure.md#buses)); on a Raspberry Pi it also looks for one on */dev/i2c-1* when no buses are configured. The user that runs the driver must be in the **i2c** group:

```bash
sudo usermod -aG i2c vscp
```

You can also let the kernel drive it: `echo ds2482 0x18 | sudo tee /sys/bus/i2c/devices/i2c-1/new_device` (at every boot). The sensors then show up in */sys/bus/w1/devices*, and the driver reads them through the kernel. The driver leaves a DS2482 the kernel uses alone.

## DS2480B serial adapter

Connect the adapter (DS9097U, LinkUSB or another DS2480B adapter) and find its serial port, preferably the stable name in */dev/serial/by-id/*:

```bash
ls -l /dev/serial/by-id/
```

Set it in [buses](./configure.md#buses) (`"type" : "ds2480b"`). The driver never opens a serial port that is not configured. The user that runs the driver must be in the **dialout** group:

```bash
sudo usermod -aG dialout vscp
```

## Access rights

Reading the kernel's 1-Wire devices needs no rights. Only these need root (the driver works without them):

* the bulk conversion (all sensors of a kernel bus convert at once): without it, the kernel converts the sensors one by one, 750 ms each;
* `resolution` on a kernel bus.

## Use with the VSCP daemon

Add the driver to the daemon's configuration file (*/etc/vscp/vscpd.json*), see [Configure the driver](./configure.md), and put the driver's own configuration file in */etc/vscp/* (for example */etc/vscp/wire1.json*). Restart the daemon:

```bash
sudo systemctl restart vscpd
```

## Build from source

See [Build the driver from source](./build.md).

[filename](./bottom-copyright.md ':include')
