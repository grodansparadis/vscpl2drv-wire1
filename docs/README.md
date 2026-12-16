# vscpl2drv-wire1

<img src="images/logo_100.png" alt="VSCP logo" width="100">

**vscpl2drv-wire1** is a VSCP Level II driver that reads 1-Wire temperature sensors and sends the temperatures as VSCP measurement events.

* Raspberry Pi with 32-bit (armhf) or 64-bit (arm64) Raspberry Pi OS, and any other Linux computer.
* The sensors are reached through
  * the **Linux kernel's 1-Wire support**: the 1-Wire bus on a GPIO pin of the Raspberry Pi (w1-gpio), DS2490 USB adapters (DS9490R) and DS2482 I2C bridges with the kernel's modules, and the other bus masters the kernel has; or
  * the driver's **own 1-Wire bus masters**, without kernel modules: **DS2482-100** and **DS2482-800** I2C bridges and **DS2480B** serial adapters (DS9097U, LinkUSB and other serial or USB serial adapters).
* Sensors: DS18B20, DS18S20/DS1820, DS1822, DS1825, DS28EA00 and MAX31850 thermocouple converters.
* Finds the buses and the sensors by itself, also sensors added while it runs.
* Reports at the interval you set, in Celsius, Kelvin or Fahrenheit.
* Any measurement class: CLASS1.MEASUREMENT (float, string or normalized integer), CLASS1.MEASUREMENT32/64, CLASS1.MEASUREZONE, CLASS2.MEASUREMENT_FLOAT or CLASS2.MEASUREMENT_STR.
* Sensor index, zone, subzone, calibration offset and GUID per sensor, or a GUID made from the sensor's 1-Wire id.
* A sensor that stops answering, a CRC error that does not go away or a thermocouple fault is reported with CLASS1.ERROR.
* No library (owfs, libusb) and no root rights are needed.

The driver is loaded by the [VSCP daemon](https://github.com/grodansparadis/vscp), [VSCP Works](https://github.com/grodansparadis/vscp-works-qt) or any other program that uses the [VSCP Level II driver API](https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_driver_interfaces).

* Driver version: ${/var/driver-name} ${/var/document-version}
* Document created: ${/var/creation-time}
* Source code: [GitHub](https://github.com/grodansparadis/vscpl2drv-wire1)
* Manual as PDF: [vscpl2drv-wire1.pdf](https://github.com/grodansparadis/vscpl2drv-wire1/releases/download/docs-latest/vscpl2drv-wire1.pdf)

## 1-Wire

1-Wire is a bus for small sensors with one data line and ground. Each device has a unique 64-bit id (a family code, a 48-bit serial number and a CRC), so many sensors can share the bus, and the driver finds them with the 1-Wire search. The Linux kernel names a sensor by its id, for example **28-00080192afa8**: family 0x28 (DS18B20) and the serial number. The driver uses the same names.

The sensors convert a temperature in up to 750 ms (12 bits, 0.0625 °C steps). The driver starts the conversion on all sensors of a bus at once and then reads them one by one.

## Which bus master?

| Bus master | How | Notes |
|------------|-----|-------|
| GPIO pin of the Raspberry Pi | Kernel (`dtoverlay=w1-gpio`) | The simplest: a sensor and a 4.7 kΩ resistor. Timing is done in software. |
| DS2490 USB adapter (DS9490R) | Kernel (the ds2490 module loads by itself) | Plug and play on any Linux computer. |
| DS2482-100/-800 I2C bridge | The driver, or the kernel | Hardware timing and a strong pull-up for parasite power. The -800 has eight buses. |
| DS2480B serial adapter (DS9097U, LinkUSB) | The driver | A serial port or a USB serial adapter. Sensors must be externally powered. |

[filename](./bottom-copyright.md ':include')
