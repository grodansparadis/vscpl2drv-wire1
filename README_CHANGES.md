# Changes in vscpl2drv-wire1

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- Docs: link to the documentation at the top of the README
- vscp library b77097bc: VSCP event dates read from JSON and XML were one month late, and the legacy JSON key `vscpObId` is read
## v2026.12.5-alpha - 2026-12-23

Alpha: tested with simulated buses, a kernel devices folder and an emulated DS2480B only, not yet with real 1-Wire hardware.

- Docs: install with apt from the VSCP apt repository, https://apt.vscp.org
- Fix: a log file that cannot be opened no longer stops the driver: it is reported, and the driver logs without it. The log file is only opened when file logging is enabled.
- Fix: debug and trace messages reach the log when its level asks for them (the logger itself held them back at info).

## v2026.12.3-alpha - 2026-12-16

First alpha of the rewritten driver: tested with simulated buses, a kernel devices folder and an emulated DS2480B only, not yet with real 1-Wire hardware.

- The driver is rewritten for Linux on the Raspberry Pi (32-bit and 64-bit) and other Linux computers.
- Sensors through the kernel's 1-Wire subsystem (w1-gpio, DS2490, DS2482 with the kernel module): w1_slave with the scratchpad decoded, or the bulk conversion (therm_bulk_read) when the kernel allows it.
- The driver's own bus masters, without kernel modules: DS2482-100 and DS2482-800 I2C bridges (strong pull-up for parasite power, eight channels) and DS2480B serial adapters (search accelerator).
- DS18B20, DS18S20/DS1820, DS1822, DS1825, DS28EA00 and MAX31850 sensors; resolution 9-12 bits; the power-on value 85 C left out.
- Autodetection of the buses and the sensors, a new search every `rescan` seconds; configured sensors with index, zone, subzone, offset and GUID; GUIDs from the 1-Wire ids.
- Any measurement class (10, 60, 65, 70, 1040, 1060), unit C/K/F, CLASS1.ERROR for missing and failing sensors.
- JSON configuration (the old XML and daemon variable configuration is gone), spdlog logging, a simulated 1-Wire bus.
- VSCPRead waits for timeouts of four seconds or more too (vscp_sem_wait refuses them).
- CMake build with the VSCP code, spdlog and nlohmann/json fetched by CMake, Debian packages for amd64, arm64 and armhf, and a test with simulated buses, a kernel devices folder and an emulated DS2480B.
- docsify manual with a PDF, and a man page.
