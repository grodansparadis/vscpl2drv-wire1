// onewire.h
//
// 1-Wire bus masters for the vscpl2drv-wire1 driver: the generic 1-Wire
// protocol (reset, bits, bytes, ROM search, ROM select), the DS2482-100/-800
// I2C bridge (through /dev/i2c-N) and the DS2480B serial line driver (DS9097U,
// LinkUSB and other serial and USB serial adapters).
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

#if !defined(VSCP_ONEWIRE_H__INCLUDED_)
#define VSCP_ONEWIRE_H__INCLUDED_

#include <array>
#include <stdint.h>
#include <string>
#include <vector>

// A 64-bit 1-Wire ROM id in the order it is sent on the bus: family code
// first (rom[0]), then the 48-bit serial number LSB first, then the CRC (rom[7])
typedef std::array<uint8_t, 8> owrom_t;

// 1-Wire ROM commands
#define OW_CMD_SEARCH_ROM 0xF0
#define OW_CMD_READ_ROM   0x33
#define OW_CMD_MATCH_ROM  0x55
#define OW_CMD_SKIP_ROM   0xCC
#define OW_CMD_ALARM_SEARCH 0xEC

// Temperature sensor function commands
#define OW_CMD_CONVERT_T        0x44
#define OW_CMD_READ_SCRATCHPAD  0xBE
#define OW_CMD_WRITE_SCRATCHPAD 0x4E
#define OW_CMD_READ_POWER       0xB4

// Dallas/Maxim CRC8 (x^8 + x^5 + x^4 + 1) of a buffer. The CRC of a buffer
// that ends with its own CRC is 0.
uint8_t
owCrc8(const uint8_t *buf, size_t len);

// The ROM as the Linux kernel names the device: "28-00080192afa8" (family,
// then the serial number MSB first, lower case hex)
std::string
owRomToString(const owrom_t &rom);

// Parse a ROM in the kernel's form "28-00080192afa8" (case is ignored). The
// CRC is calculated. Returns false if the string is not a ROM id.
bool
owRomFromString(const std::string &str, owrom_t &rom);

// True if the ROM's CRC is right (and it is not all zero)
bool
owRomValid(const owrom_t &rom);

// The name of a device family ("DS18B20"), or "" for an unknown family
std::string
owFamilyName(uint8_t family);

// True for the temperature sensor families the driver reads: DS18S20/DS1820
// (0x10), DS1822 (0x22), DS18B20 (0x28), DS1825/MAX31850 (0x3B) and
// DS28EA00 (0x42)
bool
owIsTemperatureFamily(uint8_t family);

/*!
  Decode a temperature sensor's scratchpad (9 bytes, CRC checked by the
  caller).
  @param family Family code of the sensor
  @param sp The scratchpad
  @param celsius The temperature
  @param errmsg Set when there is no temperature (thermocouple fault of a MAX31850)
  @return true if there is a temperature
*/
bool
owDecodeTemperature(uint8_t family, const uint8_t *sp, double &celsius, std::string &errmsg);

// Conversion time in ms of a DS18B20-like sensor at a resolution (9-12 bits)
int
owConversionTimeMs(int resolution);

/*!
  @brief A 1-Wire bus master

  The generic 1-Wire protocol is built on reset() and touchBit(). Masters
  with faster ways (byte and triplet commands, data mode) override
  writeByte(), readByte() and triplet().
*/
class COwMaster {
public:
  COwMaster(void);
  virtual ~COwMaster(void);

  // Name of the bus in the log ("DS2482 /dev/i2c-1 0x18 channel 0")
  virtual std::string name(void) const = 0;

  /*!
    Reset pulse.
    @param presence Set when a device answered with a presence pulse
    @return false on a bus or adapter error (short circuit, no answer)
  */
  virtual bool reset(bool &presence) = 0;

  /*!
    One time slot. A 1 written is a read slot: the bit read is 0 if a device
    pulls the line low.
    @param in The bit to write (0 or 1)
    @param out The bit read
    @return false on an adapter error
  */
  virtual bool touchBit(uint8_t in, uint8_t &out) = 0;

  /*!
    Write a byte, LSB first.
    @param b The byte
    @param bStrongPullup Hold the bus high with a strong pull-up after the
      byte (parasite powered sensors during a conversion) until
      endStrongPullup()
    @return false on an adapter error
  */
  virtual bool writeByte(uint8_t b, bool bStrongPullup = false);

  // Read a byte, LSB first
  virtual bool readByte(uint8_t &b);

  // End a strong pull-up started by writeByte()
  virtual bool endStrongPullup(void);

  // True if the master can give a strong pull-up (parasite power)
  virtual bool canStrongPullup(void) const;

  /*!
    One step of the ROM search: read a bit and its complement, then write
    the direction.
    @param dir Direction to take if both bits are 0 (devices with both values)
    @param id First bit read
    @param cmp Second bit read (the complement)
    @param taken The direction written
  */
  virtual bool triplet(uint8_t dir, uint8_t &id, uint8_t &cmp, uint8_t &taken);

