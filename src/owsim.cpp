// owsim.cpp
//
// A simulated 1-Wire bus with temperature sensors. See owsim.h.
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

#include <cmath>
#include <string.h>

#include "owsim.h"

///////////////////////////////////////////////////////////////////////////////
//                               CSimDevice
///////////////////////////////////////////////////////////////////////////////

CSimDevice::CSimDevice(const owrom_t &rom, double temperature)
{
  m_rom           = rom;
  m_temperature   = temperature;
  m_bParasite     = false;
  m_bCrcError     = false;
  m_bPowerOn      = false;
  m_bThermocouple = false;
  m_bFault        = false;
  m_bPresent      = true;
  m_resolution    = 12;
  m_conversions   = 0;
  m_th            = 0x4B;
  m_tl            = 0x46;
  m_state         = state::IDLE;
  m_bit           = 0;
  m_searchStep    = 0;
  m_byte          = 0;
  m_converted     = 85.0; // The power-on value until the first conversion
  m_bConverted    = false;
}

void
CSimDevice::busReset(void)
{
  m_state = m_bPresent ? state::ROMCMD : state::IDLE;
  m_bit   = 0;
  m_byte  = 0;
  m_out.clear();
  m_in.clear();
}

uint8_t
CSimDevice::output(void) const
{
  switch (m_state) {
    case state::SEARCH:
      if (0 == m_searchStep) {
        return romBit(m_bit);
      }
      if (1 == m_searchStep) {
        return romBit(m_bit) ? 0 : 1;
      }
      return 1;
    case state::OUTPUT:
      if (static_cast<size_t>(m_bit / 8) < m_out.size()) {
        return (m_out[m_bit / 8] >> (m_bit % 8)) & 1;
      }
      return 1;
    case state::POWER:
      return m_bParasite ? 0 : 1;
    default:
      return 1; // Released (also: a conversion is done at once)
  }
}

void
CSimDevice::command(uint8_t cmd)
{
  m_bit = 0;
  switch (cmd) {
    case OW_CMD_SEARCH_ROM:
      m_state      = state::SEARCH;
      m_searchStep = 0;
      break;
    case OW_CMD_MATCH_ROM:
      m_state = state::MATCH;
      break;
    case OW_CMD_SKIP_ROM:
      m_state = state::FUNC;
      break;
    case OW_CMD_READ_ROM:
      m_state = state::OUTPUT;
      m_out.assign(m_rom.begin(), m_rom.end());
      break;
    default:
      m_state = state::IDLE;
      break;
  }
}

void
CSimDevice::function(uint8_t cmd)
{
  m_bit = 0;
  switch (cmd) {
    case OW_CMD_CONVERT_T:
      m_conversions++;
      if (m_bPowerOn) {
        m_bPowerOn  = false; // As after a brown-out: the conversion did not happen
        m_converted = 85.0;
      }
      else {
        m_converted = m_temperature;
      }
      m_bConverted = true;
      m_state      = state::CONVERT;
      break;
    case OW_CMD_READ_SCRATCHPAD: {
      uint8_t sp[9];
      scratchpad(sp);
      m_out.assign(sp, sp + 9);
      m_state = state::OUTPUT;
      break;
    }
    case OW_CMD_WRITE_SCRATCHPAD:
      m_in.clear();
      m_state = state::WRITESP;
      break;
    case OW_CMD_READ_POWER:
      m_state = state::POWER;
      break;
    default:
      m_state = state::IDLE;
      break;
  }
}

void
CSimDevice::consume(uint8_t line)
{
  switch (m_state) {

    case state::ROMCMD:
    case state::FUNC:
    case state::WRITESP:
      if (line) {
        m_byte |= static_cast<uint8_t>(1 << m_bit);
      }
      if (++m_bit < 8) {
        return;
      }
      if (state::ROMCMD == m_state) {
        uint8_t b = m_byte;
        m_byte    = 0;
        command(b);
      }
      else if (state::FUNC == m_state) {
        uint8_t b = m_byte;
        m_byte    = 0;
        function(b);
      }
      else {
        m_in.push_back(m_byte);
        m_byte = 0;
        m_bit  = 0;
        if (3 == m_in.size()) {
          m_th = m_in[0];
          m_tl = m_in[1];
          if (!m_bThermocouple && (0x10 != m_rom[0])) {
            m_resolution = 9 + ((m_in[2] >> 5) & 3);
          }
          m_state = state::IDLE;
        }
      }
      return;

    case state::SEARCH:
      if (m_searchStep < 2) {
        m_searchStep++;
        return;
      }
      // The direction the master took: devices with the other bit leave
      if (line != romBit(m_bit)) {
        m_state = state::IDLE;
        return;
      }
      m_searchStep = 0;
      if (++m_bit == 64) {
        m_state = state::FUNC;
        m_bit   = 0;
        m_byte  = 0;
      }
      return;

    case state::MATCH:
      if (line != romBit(m_bit)) {
        m_state = state::IDLE;
        return;
      }
      if (++m_bit == 64) {
        m_state = state::FUNC;
        m_bit   = 0;
        m_byte  = 0;
      }
      return;

    case state::OUTPUT:
      m_bit++;
      return;

    default:
      return;
  }
}

