# Configure the driver

The driver is configured with a JSON file, or a JSON string given to the driver in place of the path to the file. Sample files are in the *resources/* folder of the repository, and */usr/local/share/vscpl2drv-wire1/wire1.json* is installed with the driver.

## Adding the driver to the VSCP daemon

Add the driver to the level II driver section of the VSCP daemon configuration file (default */etc/vscp/vscpd.json*):

```json
"drivers" : {
  "level2" : [
    {
      "enable" : true,
      "name" : "1-wire",
      "path-driver" : "/var/lib/vscp/drivers/level2/libvscpl2drv-wire1.so",
      "path-config" : "/etc/vscp/wire1.json",
      "guid" : "FF:FF:FF:FF:FF:FF:FF:FC:88:99:AA:BB:CC:DD:EE:02"
    }
  ]
}
```

| Option | Description |
|--------|-------------|
| `enable` | The driver is loaded if `true`. |
| `name` | A name of your choice for the driver instance. |
| `path-driver` | Path to the driver. |
| `path-config` | Path to the driver configuration file (described below). |
| `guid` | GUID of the driver instance. The measurement events carry it, unless the sensors have their own (`guid-from-id`, `guid`). |

## The configuration file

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

With the sample file the driver finds the buses and the sensors by itself and reports every sensor every 30 seconds in Celsius.

### Readings

| Option | Default | Description |
|--------|---------|-------------|
| `interval` | 30 | Seconds between the readings. Decimals are allowed; the least is 1 (a conversion takes up to 750 ms). |
| `unit` | `"C"` | `"C"` Celsius, `"K"` Kelvin or `"F"` Fahrenheit. The VSCP unit codes 1, 0 and 2 also work. |
| `vscp-class` | 10 | Class of the measurement events, see [Events](./using.md#measurement-events). |
| `coding` | `"float"` | Data coding of CLASS1.MEASUREMENT: `"float"`, `"string"` or `"normalized"`. |
| `resolution` | 0 | 9, 10, 11 or 12 bits for DS18B20, DS1822, DS1825 and DS28EA00 sensors (0.5, 0.25, 0.125 or 0.0625 °C; 94, 188, 375 or 750 ms). 0 leaves the sensors as they are (12 bits from the factory). It is set each time a sensor is found, and not stored in the sensor's EEPROM. |

Classes 60, 65 and 70 have no unit field: they always carry Kelvin, the standard unit, whatever `unit` says.

### Finding the sensors

| Option | Default | Description |
|--------|---------|-------------|
| `autodetect` | true | Use the temperature sensors found that are not in `sensors`. With false only the sensors in `sensors` are used. |
| `index` | 0 | Sensor index of the first sensor found. The next ones get the next free indexes. |
| `zone`, `subzone` | 0 | Zone and subzone of the sensors found. |
| `rescan` | 60 | Seconds between searches for new sensors on the buses. 0: only when the driver starts. |
| `autodetect-i2c` | Raspberry Pi: `["/dev/i2c-1"]`, else `[]` | The I2C buses to look for DS2482 bridges on (addresses 0x18-0x1F) when `buses` is empty. |

The sensors are found in the order of the 1-Wire search, which is the same every time for the same sensors, and the log tells which sensor got which index. A sensor that is added later gets the next free index. To keep the indexes when sensors are added or removed, list the sensors in `sensors`.

Other 1-Wire devices (switches, counters, EEPROMs) are logged once and left alone.

### Buses

With no `buses` (or an empty list) the driver uses the kernel's 1-Wire buses if there are any, and looks for DS2482 bridges on the buses in `autodetect-i2c`. Serial ports are never opened unless they are configured. To set the buses:

```json
"buses" : [
  { "type" : "kernel" },
  { "type" : "ds2482", "device" : "/dev/i2c-1", "address" : "0x18" },
  { "type" : "ds2482", "device" : "/dev/i2c-1", "address" : "0x1C", "channels" : [ 0, 1, 2 ] },
  { "type" : "ds2480b", "device" : "/dev/serial/by-id/usb-FTDI_..." }
]
```

| `type` | Option | Default | Description |
|--------|--------|---------|-------------|
| `kernel` | `path` | `/sys/bus/w1/devices` | The kernel's 1-Wire devices: all its buses (w1-gpio, DS2490, DS2482 with the kernel module and others). |
| `ds2482` | `device` | `/dev/i2c-1` | The I2C bus. |
| | `address` | `"auto"` | I2C address, `"0x18"`-`"0x1F"` or a number. `"auto"` uses every DS2482 found on the bus. |
| | `channels` | all | The 1-Wire channels of a DS2482-800 to use (0-7). A DS2482-100 has channel 0. |
| `ds2480b` | `device` | `/dev/ttyUSB0` | The serial port of the adapter. |
| `simulate` | `name`, `sensors` | | A simulated bus, see below. |

Each bus has a `name` in the log and can be left out with `"enable" : false`. Each bus is read by its own thread, so a slow bus does not hold up the others.

The driver does not start if it has no bus. It starts with buses but no sensors, and uses the sensors when they are connected (at the next `rescan`).

### Sensors

Sensors listed in `sensors` keep their settings, on whatever bus they are:

```json
"sensors" : [
  { "id" : "28-00080192afa8", "name" : "outdoor", "index" : 0, "zone" : 1, "subzone" : 0, "offset" : -0.3 },
  { "id" : "28-0316a2794bff", "name" : "boiler", "index" : 1, "zone" : 1, "subzone" : 1 },
  { "id" : "3b-0000001a2b3c", "name" : "flue gas", "index" : 2, "guid" : "FF:FF:FF:FF:FF:FF:FF:FC:88:99:AA:BB:CC:DD:EE:10" }
]
```

| Option | Default | Description |
|--------|---------|-------------|
| `id` | (required) | The sensor's 1-Wire id as the kernel names it (`ls /sys/bus/w1/devices`, or the driver's log). |
| `name` | the id | Name in the log. |
| `index` | `index` | Sensor index of the events. |
| `zone`, `subzone` | `zone`, `subzone` | Zone and subzone of the events. |
| `offset` | 0 | Degrees Celsius added to every reading, to calibrate the sensor. |
| `guid` | | The GUID of the sensor's events. |
| `enable` | true | Set to false to leave the sensor out. |

