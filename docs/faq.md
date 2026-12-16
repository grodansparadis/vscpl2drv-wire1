# FAQ

## The driver does not start: "No 1-Wire bus found"

The kernel has no 1-Wire bus master and no adapter was found. On a Raspberry Pi add `dtoverlay=w1-gpio` to */boot/firmware/config.txt* and reboot, or set the adapter in [buses](./configure.md#buses). `ls /sys/bus/w1/devices` shows the kernel's buses (`w1_bus_master1`) and sensors.

## The kernel's bus is there, but no sensors

`ls /sys/bus/w1/devices` shows only `w1_bus_master1`: the kernel does not see the sensors. Check the pull-up resistor (4.7 kΩ from data to 3.3 V) and the wiring. A sensor with VDD and GND swapped gets hot.

## Readings take long on the kernel's bus

The kernel converts the sensors one by one when the driver reads them (750 ms each), unless the driver may start all conversions at once (the bulk read, which needs root). With many sensors set `resolution` lower or `interval` longer, run the driver as root, or use a DS2482.

## CRC errors and sensors that come and go

Noise on the bus: a long cable, long stubs or no twisted pair. Use a lower pull-up resistor (2.2 kΩ) on a GPIO bus, power the sensors from VDD, or use a DS2482 with its active pull-up. `error-count` keeps single bad readings out of the error events.

## The temperature is 85 °C

The power-on value: the sensor lost its power (a parasite powered sensor without enough pull-up, a bad VDD wire). The driver leaves out the first 85 °C reading of a sensor; if it keeps coming, check the power.

## "is used by a kernel driver (ds2482)"

The kernel's ds2482 module drives the bridge. The sensors are read through the kernel's bus then: remove the DS2482 from `buses`, or remove the kernel's device to let the driver drive it.

## "No DS2480B answers on /dev/ttyUSB0"

Check the serial port (`ls -l /dev/serial/by-id/`) and that the user is in the **dialout** group. Some cheap USB serial adapters labelled 1-Wire use a plain UART and not a DS2480B: they do not work with this driver.

## Parasite powered sensors on a DS2480B

The driver does not give the strong pull-up on a DS2480B: power the sensors from VDD.

## Are DS2490 USB adapters supported?

Yes, through the kernel, which has a driver for them (ds2490). Plug the adapter in and the sensors show up on the kernel's bus.

## Can I use other 1-Wire devices (DS2408, DS2413, DS2438)?

Not yet: the driver reads temperature sensors only, and logs the other devices it finds.

## Does it work on other computers than the Raspberry Pi?

Yes, on any Linux computer: with a DS2490 USB adapter, a DS2480B serial adapter, or a DS2482 on an I2C bus.

## Where do I find the VSCP level II driver API specification?

[Here](https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_driver_interfaces).

## Which license is used?

The driver code is released under the MIT license. The documentation is licensed under Creative Commons BY 4.0.

[filename](./bottom-copyright.md ':include')
