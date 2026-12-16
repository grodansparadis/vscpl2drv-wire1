// onewire.cpp
//
// 1-Wire bus masters for the vscpl2drv-wire1 driver. See onewire.h.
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

#include <chrono>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <thread>
#include <unistd.h>

#include <linux/i2c-dev.h>
#include <sys/ioctl.h>

#include "onewire.h"

///////////////////////////////////////////////////////////////////////////////
//                               Helpers
///////////////////////////////////////////////////////////////////////////////

uint8_t
owCrc8(const uint8_t *buf, size_t len)
{
  uint8_t crc = 0;
  for (size_t i = 0; i < len; i++) {
    uint8_t b = buf[i];
    for (int j = 0; j < 8; j++) {
      uint8_t mix = (crc ^ b) & 0x01;
      crc >>= 1;
      if (mix) {
        crc ^= 0x8C;
      }
      b >>= 1;
    }
  }
  return crc;
}

std::string
owRomToString(const owrom_t &rom)
{
  char buf[32];
  snprintf(buf,
           sizeof(buf),
           "%02x-%02x%02x%02x%02x%02x%02x",
           rom[0],
           rom[6],
           rom[5],
           rom[4],
           rom[3],
           rom[2],
           rom[1]);
  return buf;
}

static int
hexValue(char c)
{
  if ((c >= '0') && (c <= '9')) {
    return c - '0';
  }
  c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  if ((c >= 'a') && (c <= 'f')) {
    return c - 'a' + 10;
  }
  return -1;
}

