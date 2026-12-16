// w1kernel.h
//
// 1-Wire temperature sensors through the Linux kernel's 1-Wire subsystem
// (/sys/bus/w1/devices): the w1-gpio bus of the Raspberry Pi, DS2490 USB
// adapters (ds2490 module), DS2482 I2C bridges (ds2482 module) and the other
// bus masters the kernel has.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman, the VSCP project <info@vscp.org>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//

#if !defined(VSCP_W1KERNEL_H__INCLUDED_)
#define VSCP_W1KERNEL_H__INCLUDED_

#include <string>
#include <vector>

#include "onewire.h"

#define W1_KERNEL_DEFAULT_PATH "/sys/bus/w1/devices"

class CW1Kernel {
public:
  CW1Kernel(void);

  /*!
    Use the kernel's 1-Wire devices.
    @param path The devices folder (/sys/bus/w1/devices)
    @param errmsg Set on an error
    @return true if the folder is there
  */
  bool open(const std::string &path, std::string &errmsg);

  const std::string &getPath(void) const { return m_path; }

  // The bus masters (w1_bus_master1, ...)
  std::vector<std::string> listMasters(void) const;

  // The devices the kernel has found (ROM ids, "28-00080192afa8")
  std::vector<owrom_t> listDevices(void) const;

  /*!
    Start a conversion on all sensors of all buses at once (therm_bulk_read,
    kernel 5.10 and later) and wait until it is done (at most 1.5 s).
    @return false if the kernel has no bulk read or it is not allowed (the
      sensors then convert one by one when they are read)
  */
  bool convertAll(void);

  /*!
    Read a temperature sensor. After convertAll() the result of the bulk
    conversion is read (the temperature file); otherwise w1_slave, which
    makes the kernel do a conversion of this sensor.
    @param rom The sensor
    @param bBulk convertAll() was done
    @param celsius The temperature
    @param errmsg Set when there is no temperature
    @return true on success
  */
  bool readTemperature(const owrom_t &rom, bool bBulk, double &celsius, std::string &errmsg);

  /*!
    Set the resolution of a sensor (9-12 bits) through the kernel (needs
    write access to the resolution file).
  */
  bool setResolution(const owrom_t &rom, int resolution, std::string &errmsg);

  /*!
    Parse the kernel's w1_slave file of a temperature sensor.
    @param family Family code of the sensor
    @param text The file
    @param celsius The temperature
    @param errmsg Set when there is no temperature
    @return true on success
  */
  static bool parseW1Slave(uint8_t family, const std::string &text, double &celsius, std::string &errmsg);

private:
  std::string m_path;
};

#endif
