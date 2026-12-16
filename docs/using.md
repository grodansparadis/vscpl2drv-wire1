# Events and wiring

## Wiring

All 1-Wire devices on a bus are connected in parallel: data (DQ) to data and ground to ground. The data line needs a pull-up resistor to the supply (4.7 kΩ to 3.3 V on a Raspberry Pi GPIO pin; DS2482 and DS2480B adapters have their own pull-up). See [Install the driver](./install.md) for the Raspberry Pi pins.

* **External power**: VDD of each sensor to 3.3 V or 5 V (5 V only with a level-shifting bus master, not on a Raspberry Pi GPIO pin). The most reliable way, and the only one for a DS2480B adapter.
* **Parasite power**: VDD to ground, the sensor takes its power from the data line. During a conversion the bus master must hold the line high with a strong pull-up. The driver finds parasite powered sensors (Read Power Supply) and uses the strong pull-up of a DS2482. The kernel does the same on its buses.
* Use a star or a line with short stubs, twisted pair cable (for example one pair of a network cable for data and ground), and keep the total length under 100 m. Long buses work better with a DS2482 (active pull-up) than with a GPIO pin.

The MAX31850 has a thermocouple input; the other sensors measure their own temperature (-55 to +125 °C).

## Measurement events

Every `interval` seconds the driver sends one event per sensor, with the type temperature (6). The class and its data depend on `vscp-class`:

| `vscp-class` | Class | Data |
|--------------|-------|------|
| 10 (default) | [CLASS1.MEASUREMENT](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement) | Byte 0: coding, unit and sensor index (0-7). Bytes 1-: the value as a float, a string or a normalized integer (`coding`). |
| 60 | [CLASS1.MEASUREMENT64](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement64) | The value in Kelvin as a double. |
| 65 | [CLASS1.MEASUREZONE](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurezone) | Byte 0: index, byte 1: zone, byte 2: subzone, bytes 3-: the value in Kelvin as a normalized integer. |
| 70 | [CLASS1.MEASUREMENT32](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement32) | The value in Kelvin as a float. |
| 1040 | [CLASS2.MEASUREMENT_STR](https://grodansparadis.github.io/vscp-doc-spec/#/./class2.measurement_str) | Byte 0: index, byte 1: zone, byte 2: subzone, byte 3: unit, bytes 4-: the value as a string. |
| 1060 | [CLASS2.MEASUREMENT_FLOAT](https://grodansparadis.github.io/vscp-doc-spec/#/./class2.measurement_float) | Byte 0: index, byte 1: zone, byte 2: subzone, byte 3: unit, bytes 4-11: the value as a double. |

The unit codes are 0 Kelvin, 1 Celsius and 2 Fahrenheit. All multi-byte values are sent MSB first.

CLASS1.MEASUREMENT has room for sensor index 0-7 only (the three lowest bits are used). With more than eight sensors, give each sensor its own GUID (`guid-from-id` or `guid`), or use class 65, 1040 or 1060, which have a whole byte for the index and also carry zone and subzone.

### Examples

21.5 °C from sensor 0 as CLASS1.MEASUREMENT with float coding (the default):

```
class 10, type 6, data A1,41,AC,00,00
```

0xA1 is float coding (101), Celsius (01) and sensor index 0 (000). 0x41AC0000 is 21.5.

The same as CLASS2.MEASUREMENT_FLOAT with index 3, zone 1 and subzone 2:

```
class 1060, type 6, data 03,01,02,01,40,35,80,00,00,00,00,00
```

### The power-on value

A DS18B20 that has lost its power for a moment reads 85 °C (its power-on value) until it has converted again. The driver leaves out an 85 °C first reading of a sensor and sends the next one. A later 85 °C is a real temperature and is sent.

## Error events

The driver sends [CLASS1.ERROR](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.error), type 13 (hardware error), once when

* a sensor in `sensors` is not on any bus when the driver starts;
* a sensor fails `error-count` readings in a row: it does not answer (removed, a broken wire), every reading has a CRC error (noise, a long or badly terminated cable), or a MAX31850's thermocouple is open or shorted.

| Byte | Content |
|------|---------|
| 0 | Sensor index |
| 1 | Zone |
| 2 | Subzone |

No temperature is sent for the sensor while the error lasts. When the sensor works again, the readings start again (and the log says so). Turn the error events off with `"report-errors" : false`; the log still has the errors.

## Events to the driver

The driver acts on no events from the host.

[filename](./bottom-copyright.md ':include')
