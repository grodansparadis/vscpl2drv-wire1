# vscpl2drv-wire1

![License](https://img.shields.io/badge/license-MIT-blue.svg)
[![Linux](https://github.com/grodansparadis/vscpl2drv-wire1/actions/workflows/build-linux.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-wire1/actions/workflows/build-linux.yml?query=branch%3Amaster+is%3Asuccess)
[![Raspberry Pi arm64](https://github.com/grodansparadis/vscpl2drv-wire1/actions/workflows/build-raspberry-pi-arm64.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-wire1/actions/workflows/build-raspberry-pi-arm64.yml?query=branch%3Amaster+is%3Asuccess)
[![Raspberry Pi armhf](https://github.com/grodansparadis/vscpl2drv-wire1/actions/workflows/build-raspberry-pi-armhf.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-wire1/actions/workflows/build-raspberry-pi-armhf.yml?query=branch%3Amaster+is%3Asuccess)
[![Project Status: Active](https://www.repostatus.org/badges/latest/active.svg)](https://www.repostatus.org/#active)

<img src="./logo.png" width="100">

**Documentation:** <https://grodansparadis.github.io/vscpl2drv-wire1/>

  * **Available for**: Linux (Raspberry Pi 32-bit and 64-bit, and other Linux computers)
  * **Driver**: libvscpl2drv-wire1.so

## Introduction

A VSCP Level II driver that reads 1-Wire temperature sensors (DS18B20, DS18S20/DS1820, DS1822, DS1825, DS28EA00 and MAX31850 thermocouple converters) and sends the temperatures as VSCP measurement events at the interval and in the unit you set.

* **The Linux kernel's 1-Wire support**: the 1-Wire bus on a GPIO pin of the Raspberry Pi (`dtoverlay=w1-gpio`), DS2490 USB adapters, DS2482 bridges with the kernel module and the kernel's other bus masters.
* **Its own bus masters**, without kernel modules: DS2482-100/-800 I2C bridges (strong pull-up for parasite power, eight channels on the -800) and DS2480B serial adapters (DS9097U, LinkUSB).
* Finds the buses and the sensors by itself (the 1-Wire search), also sensors connected later; or uses the sensors you list, with their own index, zone, subzone, offset and GUID.
* Any measurement class (CLASS1.MEASUREMENT, MEASUREMENT32/64, MEASUREZONE, CLASS2.MEASUREMENT_FLOAT/STR), GUIDs made from the 1-Wire ids, resolution 9-12 bits.
* CLASS1.ERROR for sensors that are missing, stop answering, have CRC errors or a thermocouple fault.
* No library (owfs, libusb) and no root rights needed. A simulated bus to try a configuration without hardware.

## Documentation

The manual is at <https://grodansparadis.github.io/vscpl2drv-wire1> and [as a PDF](https://github.com/grodansparadis/vscpl2drv-wire1/releases/download/docs-latest/vscpl2drv-wire1.pdf). The sources are in the [docs](./docs) folder.

## Install

Download the Debian package for your computer (arm64 for 64-bit Raspberry Pi OS, armhf for 32-bit, amd64 for a PC) from the [releases](https://github.com/grodansparadis/vscpl2drv-wire1/releases) and install it with `sudo apt install ./vscpl2drv-wire1_x.y.z_arm64.deb`. On a Raspberry Pi add `dtoverlay=w1-gpio` to */boot/firmware/config.txt* for the 1-Wire bus on GPIO 4.

## Build

```bash
sudo apt install build-essential cmake libssl-dev libexpat1-dev pandoc
./build-unix.sh
```

Everything else is fetched by CMake. `ctest --test-dir build` runs the tests. See [docs/build.md](./docs/build.md), which also shows how to cross-compile for the Raspberry Pi.

## Other sources of information

 * The VSCP site - https://www.vscp.org
 * The VSCP document site - https://docs.vscp.org/
 * VSCP discussions - https://github.com/grodansparadis/vscp/discussions

## License

The driver code is released under the [MIT license](./LICENSE). The documentation is licensed under Creative Commons BY 4.0.