bool
owRomFromString(const std::string &str, owrom_t &rom)
{
  // ff-ssssssssssss
  if ((15 != str.length()) || ('-' != str[2])) {
    return false;
  }
  uint8_t bytes[7];
  std::string hex = str.substr(0, 2) + str.substr(3);
  for (int i = 0; i < 7; i++) {
    int hi = hexValue(hex[2 * i]);
    int lo = hexValue(hex[2 * i + 1]);
    if ((hi < 0) || (lo < 0)) {
      return false;
    }
    bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  rom[0] = bytes[0];
  for (int i = 1; i <= 6; i++) {
    rom[i] = bytes[7 - i]; // The serial number is written MSB first
  }
  rom[7] = owCrc8(rom.data(), 7);
  return true;
}

bool
owRomValid(const owrom_t &rom)
{
  bool bZero = true;
  for (uint8_t b : rom) {
    if (b) {
      bZero = false;
    }
  }
  return !bZero && (0 == owCrc8(rom.data(), 8));
}

std::string
owFamilyName(uint8_t family)
{
  switch (family) {
    case 0x01:
      return "DS2401/DS1990A (serial number)";
    case 0x05:
      return "DS2405 (switch)";
    case 0x10:
      return "DS18S20/DS1820";
    case 0x12:
      return "DS2406 (switch)";
    case 0x1D:
      return "DS2423 (counter)";
    case 0x20:
      return "DS2450 (A/D converter)";
    case 0x22:
      return "DS1822";
    case 0x26:
      return "DS2438 (battery monitor)";
    case 0x28:
      return "DS18B20";
    case 0x29:
      return "DS2408 (8 channel switch)";
    case 0x2D:
      return "DS2431 (EEPROM)";
    case 0x3A:
      return "DS2413 (dual switch)";
    case 0x3B:
      return "DS1825/MAX31850";
    case 0x42:
      return "DS28EA00";
    case 0x81:
      return "DS1420 (serial number)";
    default:
      return "";
  }
}

bool
owIsTemperatureFamily(uint8_t family)
{
  switch (family) {
    case 0x10:
    case 0x22:
    case 0x28:
    case 0x3B:
    case 0x42:
      return true;
    default:
      return false;
  }
}

bool
owDecodeTemperature(uint8_t family, const uint8_t *sp, double &celsius, std::string &errmsg)
{
  int16_t raw = static_cast<int16_t>(sp[0] | (sp[1] << 8));

  switch (family) {

    case 0x10: {
      // DS18S20/DS1820: 0.5 degree steps, the count registers give more
      // resolution: T = TEMP_READ - 0.25 + (COUNT_PER_C - COUNT_REMAIN) / COUNT_PER_C
      int16_t tempRead = static_cast<int16_t>(raw & ~1) / 2;
      uint8_t remain   = sp[6];
      uint8_t perC     = sp[7];
      if (perC && (remain <= perC)) {
        celsius = tempRead - 0.25 + static_cast<double>(perC - remain) / perC;
      }
      else {
        celsius = raw / 2.0;
      }
      return true;
    }

    case 0x3B:
      // Bit 7 of the configuration register is 1 on the MAX31850
      // (thermocouple) and 0 on the DS1825
      if (sp[4] & 0x80) {
        if (sp[0] & 0x01) {
          // The fault bits are in byte 2: open, short to GND, short to VDD
          if (sp[2] & 0x01) {
            errmsg = "the thermocouple is not connected";
          }
          else if (sp[2] & 0x02) {
            errmsg = "the thermocouple is shorted to GND";
          }
          else if (sp[2] & 0x04) {
            errmsg = "the thermocouple is shorted to VDD";
          }
          else {
            errmsg = "thermocouple fault";
          }
          return false;
        }
        // 14-bit thermocouple temperature in 0.25 degree steps
        celsius = (raw >> 2) * 0.25;
        return true;
      }
      // A DS1825 works as a DS18B20
      [[fallthrough]];

    case 0x22:
    case 0x28:
    case 0x42: {
      // 1/16 degree steps. The low bits are undefined below 12-bit
      // resolution (configuration register bits 5 and 6).
      int resolution = 9 + ((sp[4] >> 5) & 0x03);
      int16_t mask   = static_cast<int16_t>(~((1 << (12 - resolution)) - 1));
      celsius        = (raw & mask) / 16.0;
      return true;
    }

    default:
      errmsg = "not a temperature sensor";
      return false;
  }
}

int
owConversionTimeMs(int resolution)
{
  switch (resolution) {
    case 9:
      return 94;
    case 10:
      return 188;
    case 11:
      return 375;
    default:
      return 750;
  }
}

///////////////////////////////////////////////////////////////////////////////
//                         COwMaster (generic protocol)
///////////////////////////////////////////////////////////////////////////////

COwMaster::COwMaster(void) {}

COwMaster::~COwMaster(void) {}

bool
COwMaster::writeByte(uint8_t b, bool bStrongPullup)
{
  if (bStrongPullup) {
    m_lastError = "the adapter has no strong pull-up";
    return false;
  }
  for (int i = 0; i < 8; i++) {
    uint8_t out;
    if (!touchBit((b >> i) & 1, out)) {
      return false;
    }
  }
  return true;
}

bool
COwMaster::readByte(uint8_t &b)
{
  b = 0;
  for (int i = 0; i < 8; i++) {
    uint8_t bit;
    if (!touchBit(1, bit)) {
      return false;
    }
    if (bit) {
      b |= static_cast<uint8_t>(1 << i);
    }
  }
  return true;
}

bool
COwMaster::endStrongPullup(void)
{
  return true;
}

bool
COwMaster::canStrongPullup(void) const
{
  return false;
}

bool
COwMaster::triplet(uint8_t dir, uint8_t &id, uint8_t &cmp, uint8_t &taken)
{
  if (!touchBit(1, id) || !touchBit(1, cmp)) {
    return false;
  }
  if (id != cmp) {
    taken = id; // All devices left have the same bit
  }
  else {
    taken = dir ? 1 : 0;
  }
  uint8_t dummy;
  return touchBit(taken, dummy);
}

bool
COwMaster::writeBytes(const uint8_t *buf, size_t len)
{
  for (size_t i = 0; i < len; i++) {
    if (!writeByte(buf[i])) {
      return false;
    }
  }
  return true;
}

bool
COwMaster::readBytes(uint8_t *buf, size_t len)
{
  for (size_t i = 0; i < len; i++) {
    if (!readByte(buf[i])) {
      return false;
    }
  }
  return true;
}

bool
COwMaster::searchPass(owrom_t &rom, int lastDiscrepancy, int &lastZero, bool &bPresence)
{
  lastZero = -1;
  if (!reset(bPresence)) {
    return false;
  }
  if (!bPresence) {
    return true;
  }
  if (!writeByte(OW_CMD_SEARCH_ROM)) {
    return false;
  }

  for (int i = 0; i < 64; i++) {
    uint8_t dir;
    if (i < lastDiscrepancy) {
      dir = (rom[i / 8] >> (i % 8)) & 1; // The same way as last time
    }
    else {
      dir = (i == lastDiscrepancy) ? 1 : 0; // The other branch this time
    }
    uint8_t id, cmp, taken;
    if (!triplet(dir, id, cmp, taken)) {
      return false;
    }
    if (id && cmp) {
      m_lastError = "no device answered during the search";
      return false;
    }
    if (!id && !cmp && !taken) {
      lastZero = i;
    }
    if (taken) {
      rom[i / 8] |= static_cast<uint8_t>(1 << (i % 8));
    }
    else {
      rom[i / 8] &= static_cast<uint8_t>(~(1 << (i % 8)));
    }
  }
  return true;
}

bool
COwMaster::search(std::vector<owrom_t> &roms, std::string &errmsg)
{
  roms.clear();
  owrom_t rom{};
  int lastDiscrepancy = -1;

  // A bus has at most a few hundred devices: stop a search that goes on
  // (noise on the bus)
  for (int n = 0; n < 500; n++) {
    int lastZero;
    bool bPresence;
    if (!searchPass(rom, lastDiscrepancy, lastZero, bPresence)) {
      errmsg = m_lastError.empty() ? "search failed" : m_lastError;
      return false;
    }
    if (!bPresence) {
      return true; // No devices
    }
    if (!owRomValid(rom)) {
      errmsg = "CRC error in the ROM id " + owRomToString(rom) + " found by the search";
      return false;
    }
    roms.push_back(rom);
    if (lastZero < 0) {
      return true; // The last device
    }
    lastDiscrepancy = lastZero;
  }

  errmsg = "the search does not end (noise on the bus?)";
  return false;
}

bool
COwMaster::select(const owrom_t &rom)
{
  bool bPresence;
  if (!reset(bPresence)) {
    return false;
  }
  if (!bPresence) {
    m_lastError = "no device answered the reset";
    return false;
  }
  if (!writeByte(OW_CMD_MATCH_ROM)) {
    return false;
  }
  return writeBytes(rom.data(), 8);
}

bool
COwMaster::skipRom(void)
{
  bool bPresence;
  if (!reset(bPresence)) {
    return false;
  }
  if (!bPresence) {
    m_lastError = "no device answered the reset";
    return false;
  }
  return writeByte(OW_CMD_SKIP_ROM);
}

///////////////////////////////////////////////////////////////////////////////
//                         CDs2482 (I2C bridge)
///////////////////////////////////////////////////////////////////////////////

// Commands
#define DS2482_CMD_DEVICE_RESET   0xF0
#define DS2482_CMD_SET_POINTER    0xE1
#define DS2482_CMD_WRITE_CONFIG   0xD2
#define DS2482_CMD_CHANNEL_SELECT 0xC3
#define DS2482_CMD_1WIRE_RESET    0xB4
#define DS2482_CMD_1WIRE_BIT      0x87
#define DS2482_CMD_1WIRE_WRITE    0xA5
#define DS2482_CMD_1WIRE_READ     0x96
#define DS2482_CMD_1WIRE_TRIPLET  0x78

// Read pointer codes
#define DS2482_PTR_STATUS 0xF0
#define DS2482_PTR_DATA   0xE1
#define DS2482_PTR_CONFIG 0xC3

// Status register
#define DS2482_STATUS_1WB 0x01
#define DS2482_STATUS_PPD 0x02
#define DS2482_STATUS_SD  0x04
#define DS2482_STATUS_LL  0x08
#define DS2482_STATUS_RST 0x10
#define DS2482_STATUS_SBR 0x20
#define DS2482_STATUS_TSB 0x40
#define DS2482_STATUS_DIR 0x80

// Configuration register
#define DS2482_CONFIG_APU 0x01
#define DS2482_CONFIG_SPU 0x04

// Channel select codes of the DS2482-800 and what reading the register gives
static const uint8_t ds2482ChannelCode[8]     = { 0xF0, 0xE1, 0xD2, 0xC3, 0xB4, 0xA5, 0x96, 0x87 };
static const uint8_t ds2482ChannelReadback[8] = { 0xB8, 0xB1, 0xAA, 0xA3, 0x9C, 0x95, 0x8E, 0x87 };

CDs2482::CDs2482(void)
{
  m_fd      = -1;
  m_address = 0x18;
  m_channel = 0;
  m_b800    = false;
  m_config  = DS2482_CONFIG_APU;
}

CDs2482::~CDs2482(void)
{
  close();
}

static bool
i2cOpen(const std::string &device, uint8_t address, int &fd, std::string &errmsg)
{
  fd = ::open(device.c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    errmsg = "Failed to open " + device + ": " + strerror(errno);
    return false;
  }
  // I2C_SLAVE (not I2C_SLAVE_FORCE): fails with EBUSY if a kernel driver
  // (the ds2482 module) owns the address
  if (ioctl(fd, I2C_SLAVE, address) < 0) {
    char buf[16];
    snprintf(buf, sizeof(buf), "0x%02X", address);
    if (EBUSY == errno) {
      errmsg = std::string("Address ") + buf + " on " + device +
               " is used by a kernel driver (ds2482): its sensors are read through the kernel.";
    }
    else {
      errmsg = std::string("Failed to set I2C address ") + buf + " on " + device + ": " + strerror(errno);
    }
    ::close(fd);
    fd = -1;
    return false;
  }
  return true;
}

bool
CDs2482::probe(const std::string &device, uint8_t address)
{
  int fd;
  std::string errmsg;
  if (!i2cOpen(device, address, fd, errmsg)) {
    return false;
  }
  uint8_t cmd    = DS2482_CMD_DEVICE_RESET;
  uint8_t status = 0;
  bool bFound    = (1 == write(fd, &cmd, 1)) && (1 == read(fd, &status, 1)) && (0x10 == (status & 0xF7));
  ::close(fd);
  return bFound;
}

bool
CDs2482::open(const std::string &device, uint8_t address, std::string &errmsg)
{
  close();
  m_device  = device;
  m_address = address;

  if (!i2cOpen(device, address, m_fd, errmsg)) {
    return false;
  }

  if (!deviceReset()) {
    char buf[16];
    snprintf(buf, sizeof(buf), "0x%02X", address);
    errmsg = std::string("No DS2482 at ") + buf + " on " + device;
    close();
    return false;
  }

  // A DS2482-800 accepts the channel select command
  m_b800 = selectChannel(7);
  if (m_b800) {
    selectChannel(0);
  }
  m_channel = 0;

  // Active pull-up for longer lines
  m_config = DS2482_CONFIG_APU;
  if (!writeConfig(m_config)) {
    errmsg = "Failed to configure the DS2482 on " + device;
    close();
    return false;
  }

  return true;
}

void
CDs2482::close(void)
{
  if (m_fd >= 0) {
    ::close(m_fd);
    m_fd = -1;
  }
}

std::string
CDs2482::name(void) const
{
  char buf[96];
  snprintf(buf,
           sizeof(buf),
           "DS2482%s %s 0x%02X channel %d",
           m_b800 ? "-800" : "-100",
           m_device.c_str(),
           m_address,
           m_channel);
  return buf;
}

bool
CDs2482::command(const uint8_t *buf, size_t len)
{
  if (m_fd < 0) {
    m_lastError = "the DS2482 is not open";
    return false;
  }
  if (static_cast<ssize_t>(len) != write(m_fd, buf, len)) {
    m_lastError = std::string("I2C write failed: ") + strerror(errno);
    return false;
  }
  return true;
}

bool
CDs2482::readStatus(uint8_t &status)
{
  if (1 != read(m_fd, &status, 1)) {
    m_lastError = std::string("I2C read failed: ") + strerror(errno);
    return false;
  }
  return true;
}

// After a 1-Wire command the read pointer is at the status register: read it
// until the 1-Wire busy bit is cleared
bool
CDs2482::waitIdle(uint8_t &status)
{
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
  do {
    if (!readStatus(status)) {
      return false;
    }
    if (!(status & DS2482_STATUS_1WB)) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::microseconds(50));
  } while (std::chrono::steady_clock::now() < end);
  m_lastError = "the DS2482 stays busy";
  return false;
}