void
CSimDevice::scratchpad(uint8_t *sp) const
{
  memset(sp, 0xFF, 9);
  double t = m_converted;

  if (0x10 == m_rom[0]) {
    // DS18S20: half degrees, and the count registers
    int raw         = static_cast<int>(std::lround(t * 2));
    int tempRead    = static_cast<int16_t>(raw & ~1) / 2;
    int remain      = 16 - static_cast<int>(std::lround((t - tempRead + 0.25) * 16));
    remain          = (remain < 0) ? 0 : ((remain > 16) ? 16 : remain);
    sp[0]           = static_cast<uint8_t>(raw & 0xFF);
    sp[1]           = static_cast<uint8_t>((raw >> 8) & 0xFF);
    sp[2]           = m_th;
    sp[3]           = m_tl;
    sp[6]           = static_cast<uint8_t>(remain);
    sp[7]           = 0x10;
  }
  else if (m_bThermocouple) {
    // MAX31850: 14-bit thermocouple temperature, bit 0 fault
    int raw = static_cast<int>(std::lround(t * 4)) << 2;
    if (m_bFault) {
      raw |= 1;
    }
    sp[0] = static_cast<uint8_t>(raw & 0xFF);
    sp[1] = static_cast<uint8_t>((raw >> 8) & 0xFF);
    sp[2] = m_bFault ? 0x01 : 0x00; // Cold junction (0) and the open circuit bit
    sp[3] = 0x19;
    sp[4] = 0xF0;
  }
  else {
    // DS18B20 type: 1/16 degree, the low bits are undefined (here 0) below
    // 12 bits
    int raw = static_cast<int>(std::lround(t * 16));
    raw &= ~((1 << (12 - m_resolution)) - 1);
    sp[0] = static_cast<uint8_t>(raw & 0xFF);
    sp[1] = static_cast<uint8_t>((raw >> 8) & 0xFF);
    sp[2] = m_th;
    sp[3] = m_tl;
    sp[4] = static_cast<uint8_t>(((m_resolution - 9) << 5) | 0x1F);
    sp[6] = 0x0C;
    sp[7] = 0x10;
  }

  sp[8] = owCrc8(sp, 8);
  if (m_bCrcError) {
    sp[8] ^= 0x5A;
  }
}

///////////////////////////////////////////////////////////////////////////////
//                                 CSimBus
///////////////////////////////////////////////////////////////////////////////

CSimBus::CSimBus(const std::string &name)
{
  m_name          = name;
  m_strongPullups = 0;
}

CSimBus::~CSimBus(void)
{
  for (CSimDevice *p : m_devices) {
    delete p;
  }
}

CSimDevice *
CSimBus::addDevice(const owrom_t &rom, double temperature)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  CSimDevice *p = new CSimDevice(rom, temperature);
  m_devices.push_back(p);
  return p;
}

CSimDevice *
CSimBus::findDevice(const owrom_t &rom)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  for (CSimDevice *p : m_devices) {
    if (p->m_rom == rom) {
      return p;
    }
  }
  return NULL;
}

void
CSimBus::setTemperature(const owrom_t &rom, double temperature)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  for (CSimDevice *p : m_devices) {
    if (p->m_rom == rom) {
      p->m_temperature = temperature;
    }
  }
}

bool
CSimBus::reset(bool &presence)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  presence = false;
  for (CSimDevice *p : m_devices) {
    p->busReset();
    if (p->m_bPresent) {
      presence = true;
    }
  }
  return true;
}

bool
CSimBus::touchBit(uint8_t in, uint8_t &out)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  // Wired AND: a device pulls the line low in a read slot
  uint8_t line = in ? 1 : 0;
  if (line) {
    for (CSimDevice *p : m_devices) {
      if (!p->output()) {
        line = 0;
      }
    }
  }
  for (CSimDevice *p : m_devices) {
    p->consume(line);
  }
  out = line;
  return true;
}

bool
CSimBus::writeByte(uint8_t b, bool bStrongPullup)
{
  if (bStrongPullup) {
    m_strongPullups++;
  }
  return COwMaster::writeByte(b, false);
}
