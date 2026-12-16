% VSCPL2DRV-WIRE1(1) VSCP Level II driver
% Åke Hedman, Grodans Paradis AB
% December 2026

# NAME

vscpl2drv-wire1 - VSCP Level II driver for 1-Wire temperature sensors

# SYNOPSIS

**libvscpl2drv-wire1.so**

A VSCP Level II driver. It is loaded by the VSCP daemon (**vscpd**(8)), VSCP Works or any other program that uses the VSCP Level II driver API, and is configured with the JSON configuration file described below. The path of the configuration file is given to the driver when it is opened (**path-config** in the daemon's driver configuration).

# DESCRIPTION

The driver reads 1-Wire temperature sensors (DS18B20, DS18S20/DS1820, DS1822, DS1825, MAX31850 thermocouple converters, DS28EA00) on a Raspberry Pi (32-bit or 64-bit) or any other Linux computer, and every **interval** seconds sends the temperature of each sensor as a VSCP measurement event (CLASS1.MEASUREMENT temperature by default) in the configured **unit**.

The sensors are reached through

* the kernel's 1-Wire subsystem (*/sys/bus/w1/devices*): the w1-gpio bus of the Raspberry Pi, DS2490 USB adapters (DS9490R), DS2482 I2C bridges with the kernel's ds2482 module, and the other bus masters of the kernel; or
* the driver's own bus masters, without kernel modules: DS2482-100 and DS2482-800 I2C bridges through */dev/i2c-N*, and DS2480B serial adapters (DS9097U, LinkUSB and other serial or USB serial adapters) through a serial port.

With no **buses** in the configuration the driver uses the kernel's buses, and on a Raspberry Pi looks for DS2482 bridges on */dev/i2c-1*. It searches every bus for sensors when it starts and every **rescan** seconds, and with **autodetect** on uses every temperature sensor it finds, with the first free sensor index. Sensors listed in **sensors** have their own index, zone, subzone, offset and GUID.

A sensor that fails **error-count** readings in a row (CRC errors, no answer, a thermocouple fault), and a sensor in **sensors** that is on no bus, is reported once with CLASS1.ERROR hardware error (class 1, type 13) with the sensor's index, zone and subzone in data bytes 0-2.

# CONFIGURATION

```json
{
    "debug" : false,
    "write" : false,
    "rx-filter" : "0,0,0,-,0,0,0,-",
    "max-queue-size" : 32000,
    "interval" : 30,
    "unit" : "C",
    "vscp-class" : 10,
    "coding" : "float",
    "index" : 0,
    "zone" : 0,
    "subzone" : 0,
    "autodetect" : true,
    "guid-from-id" : false,
    "resolution" : 0,
    "rescan" : 60,
    "error-count" : 3,
    "report-errors" : true,
    "buses" : [
    ],
    "sensors" : [
    ],
    "logging" : {
      "console-enable-log": false,
      "console-log-level" : "info",
      "console-pattern" : "[vscpl2drv-wire1 %c] [%^%l%$] %v",
      "file-enable-log": true,
      "file-log-level" : "info",
      "file-pattern" : "[vscpl2drv-wire1 %c] [%^%l%$] %v",
      "file-path" : "/var/log/vscp/vscpl2drv-wire1.log",
      "file-max-size" : 5242880,
      "file-max-files" : 7
    }
}
```

**interval**
:   Seconds between readings (at least 1). Default 30.

**unit**
:   C, K or F (or 1, 0, 2). Classes 60, 65 and 70 always use Kelvin.

**vscp-class**
:   10 (CLASS1.MEASUREMENT, default), 60, 65, 70, 1040 or 1060.

**coding**
:   Data coding of CLASS1.MEASUREMENT: float (default), string or normalized.

**index**, **zone**, **subzone**
:   First sensor index of the sensors found, and their zone and subzone.

**autodetect**
:   Use the sensors found that are not in **sensors**. Default true.

**guid-from-id**
:   Send each sensor's events with a GUID made from its 1-Wire id (FF:FF:FF:FF:FF:FF:FF:FF + the id). Default false: the driver's GUID.

**resolution**
:   9-12 bits for DS18B20 type sensors, or 0 (default) to leave them as they are.

**rescan**
:   Seconds between searches for new sensors. 0: at start only. Default 60.

**error-count**
:   Failed readings in a row before an error is reported. Default 3.

**report-errors**
:   Send CLASS1.ERROR. Default true.

**autodetect-i2c**
:   I2C buses to look for DS2482 bridges on when **buses** is empty. Default: */dev/i2c-1* on a Raspberry Pi, none elsewhere.

**buses**
:   The buses: **type** kernel (**path**), ds2482 (**device**, **address** or "auto", **channels**), ds2480b (**device**) or simulate (**sensors**: **id**, **temperature**, ...).

**sensors**
:   **id** ("28-00080192afa8"), **name**, **index**, **zone**, **subzone**, **offset**, **guid**, **enable**.

**debug**, **rx-filter**, **max-queue-size**, **write**, **logging**
:   As for all VSCP Level II drivers.

# EXAMPLES

A DS2482-800 on the Raspberry Pi header and a USB serial adapter:

    "buses" : [
      { "type" : "ds2482", "device" : "/dev/i2c-1", "address" : "0x18" },
      { "type" : "ds2480b", "device" : "/dev/ttyUSB0" }
    ]

# FILES

*/var/lib/vscp/drivers/level2/libvscpl2drv-wire1.so*
:   The driver.

*/usr/local/share/vscpl2drv-wire1/wire1.json*
:   Sample configuration.

*/sys/bus/w1/devices*
:   The kernel's 1-Wire devices (add **dtoverlay=w1-gpio** to */boot/firmware/config.txt* on the Raspberry Pi).

# SEE ALSO

**vscpd**(8), **vscpl2drv-rpimax6675**(1)

The source code and the full documentation: <https://github.com/grodansparadis/vscpl2drv-wire1> and <https://grodansparadis.github.io/vscpl2drv-wire1>

The VSCP specification: <https://grodansparadis.github.io/vscp-doc-spec>

# COPYRIGHT

Copyright 2000-2026 Åke Hedman, Grodans Paradis AB. See the LICENSE file of the driver.