A listed sensor that is on no bus is reported with CLASS1.ERROR when the driver starts.

### GUIDs

The events carry the driver's GUID (from the daemon's configuration), unless:

* the sensor has its own `guid`, or
* `guid-from-id` is true: each sensor's events carry the GUID made from its 1-Wire id, as the [VSCP specification](https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_globally_unique_identifiers) gives it: FF:FF:FF:FF:FF:FF:FF:FF, then the family code, the serial number (MSB first) and the CRC. Sensor 28-00080192afa8 then sends with FF:FF:FF:FF:FF:FF:FF:FF:28:00:08:01:92:AF:A8:*crc*.

With a GUID per sensor, any number of sensors can use CLASS1.MEASUREMENT, which has sensor index 0-7 only.

### Errors

| Option | Default | Description |
|--------|---------|-------------|
| `report-errors` | true | Send [CLASS1.ERROR](./using.md#error-events) for sensors that fail. |
| `error-count` | 3 | Failed readings in a row (CRC errors, no answer, a thermocouple fault) before a sensor is reported. One bad reading on a long cable is not reported. |

### Simulated buses

For tests without hardware, a bus can be simulated. The sensors are simulated bit by bit, so the search and the reading are the same as on a real bus:

```json
"buses" : [
  { "type" : "simulate", "name" : "test bus", "sensors" : [
    { "id" : "28-000001a2b3c4", "temperature" : 21.5 },
    { "id" : "10-000802b4c5d6", "temperature" : -4.25, "parasite" : true },
    { "id" : "3b-000000654321", "temperature" : 512.25, "thermocouple" : true }
  ] }
]
```

A simulated sensor has `id`, `temperature` and these flags: `parasite` (parasite powered), `crc-error` (every reading has a CRC error), `power-on` (the first reading is the power-on value 85 °C), `thermocouple` (a MAX31850, family 3b), `fault` (MAX31850 thermocouple not connected), `present` (false: not on the bus), `resolution`.

### General

| Option | Default | Description |
|--------|---------|-------------|
| `debug` | false | Log every reading. |
| `write` | false | Not used: the driver has no settings that can be changed remotely. |
| `rx-filter` | all | Filter for the events from the host. The driver does not act on them. |
| `max-queue-size` | 32000 | Maximum number of events in the queues. |

### Logging

| Option | Description |
|--------|-------------|
| `console-enable-log` | Log to the console. |
| `console-log-level` | off, critical, error, warn, info, debug or trace. |
| `console-pattern` | [spdlog pattern](https://github.com/gabime/spdlog/wiki/3.-Custom-formatting). |
| `file-enable-log` | Log to a file. |
| `file-log-level` | off, critical, error, warn, info, debug or trace. |
| `file-pattern` | spdlog pattern. |
| `file-path` | The log file. The user that runs the driver must be allowed to write it. |
| `file-max-size` | Size in bytes at which the file is rotated. |
| `file-max-files` | Number of rotated files kept. |

[filename](./bottom-copyright.md ':include')