bool
CDs2482::deviceReset(void)
{
  uint8_t cmd = DS2482_CMD_DEVICE_RESET;
  uint8_t status;
  return command(&cmd, 1) && readStatus(status) && (0x10 == (status & 0xF7));
}

bool
CDs2482::writeConfig(uint8_t config)
{
  // The upper nibble is the complement of the lower one
  uint8_t buf[2] = { DS2482_CMD_WRITE_CONFIG,
                     static_cast<uint8_t>((config & 0x0F) | ((~config & 0x0F) << 4)) };
  uint8_t readback;
  if (!command(buf, 2) || !readStatus(readback)) {
    return false;
  }
  if ((readback & 0x0F) != (config & 0x0F)) {
    m_lastError = "the DS2482 did not take the configuration";
    return false;
  }
  return true;
}

bool
CDs2482::selectChannel(uint8_t channel)
{
  if (channel > 7) {
    m_lastError = "channel must be 0-7";
    return false;
  }
  if (!m_b800 && (0 == channel) && (0 == m_channel)) {
    // The DS2482-100 has channel 0 only, and no channel select command
    return true;
  }
  uint8_t buf[2] = { DS2482_CMD_CHANNEL_SELECT, ds2482ChannelCode[channel] };
  uint8_t readback;
  if (!command(buf, 2) || !readStatus(readback)) {
    return false;
  }
  if (readback != ds2482ChannelReadback[channel]) {
    m_lastError = "the DS2482 did not select the channel";
    return false;
  }
  m_channel = channel;
  return true;
}