  // Write and read a buffer of bytes
  bool writeBytes(const uint8_t *buf, size_t len);
  bool readBytes(uint8_t *buf, size_t len);

  /*!
    One pass of the ROM search: reset, Search ROM and the 64 bits.
    @param rom In: the ROM found by the previous pass. Out: the ROM found.
    @param lastDiscrepancy Bit (0-63) where the previous pass took the 0
      branch last, -1 on the first pass
    @param lastZero Out: the bit where this pass took the 0 branch last, -1
      if none (the last device)
    @param bPresence Out: false if no device answered the reset
    @return false on a bus or adapter error
  */
  virtual bool searchPass(owrom_t &rom, int lastDiscrepancy, int &lastZero, bool &bPresence);

  /*!
    Find all devices on the bus (ROM search).
    @param roms The ROMs found (with valid CRC)
    @param errmsg Set on an error
    @return false on a bus error (the devices found before it are returned)
  */
  bool search(std::vector<owrom_t> &roms, std::string &errmsg);

  /*!
    Reset and select one device (Match ROM).
    @return false if no device answered or on an adapter error
  */
  bool select(const owrom_t &rom);

  /*!
    Reset and address all devices (Skip ROM).
    @return false if no device answered or on an adapter error
  */
  bool skipRom(void);

  // The last error of the adapter
  const std::string &getLastError(void) const { return m_lastError; }

protected:
  std::string m_lastError;
};

/*!
  @brief DS2482-100 or DS2482-800 I2C to 1-Wire bridge, through /dev/i2c-N

  The kernel's ds2482 module must not be bound to the chip (the driver then
  reads the sensors through the kernel instead).
*/
class CDs2482 : public COwMaster {
public:
  CDs2482(void);
  virtual ~CDs2482(void);

  /*!
    Open the bridge and reset it.
    @param device I2C bus, /dev/i2c-N
    @param address I2C address (0x18-0x1F)
    @param errmsg Set on an error
    @return true on success
  */
  bool open(const std::string &device, uint8_t address, std::string &errmsg);

  void close(void);

  // True if it is a DS2482-800 (eight 1-Wire channels)
  bool isDs2482_800(void) const { return m_b800; }

  /*!
    Select the 1-Wire channel of a DS2482-800 (0-7). The DS2482-100 has
    channel 0 only.
  */
  bool selectChannel(uint8_t channel);

  // The channel in use
  uint8_t getChannel(void) const { return m_channel; }

  /*!
    Look for a DS2482 at an address: a device reset answered with the
    DS2482's status.
  */
  static bool probe(const std::string &device, uint8_t address);

  virtual std::string name(void) const;
  virtual bool reset(bool &presence);
  virtual bool touchBit(uint8_t in, uint8_t &out);
  virtual bool writeByte(uint8_t b, bool bStrongPullup = false);
  virtual bool readByte(uint8_t &b);
  virtual bool endStrongPullup(void);
  virtual bool canStrongPullup(void) const { return true; }
  virtual bool triplet(uint8_t dir, uint8_t &id, uint8_t &cmp, uint8_t &taken);

private:
  bool deviceReset(void);
  bool writeConfig(uint8_t config);
  bool command(const uint8_t *buf, size_t len);
  bool readStatus(uint8_t &status);
  bool waitIdle(uint8_t &status);

  int m_fd;
  std::string m_device;
  uint8_t m_address;
  uint8_t m_channel;
  bool m_b800;
  uint8_t m_config; // Configuration register (APU)
};

/*!
  @brief DS2480B serial 1-Wire line driver (DS9097U, LinkUSB and others)

  The adapter is driven at 9600 baud with flexible speed. Sensors on a
  DS2480B must be externally powered: parasite power (strong pull-up) is
  not supported.
*/
class CDs2480b : public COwMaster {
public:
  CDs2480b(void);
  virtual ~CDs2480b(void);

  /*!
    Open the serial port and set the adapter up.
    @param device Serial port, /dev/ttyUSB0 or /dev/serial/by-id/...
    @param errmsg Set on an error
    @return true on success
  */
  bool open(const std::string &device, std::string &errmsg);

  void close(void);

  virtual std::string name(void) const;
  virtual bool reset(bool &presence);
  virtual bool touchBit(uint8_t in, uint8_t &out);
  virtual bool writeByte(uint8_t b, bool bStrongPullup = false);
  virtual bool readByte(uint8_t &b);
  virtual bool searchPass(owrom_t &rom, int lastDiscrepancy, int &lastZero, bool &bPresence);

private:
  bool detect(void);
  bool commandMode(void);
  bool dataMode(void);
  bool transfer(const uint8_t *out, size_t outlen, uint8_t *in, size_t inlen);
  bool touchByte(uint8_t out, uint8_t &in);

  int m_fd;
  std::string m_device;
  bool m_bDataMode;
};

#endif
