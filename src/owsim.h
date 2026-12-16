// owsim.h
//
// A simulated 1-Wire bus with temperature sensors, for trying a
// configuration without hardware and for the tests. The devices are
// simulated bit by bit, so the search, Match ROM and scratchpad code of the
// driver is the same as on a real bus.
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

#if !defined(VSCP_OWSIM_H__INCLUDED_)
#define VSCP_OWSIM_H__INCLUDED_

#include <mutex>
#include <string>
#include <vector>

#include "onewire.h"

// A simulated temperature sensor
class CSimDevice {
public:
  CSimDevice(const owrom_t &rom, double temperature);

  owrom_t m_rom;
  double m_temperature;  // Degrees C
  bool m_bParasite;      // Parasite powered (Read Power Supply answers 0)
  bool m_bCrcError;      // The scratchpad has a wrong CRC
  bool m_bPowerOn;       // The next conversion gives the power-on value 85 C
  bool m_bThermocouple;  // A MAX31850 (family 0x3B)
  bool m_bFault;         // MAX31850: thermocouple not connected
  bool m_bPresent;       // On the bus
  int m_resolution;      // 9-12 bits (DS18B20 type)
  int m_conversions;     // Number of conversions done
  uint8_t m_th, m_tl;    // Alarm registers

  void busReset(void);
  // The bit the device puts on the line in a read slot (1 = released)
  uint8_t output(void) const;
  // The device sees the line value of a time slot
  void consume(uint8_t line);

  // The scratchpad (9 bytes with CRC)
  void scratchpad(uint8_t *sp) const;

private:
  enum class state { IDLE, ROMCMD, SEARCH, MATCH, OUTPUT, FUNC, WRITESP, CONVERT, POWER };
  state m_state;
  int m_bit;           // Bit counter in the state
  int m_searchStep;    // 0 bit, 1 complement, 2 direction
  uint8_t m_byte;      // Byte being received
  std::vector<uint8_t> m_out; // Bytes being sent
  std::vector<uint8_t> m_in;  // Bytes received (Write Scratchpad)
  double m_converted;  // Temperature of the last conversion
  bool m_bConverted;

  uint8_t romBit(int n) const { return (m_rom[n / 8] >> (n % 8)) & 1; }
  void command(uint8_t cmd);
  void function(uint8_t cmd);
};

// The simulated bus
class CSimBus : public COwMaster {
public:
  CSimBus(const std::string &name = "simulated bus");
  virtual ~CSimBus(void);

  // Add a device (the bus owns it)
  CSimDevice *addDevice(const owrom_t &rom, double temperature);

  // The device with a ROM, or NULL
  CSimDevice *findDevice(const owrom_t &rom);

  // Set a sensor's temperature (thread safe)
  void setTemperature(const owrom_t &rom, double temperature);

  virtual std::string name(void) const { return m_name; }
  virtual bool reset(bool &presence);
  virtual bool touchBit(uint8_t in, uint8_t &out);
  virtual bool writeByte(uint8_t b, bool bStrongPullup = false);
  virtual bool canStrongPullup(void) const { return true; }

  // Number of strong pull-ups done (tests)
  int m_strongPullups;

private:
  std::string m_name;
  std::vector<CSimDevice *> m_devices;
  std::mutex m_mutex;
};

#endif