bool
CDs2482::reset(bool &presence)
{
  presence    = false;
  uint8_t cmd = DS2482_CMD_1WIRE_RESET;
  uint8_t status;
  if (!command(&cmd, 1) || !waitIdle(status)) {
    return false;
  }
  if (status & DS2482_STATUS_SD) {
    m_lastError = "short circuit on the 1-Wire bus";
    return false;
  }
  presence = (status & DS2482_STATUS_PPD) ? true : false;
  return true;
}

bool
CDs2482::touchBit(uint8_t in, uint8_t &out)
{
  uint8_t buf[2] = { DS2482_CMD_1WIRE_BIT, static_cast<uint8_t>(in ? 0x80 : 0x00) };
  uint8_t status;
  if (!command(buf, 2) || !waitIdle(status)) {
    return false;
  }
  out = (status & DS2482_STATUS_SBR) ? 1 : 0;
  return true;
}

bool
CDs2482::writeByte(uint8_t b, bool bStrongPullup)
{
  // The strong pull-up is set in the configuration before the byte and is
  // turned on when the byte has been sent
  if (bStrongPullup && !writeConfig(m_config | DS2482_CONFIG_SPU)) {
    return false;
  }
  uint8_t buf[2] = { DS2482_CMD_1WIRE_WRITE, b };
  uint8_t status;
  return command(buf, 2) && waitIdle(status);
}

bool
CDs2482::endStrongPullup(void)
{
  return writeConfig(m_config);
}

bool
CDs2482::readByte(uint8_t &b)
{
  uint8_t cmd = DS2482_CMD_1WIRE_READ;
  uint8_t status;
  if (!command(&cmd, 1) || !waitIdle(status)) {
    return false;
  }
  uint8_t ptr[2] = { DS2482_CMD_SET_POINTER, DS2482_PTR_DATA };
  if (!command(ptr, 2)) {
    return false;
  }
  if (1 != read(m_fd, &b, 1)) {
    m_lastError = std::string("I2C read failed: ") + strerror(errno);
    return false;
  }
  return true;
}

bool
CDs2482::triplet(uint8_t dir, uint8_t &id, uint8_t &cmp, uint8_t &taken)
{
  uint8_t buf[2] = { DS2482_CMD_1WIRE_TRIPLET, static_cast<uint8_t>(dir ? 0x80 : 0x00) };
  uint8_t status;
  if (!command(buf, 2) || !waitIdle(status)) {
    return false;
  }
  id    = (status & DS2482_STATUS_SBR) ? 1 : 0;
  cmp   = (status & DS2482_STATUS_TSB) ? 1 : 0;
  taken = (status & DS2482_STATUS_DIR) ? 1 : 0;
  return true;
}

///////////////////////////////////////////////////////////////////////////////
//                       CDs2480b (serial line driver)
///////////////////////////////////////////////////////////////////////////////

// Command mode codes (application note 192)
#define DS2480_MODE_DATA    0xE1
#define DS2480_MODE_COMMAND 0xE3

// Communication commands at flexible speed
#define DS2480_CMD_RESET      0xC5 // CMD_COMM | FUNCTSEL_RESET | SPEEDSEL_FLEX
#define DS2480_CMD_BIT        0x85 // CMD_COMM | FUNCTSEL_BIT | SPEEDSEL_FLEX (| 0x10 for a 1)
#define DS2480_CMD_SEARCH_ON  0xB5 // CMD_COMM | FUNCTSEL_SEARCHON | SPEEDSEL_FLEX
#define DS2480_CMD_SEARCH_OFF 0xA5 // CMD_COMM | FUNCTSEL_SEARCHOFF | SPEEDSEL_FLEX

CDs2480b::CDs2480b(void)
{
  m_fd        = -1;
  m_bDataMode = false;
}

CDs2480b::~CDs2480b(void)
{
  close();
}

bool
CDs2480b::open(const std::string &device, std::string &errmsg)
{
  close();
  m_device = device;

  m_fd = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (m_fd < 0) {
    errmsg = "Failed to open " + device + ": " + strerror(errno);
    return false;
  }

  // 9600 8N1, raw
  struct termios tio;
  if (tcgetattr(m_fd, &tio) < 0) {
    errmsg = device + " is not a serial port: " + strerror(errno);
    close();
    return false;
  }
  cfmakeraw(&tio);
  tio.c_cflag |= CLOCAL | CREAD;
  tio.c_cflag &= ~(CSTOPB | PARENB | CRTSCTS);
  tio.c_iflag &= ~(IXON | IXOFF | IXANY);
  tio.c_cc[VMIN]  = 0;
  tio.c_cc[VTIME] = 0;
  cfsetispeed(&tio, B9600);
  cfsetospeed(&tio, B9600);
  if (tcsetattr(m_fd, TCSANOW, &tio) < 0) {
    errmsg = "Failed to set up " + device + ": " + strerror(errno);
    close();
    return false;
  }

  if (!detect()) {
    errmsg = "No DS2480B answers on " + device + (m_lastError.empty() ? "" : " (" + m_lastError + ")");
    close();
    return false;
  }

  return true;
}

void
CDs2480b::close(void)
{
  if (m_fd >= 0) {
    ::close(m_fd);
    m_fd = -1;
  }
  m_bDataMode = false;
}

std::string
CDs2480b::name(void) const
{
  return "DS2480B " + m_device;
}

// Write out and read inlen bytes back (timeout 1 s)
bool
CDs2480b::transfer(const uint8_t *out, size_t outlen, uint8_t *in, size_t inlen)
{
  if (m_fd < 0) {
    m_lastError = "the DS2480B is not open";
    return false;
  }

  size_t done = 0;
  while (done < outlen) {
    ssize_t n = write(m_fd, out + done, outlen - done);
    if (n < 0) {
      if ((EAGAIN == errno) || (EINTR == errno)) {
        struct pollfd pfd = { m_fd, POLLOUT, 0 };
        poll(&pfd, 1, 100);
        continue;
      }
      m_lastError = std::string("serial write failed: ") + strerror(errno);
      return false;
    }
    done += static_cast<size_t>(n);
  }

  size_t got = 0;
  auto end   = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
  while (got < inlen) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
    if (left <= 0) {
      m_lastError = "the adapter does not answer";
      return false;
    }
    struct pollfd pfd = { m_fd, POLLIN, 0 };
    int rv            = poll(&pfd, 1, static_cast<int>(left));
    if (rv < 0) {
      if (EINTR == errno) {
        continue;
      }
      m_lastError = std::string("serial poll failed: ") + strerror(errno);
      return false;
    }
    if (0 == rv) {
      continue;
    }
    ssize_t n = read(m_fd, in + got, inlen - got);
    if (n < 0) {
      if ((EAGAIN == errno) || (EINTR == errno)) {
        continue;
      }
      m_lastError = std::string("serial read failed: ") + strerror(errno);
      return false;
    }
    got += static_cast<size_t>(n);
  }
  return true;
}

bool
CDs2480b::detect(void)
{
  // Reset the adapter with a break, then the timing byte (no answer)
  tcflush(m_fd, TCIOFLUSH);
  tcsendbreak(m_fd, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  tcflush(m_fd, TCIOFLUSH);
  uint8_t timing = 0xC1;
  if (1 != write(m_fd, &timing, 1)) {
    m_lastError = std::string("serial write failed: ") + strerror(errno);
    return false;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  tcflush(m_fd, TCIOFLUSH);
  m_bDataMode = false;

  // Flexible speed parameters: pull-down slew rate 1.37 V/us, write-1 low
  // time 10 us, data sample offset 8 us; then read the baud rate parameter
  // and do a 1 bit, which answer 0x16 0x44 0x5A 0x00 0x93
  const uint8_t out[5] = { 0x17, 0x45, 0x5B, 0x0F, 0x91 };
  uint8_t in[5];
  if (!transfer(out, 5, in, 5)) {
    return false;
  }
  if (((in[3] & 0xF1) != 0x00) || ((in[3] & 0x0E) != 0x00) || ((in[4] & 0xF0) != 0x90) ||
      ((in[4] & 0x0C) != 0x00)) {
    char buf[64];
    snprintf(buf, sizeof(buf), "answer %02X %02X %02X %02X %02X", in[0], in[1], in[2], in[3], in[4]);
    m_lastError = buf;
    return false;
  }
  return true;
}

bool
CDs2480b::commandMode(void)
{
  if (!m_bDataMode) {
    return true;
  }
  uint8_t cmd = DS2480_MODE_COMMAND;
  if (!transfer(&cmd, 1, NULL, 0)) {
    return false;
  }
  m_bDataMode = false;
  return true;
}

bool
CDs2480b::dataMode(void)
{
  if (m_bDataMode) {
    return true;
  }
  uint8_t cmd = DS2480_MODE_DATA;
  if (!transfer(&cmd, 1, NULL, 0)) {
    return false;
  }
  m_bDataMode = true;
  return true;
}

bool
CDs2480b::reset(bool &presence)
{
  presence = false;
  if (!commandMode()) {
    return false;
  }
  uint8_t cmd = DS2480_CMD_RESET;
  uint8_t ans;
  if (!transfer(&cmd, 1, &ans, 1)) {
    return false;
  }
  if ((ans & 0xC0) != 0xC0) {
    m_lastError = "unexpected answer to the reset";
    return false;
  }
  switch (ans & 0x03) {
    case 0x00:
      m_lastError = "short circuit on the 1-Wire bus";
      return false;
    case 0x01: // Presence
    case 0x02: // Alarming presence
      presence = true;
      break;
    default: // No presence
      break;
  }
  return true;
}

bool
CDs2480b::touchBit(uint8_t in, uint8_t &out)
{
  if (!commandMode()) {
    return false;
  }
  uint8_t cmd = static_cast<uint8_t>(DS2480_CMD_BIT | (in ? 0x10 : 0x00));
  uint8_t ans;
  if (!transfer(&cmd, 1, &ans, 1)) {
    return false;
  }
  if ((ans & 0xE0) != 0x80) {
    m_lastError = "unexpected answer to a bit";
    return false;
  }
  out = ((ans & 0x03) == 0x03) ? 1 : 0;
  return true;
}

// One byte in data mode (0xE3 is sent twice)
bool
CDs2480b::touchByte(uint8_t out, uint8_t &in)
{
  if (!dataMode()) {
    return false;
  }
  uint8_t buf[2] = { out, out };
  return transfer(buf, (DS2480_MODE_COMMAND == out) ? 2 : 1, &in, 1);
}

bool
CDs2480b::writeByte(uint8_t b, bool bStrongPullup)
{
  if (bStrongPullup) {
    m_lastError = "the DS2480B driver has no strong pull-up (parasite power)";
    return false;
  }
  uint8_t in;
  if (!touchByte(b, in)) {
    return false;
  }
  if (in != b) {
    m_lastError = "the byte written was not read back (bus error)";
    return false;
  }
  return true;
}

bool
CDs2480b::readByte(uint8_t &b)
{
  return touchByte(0xFF, b);
}

// The search accelerator: the 64 bits of a search in 16 bytes
bool
CDs2480b::searchPass(owrom_t &rom, int lastDiscrepancy, int &lastZero, bool &bPresence)
{
  lastZero = -1;
  if (!reset(bPresence)) {
    return false;
  }
  if (!bPresence) {
    return true;
  }

  // Search ROM in data mode
  uint8_t ans;
  if (!touchByte(OW_CMD_SEARCH_ROM, ans)) {
    return false;
  }

  // Accelerator on
  if (!commandMode()) {
    return false;
  }
  uint8_t cmd = DS2480_CMD_SEARCH_ON;
  if (!transfer(&cmd, 1, NULL, 0)) {
    return false;
  }

  // Bit 2n+1 of the 16 bytes is the direction to take at ROM bit n if
  // there is a discrepancy
  uint8_t path[16] = { 0 };
  for (int i = 0; i < 64; i++) {
    uint8_t dir = 0;
    if (i < lastDiscrepancy) {
      dir = (rom[i / 8] >> (i % 8)) & 1;
    }
    else if (i == lastDiscrepancy) {
      dir = 1;
    }
    if (dir) {
      int pos = 2 * i + 1;
      path[pos / 8] |= static_cast<uint8_t>(1 << (pos % 8));
    }
  }

  if (!dataMode()) {
    return false;
  }
  uint8_t out[32];
  size_t outlen = 0;
  for (int i = 0; i < 16; i++) {
    out[outlen++] = path[i];
    if (DS2480_MODE_COMMAND == path[i]) {
      out[outlen++] = path[i];
    }
  }
  uint8_t result[16];
  if (!transfer(out, outlen, result, 16)) {
    return false;
  }

  // Accelerator off
  if (!commandMode()) {
    return false;
  }
  cmd = DS2480_CMD_SEARCH_OFF;
  if (!transfer(&cmd, 1, NULL, 0)) {
    return false;
  }

  // Bit 2n of the answer is the discrepancy flag, bit 2n+1 the ROM bit
  for (int i = 0; i < 64; i++) {
    int dpos      = 2 * i;
    int rpos      = 2 * i + 1;
    uint8_t discr = (result[dpos / 8] >> (dpos % 8)) & 1;
    uint8_t bit   = (result[rpos / 8] >> (rpos % 8)) & 1;
    if (bit) {
      rom[i / 8] |= static_cast<uint8_t>(1 << (i % 8));
    }
    else {
      rom[i / 8] &= static_cast<uint8_t>(~(1 << (i % 8)));
    }
    if (discr && !bit) {
      lastZero = i;
    }
  }
  return true;
}
