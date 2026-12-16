// test-wire1.cpp
//
// Loads the driver through the VSCP Level II driver API (VSCPOpen, VSCPRead,
// VSCPClose) and checks the measurement and error events with
//
//  * simulated 1-Wire buses (DS18B20, DS18S20, DS1822, MAX31850 sensors
//    simulated bit by bit): search, autodetection, indexes, units, codings,
//    classes, GUIDs, resolution, parasite power, CRC errors, the power-on
//    value, missing sensors;
//  * a folder laid out like the kernel's /sys/bus/w1/devices;
//  * a DS2480B serial adapter, emulated on a pseudo terminal.
//
// It also checks the 1-Wire helpers (CRC, ROM ids, temperature decoding).
//
// Usage: test-wire1 <path to the driver shared library>
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman and contributors, the VSCP Project
// <info@vscp.org>
//

#include <dlfcn.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <vscp.h>
#include <vscp-class.h>
#include <vscp-type.h>

#include "onewire.h"
#include "owsim.h"

// The driver API
typedef long (*fnOpen)(const char *, const char *);
typedef int (*fnClose)(long);
typedef int (*fnRead)(long, vscpEvent *, unsigned long);
typedef unsigned long (*fnGetVersion)(void);

static fnOpen pOpen;
static fnClose pClose;
static fnRead pRead;
static fnGetVersion pGetVersion;

static int g_failed = 0;
static int g_passed = 0;

// The driver's GUID
static const uint8_t g_guid[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFC,
                                    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x00, 0x02 };

struct event_t {
  uint16_t vscp_class;
  uint16_t vscp_type;
  std::vector<uint8_t> data;
  uint8_t guid[16];
};

static void
check(bool ok, const std::string &what)
{
  if (ok) {
    g_passed++;
    printf("PASS: %s\n", what.c_str());
  }
  else {
    g_failed++;
    printf("FAIL: %s\n", what.c_str());
  }
}

// The driver configuration: no logging, a long interval (one reading)
static std::string
config(const std::string &extra)
{
  return std::string("{ ") + extra +
         ", \"logging\" : { \"console-enable-log\" : false, \"file-enable-log\" : false } }";
}

// A simulated bus with sensors
static std::string
simBus(const std::string &sensors)
{
  return "\"buses\" : [ { \"type\" : \"simulate\", \"sensors\" : [ " + sensors + " ] } ]";
}

// Read one event from the driver. Returns false on timeout.
static bool
receive(long h, event_t &e, unsigned long timeout = 3000)
{
  vscpEvent ev;
  memset(&ev, 0, sizeof(ev));
  if (0 != pRead(h, &ev, timeout)) {
    return false;
  }
  e.vscp_class = ev.vscp_class;
  e.vscp_type  = ev.vscp_type;
  e.data.assign(ev.pdata, ev.pdata + ev.sizeData);
  memcpy(e.guid, ev.GUID, 16);
  delete[] ev.pdata;
  return true;
}

// Big endian (MSB first) float and double
static double
getFloat(const uint8_t *p)
{
  uint32_t u = ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
  float f;
  memcpy(&f, &u, 4);
  return f;
}

static double
getDouble(const uint8_t *p)
{
  uint64_t u = 0;
  for (int i = 0; i < 8; i++) {
    u = (u << 8) | p[i];
  }
  double d;
  memcpy(&d, &u, 8);
  return d;
}

static bool
near(double a, double b)
{
  return fabs(a - b) < 0.01;
}

// Open the driver and collect the events of the first reading
static bool
collect(const std::string &cfg, std::vector<event_t> &events, size_t n, unsigned long timeout = 3000)
{
  events.clear();
  long h = pOpen(config(cfg).c_str(), (const char *) g_guid);
  if (0 == h) {
    return false;
  }
  event_t e;
  while ((events.size() < n) && receive(h, e, timeout)) {
    events.push_back(e);
  }
  pClose(h);
  return events.size() == n;
}

// CLASS1.MEASUREMENT float events by sensor index
static std::map<int, double>
byIndex(const std::vector<event_t> &events)
{
  std::map<int, double> m;
  for (const event_t &e : events) {
    if ((VSCP_CLASS1_MEASUREMENT == e.vscp_class) && (5 == e.data.size())) {
      m[e.data[0] & 7] = getFloat(&e.data[1]);
    }
  }
  return m;
}

///////////////////////////////////////////////////////////////////////////////
// A DS2480B emulated on a pseudo terminal, with a simulated bus behind it
//

class CDs2480bEmulator {
public:
  CDs2480bEmulator(void)
  {
    m_fd     = -1;
    m_bQuit  = false;
    m_bData  = false;
    m_bSearch = false;
    m_bEscape = false;
  }

  ~CDs2480bEmulator(void) { stop(); }

  bool start(void)
  {
    m_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if ((m_fd < 0) || grantpt(m_fd) || unlockpt(m_fd)) {
      return false;
    }
    m_slave  = ptsname(m_fd);
    m_thread = std::thread(&CDs2480bEmulator::run, this);
    return true;
  }

  void stop(void)
  {
    m_bQuit = true;
    if (m_thread.joinable()) {
      m_thread.join();
    }
    if (m_fd >= 0) {
      close(m_fd);
      m_fd = -1;
    }
  }

  CSimBus m_bus;
  std::string m_slave;
  std::atomic<int> m_escapes{ 0 }; // 0xE3 data bytes received (doubled)

private:
  void reply(uint8_t b) { (void) !write(m_fd, &b, 1); }

  void command(uint8_t c)
  {
    if (0xE1 == c) {
      m_bData = true;
      return;
    }
    if (0xC1 == c) {
      return; // Timing byte
    }
    if ((c & 0x81) == 0x01) {
      // Configuration: the answer is the command with bit 0 cleared; a
      // parameter read (0x0F: baud rate) answers 0x00 (9600)
      reply((0x0F == c) ? 0x00 : static_cast<uint8_t>(c & 0xFE));
      return;
    }
    switch (c & 0xE0) {
      case 0xC0: { // Reset
        bool presence;
        m_bus.reset(presence);
        reply(presence ? 0xCD : 0xCF);
        return;
      }
      case 0x80: { // Bit
        uint8_t out;
        m_bus.touchBit((c & 0x10) ? 1 : 0, out);
        reply(static_cast<uint8_t>((c & 0xFC) | (out ? 0x03 : 0x00)));
        return;
      }
      case 0xA0: // Search accelerator on (0x30 bits) or off (0x20)
        m_bSearch = (c & 0x10) ? true : false;
        m_path.clear();
        return;
      default:
        return;
    }
  }

  void data(uint8_t b)
  {
    if (m_bSearch) {
      m_path.push_back(b);
      if (16 == m_path.size()) {
        uint8_t result[16] = { 0 };
        for (int i = 0; i < 64; i++) {
          uint8_t id, cmp, dummy;
          m_bus.touchBit(1, id);
          m_bus.touchBit(1, cmp);
          int rpos   = 2 * i + 1;
          uint8_t r  = (m_path[rpos / 8] >> (rpos % 8)) & 1;
          uint8_t take, discr;
          if (id != cmp) {
            take  = id;
            discr = 0;
          }
          else {
            take  = id ? 1 : r;
            discr = 1;
          }
          m_bus.touchBit(take, dummy);
          if (discr) {
            result[(2 * i) / 8] |= static_cast<uint8_t>(1 << ((2 * i) % 8));
          }
          if (take) {
            result[rpos / 8] |= static_cast<uint8_t>(1 << (rpos % 8));
          }
        }
        (void) !write(m_fd, result, 16);
        m_path.clear();
      }
      return;
    }
    // A byte: eight time slots
    uint8_t in = 0;
    for (int i = 0; i < 8; i++) {
      uint8_t out;
      m_bus.touchBit((b >> i) & 1, out);
      if (out) {
        in |= static_cast<uint8_t>(1 << i);
      }
    }
    reply(in);
  }

  void run(void)
  {
    while (!m_bQuit) {
      struct pollfd pfd = { m_fd, POLLIN, 0 };
      if (poll(&pfd, 1, 20) <= 0) {
        continue;
      }
      if (pfd.revents & (POLLHUP | POLLERR)) {
        // The driver has not opened the terminal (or has closed it)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        continue;
      }
      uint8_t buf[64];
      ssize_t n = read(m_fd, buf, sizeof(buf));
      for (ssize_t i = 0; i < n; i++) {
        uint8_t b = buf[i];
        if (!m_bData) {
          command(b);
        }
        else if (m_bEscape) {
          m_bEscape = false;
          if (0xE3 == b) {
            m_escapes++;
            data(b); // A doubled 0xE3 is a data byte
          }
          else {
            m_bData = false;
            command(b);
          }
        }
        else if (0xE3 == b) {
          m_bEscape = true;
        }
        else {
          data(b);
        }
      }
    }
  }

  int m_fd;
  std::atomic<bool> m_bQuit;
  bool m_bData, m_bSearch, m_bEscape;
  std::vector<uint8_t> m_path;
  std::thread m_thread;
};

///////////////////////////////////////////////////////////////////////////////
// main
//

int
main(int argc, char *argv[])
{
  // Unbuffered: if the test is stopped, what it printed is not lost
  setvbuf(stdout, NULL, _IONBF, 0);

  if (argc < 2) {
    fprintf(stderr, "Usage: %s <path to the driver>\n", argv[0]);
    return 2;
  }

  // ---- The 1-Wire helpers ----

  owrom_t rom;
  check(owRomFromString("28-00080192afa8", rom) && (0x28 == rom[0]) && (0xA8 == rom[1]) && (0x00 == rom[6]) &&
          owRomValid(rom) && ("28-00080192afa8" == owRomToString(rom)),
        "ROM id from and to the kernel's name, CRC calculated");
  check(!owRomFromString("28-0008019", rom) && !owRomFromString("28_00080192afa8", rom) &&
          !owRomFromString("28-00080192afg8", rom),
        "Malformed ROM ids are refused");
  {
    // The DS18B20 data sheet example scratchpad
    uint8_t sp[9] = { 0x50, 0x05, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x00 };
    sp[8]         = owCrc8(sp, 8);
    double c      = 0;
    std::string err;
    check((0 == owCrc8(sp, 9)) && owDecodeTemperature(0x28, sp, c, err) && near(c, 85.0),
          "DS18B20 scratchpad 0x0550: 85 C, CRC");
    uint8_t neg[9] = { 0x5E, 0xFF, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x00 }; // -10.125
    check(owDecodeTemperature(0x28, neg, c, err) && near(c, -10.125), "DS18B20 0xFF5E: -10.125 C");
    neg[4] = 0x1F; // 9 bits: the three low bits are undefined
    check(owDecodeTemperature(0x28, neg, c, err) && near(c, -10.5), "DS18B20 at 9 bits: the low bits are left out");
    uint8_t s20[9] = { 0x32, 0x00, 0x4B, 0x46, 0xFF, 0xFF, 0x0C, 0x10, 0x00 }; // 25 C, remain 12
    check(owDecodeTemperature(0x10, s20, c, err) && near(c, 25.0), "DS18S20 with the count registers: 25.0 C");
    uint8_t tc[9] = { 0x01, 0x00, 0x01, 0x00, 0xF0, 0xFF, 0xFF, 0xFF, 0x00 };
    check(!owDecodeTemperature(0x3B, tc, c, err) && (std::string::npos != err.find("not connected")),
          "MAX31850 open thermocouple is an error");
  }

  // ---- The driver ----

  void *lib = dlopen(argv[1], RTLD_NOW);
  if (NULL == lib) {
    fprintf(stderr, "Failed to load %s: %s\n", argv[1], dlerror());
    return 2;
  }

  pOpen       = (fnOpen) dlsym(lib, "VSCPOpen");
  pClose      = (fnClose) dlsym(lib, "VSCPClose");
  pRead       = (fnRead) dlsym(lib, "VSCPRead");
  pGetVersion = (fnGetVersion) dlsym(lib, "VSCPGetVersion");
  if (!pOpen || !pClose || !pRead || !pGetVersion) {
    fprintf(stderr, "The driver does not have the Level II driver API\n");
    return 2;
  }
  printf("Driver version 0x%08lX\n", pGetVersion());

  std::vector<event_t> ev;
  const std::string three = "{ \"id\" : \"28-000001a2b3c4\", \"temperature\" : 21.5 }, "
                            "{ \"id\" : \"10-000802b4c5d6\", \"temperature\" : -10.25 }, "
                            "{ \"id\" : \"22-000000123456\", \"temperature\" : 0.0625 }";

  // ---- Autodetection on a simulated bus ----

  bool ok = collect(simBus(three) + ", \"interval\" : 60", ev, 3);
  std::map<int, double> m = byIndex(ev);
  bool values = (3 == m.size());
  int found   = 0;
  for (auto &p : m) {
    if (near(p.second, 21.5) || near(p.second, -10.25) || near(p.second, 0.0625)) {
      found++;
    }
  }
  check(ok && values && (3 == found) && m.count(0) && m.count(1) && m.count(2) &&
          (0 == memcmp(ev[0].guid, g_guid, 16)),
        "Three sensors found by the search (DS18B20, DS18S20, DS1822), indexes 0-2, right temperatures");

  // ---- A configured sensor: index, zone, subzone, offset, Level II class ----

  ok = collect(simBus(three) + ", \"interval\" : 60, \"autodetect\" : false, \"vscp-class\" : 1060, "
                               "\"sensors\" : [ { \"id\" : \"28-000001a2b3c4\", \"index\" : 7, \"zone\" : 8, "
                               "\"subzone\" : 9, \"offset\" : -0.5 } ]",
               ev,
               1);
  check(ok && (VSCP_CLASS2_MEASUREMENT_FLOAT == ev[0].vscp_class) && (12 == ev[0].data.size()) &&
          (7 == ev[0].data[0]) && (8 == ev[0].data[1]) && (9 == ev[0].data[2]) && (1 == ev[0].data[3]) &&
          near(getDouble(&ev[0].data[4]), 21.0),
        "Configured sensor: CLASS2.MEASUREMENT_FLOAT index 7, zone 8, subzone 9, offset -0.5: 21.0");
  {
    // Autodetect off: only the configured sensor (no second event)
    long h = pOpen(config(simBus(three) + ", \"interval\" : 60, \"autodetect\" : false, "
                                          "\"sensors\" : [ { \"id\" : \"28-000001a2b3c4\" } ]")
                     .c_str(),
                   (const char *) g_guid);
    event_t e;
    bool first  = h && receive(h, e);
    bool second = h && receive(h, e, 1500);
    check(first && !second, "Autodetect off: the sensors not in 'sensors' are not used");
    if (h) {
      pClose(h);
    }
  }

  // ---- Units, codings and classes ----

  const std::string one = simBus("{ \"id\" : \"28-000001a2b3c4\", \"temperature\" : 21.5 }") + ", \"interval\" : 60";

  ok = collect(one + ", \"unit\" : \"F\"", ev, 1);
  check(ok && (2 == ((ev[0].data[0] >> 3) & 3)) && near(getFloat(&ev[0].data[1]), 70.7), "Fahrenheit: 70.7");

  ok = collect(one + ", \"unit\" : \"K\"", ev, 1);
  check(ok && (0 == ((ev[0].data[0] >> 3) & 3)) && near(getFloat(&ev[0].data[1]), 294.65), "Kelvin: 294.65");

  ok = collect(one + ", \"coding\" : \"string\"", ev, 1);
  check(ok && (0x40 == (ev[0].data[0] & 0xE0)) && ("21.5" == std::string(ev[0].data.begin() + 1, ev[0].data.end()).substr(0, 4)),
        "CLASS1.MEASUREMENT string coding: \"21.5\"");

  ok = collect(one + ", \"coding\" : \"normalized\"", ev, 1);
  check(ok && (0x80 == (ev[0].data[0] & 0xE0)), "CLASS1.MEASUREMENT normalized coding");

  ok = collect(one + ", \"vscp-class\" : 60, \"unit\" : \"C\"", ev, 1);
  check(ok && (VSCP_CLASS1_MEASUREMENT64 == ev[0].vscp_class) && (8 == ev[0].data.size()) &&
          near(getDouble(&ev[0].data[0]), 294.65),
        "CLASS1.MEASUREMENT64: Kelvin 294.65");

  ok = collect(one + ", \"vscp-class\" : 65, \"index\" : 2, \"zone\" : 3, \"subzone\" : 4", ev, 1);
  check(ok && (VSCP_CLASS1_MEASUREZONE == ev[0].vscp_class) && (2 == ev[0].data[0]) && (3 == ev[0].data[1]) &&
          (4 == ev[0].data[2]),
        "CLASS1.MEASUREZONE: index 2, zone 3, subzone 4");

  ok = collect(one + ", \"vscp-class\" : 1040, \"unit\" : \"C\"", ev, 1);
  check(ok && (VSCP_CLASS2_MEASUREMENT_STR == ev[0].vscp_class) && (1 == ev[0].data[3]) &&
          (0 == strncmp((const char *) &ev[0].data[4], "21.5", 4)),
        "CLASS2.MEASUREMENT_STR: \"21.5\"");

  // ---- GUIDs ----

  ok = collect(one + ", \"guid-from-id\" : true", ev, 1);
  {
    const uint8_t expect[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                 0x28, 0x00, 0x00, 0x01, 0xA2, 0xB3, 0xC4, 0x00 };
    owRomFromString("28-000001a2b3c4", rom);
    check(ok && (0 == memcmp(ev[0].guid, expect, 15)) && (rom[7] == ev[0].guid[15]),
          "guid-from-id: FF:FF:FF:FF:FF:FF:FF:FF:28:00:00:01:A2:B3:C4:<crc>");
  }

  ok = collect(one + ", \"sensors\" : [ { \"id\" : \"28-000001a2b3c4\", \"guid\" : "
                     "\"00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\" } ]",
               ev,
               1);
  check(ok && (0x00 == ev[0].guid[0]) && (0x77 == ev[0].guid[7]) && (0xFF == ev[0].guid[15]),
        "A sensor's own GUID");

  // ---- Resolution, parasite power, MAX31850 ----

  ok = collect(simBus("{ \"id\" : \"28-000001a2b3c4\", \"temperature\" : 21.5625 }") +
                 ", \"interval\" : 60, \"resolution\" : 9",
               ev,
               1);
  check(ok && near(getFloat(&ev[0].data[1]), 21.5), "Resolution 9 bits set on the sensor: 21.5625 is read as 21.5");

  ok = collect(simBus("{ \"id\" : \"28-000001a2b3c4\", \"temperature\" : 33.25, \"parasite\" : true }") +
                 ", \"interval\" : 60",
               ev,
               1);
  check(ok && near(getFloat(&ev[0].data[1]), 33.25), "Parasite powered sensor (strong pull-up): 33.25");

  ok = collect(simBus("{ \"id\" : \"3b-000000654321\", \"temperature\" : 512.25, \"thermocouple\" : true }") +
                 ", \"interval\" : 60",
               ev,
               1);
  check(ok && near(getFloat(&ev[0].data[1]), 512.25), "MAX31850 thermocouple: 512.25");

  // ---- Errors ----

  ok = collect(simBus("{ \"id\" : \"3b-000000654321\", \"thermocouple\" : true, \"fault\" : true }") +
                 ", \"interval\" : 60, \"error-count\" : 1, \"index\" : 4, \"zone\" : 5, \"subzone\" : 6",
               ev,
               1);
  check(ok && (VSCP_CLASS1_ERROR == ev[0].vscp_class) && (VSCP_TYPE_ERROR_HARDWARE == ev[0].vscp_type) &&
          (3 == ev[0].data.size()) && (4 == ev[0].data[0]) && (5 == ev[0].data[1]) && (6 == ev[0].data[2]),
        "MAX31850 open thermocouple: CLASS1.ERROR hardware, index 4, zone 5, subzone 6");

  ok = collect(simBus("{ \"id\" : \"28-000001a2b3c4\", \"crc-error\" : true }") +
                 ", \"interval\" : 1, \"error-count\" : 2",
               ev,
               1,
               4000);
  check(ok && (VSCP_CLASS1_ERROR == ev[0].vscp_class), "CRC errors: CLASS1.ERROR after 'error-count' (2) readings");

  ok = collect(simBus("{ \"id\" : \"28-000001a2b3c4\", \"temperature\" : 20 }") +
                 ", \"interval\" : 60, \"autodetect\" : false, \"sensors\" : [ { \"id\" : \"28-000001a2b3c4\" }, "
                 "{ \"id\" : \"28-0000000000aa\", \"index\" : 3 } ]",
               ev,
               2);
  {
    bool err = false, meas = false;
    for (const event_t &e : ev) {
      if ((VSCP_CLASS1_ERROR == e.vscp_class) && (3 == e.data[0])) {
        err = true;
      }
      if ((VSCP_CLASS1_MEASUREMENT == e.vscp_class) && near(getFloat(&e.data[1]), 20)) {
        meas = true;
      }
    }
    check(ok && err && meas, "A configured sensor that is not on the bus: CLASS1.ERROR (index 3), the other is read");
  }

  {
    // Power-on value: the first 85 C is left out, the next reading is used
    long h = pOpen(config(simBus("{ \"id\" : \"28-000001a2b3c4\", \"temperature\" : 22, \"power-on\" : true }") +
                          ", \"interval\" : 1")
                     .c_str(),
                   (const char *) g_guid);
    event_t e;
    auto t0 = std::chrono::steady_clock::now();
    ok      = h && receive(h, e, 4000);
    double secs =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() / 1000.0;
    check(ok && near(getFloat(&e.data[1]), 22) && (secs > 0.7), "Power-on 85 C left out, the next reading (22) is sent");

    // The interval
    t0  = std::chrono::steady_clock::now();
    ok  = h && receive(h, e, 4000);
    secs =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() / 1000.0;
    check(ok && (secs > 0.7) && (secs < 1.5), "Readings at the interval (1 s): " + std::to_string(secs) + " s");
    if (h) {
      pClose(h);
    }
  }

  // ---- No bus ----

  long h = pOpen(config("\"buses\" : [ { \"type\" : \"kernel\", \"path\" : \"/nonexistent/w1\" } ]").c_str(),
                 (const char *) g_guid);
  check(0 == h, "VSCPOpen fails when there is no 1-Wire bus");
  if (h) {
    pClose(h);
  }

  // ---- The kernel's devices folder ----

  char tmpl[] = "/tmp/test-wire1-XXXXXX";
  char *dir   = mkdtemp(tmpl);
  if (dir) {
    std::string d = dir;
    auto file     = [&](const std::string &path, const std::string &text) {
      mkdir((d + "/" + path.substr(0, path.find('/'))).c_str(), 0755);
      std::ofstream(d + "/" + path) << text;
    };
    // 21.5 C as the kernel shows it
    uint8_t sp[9] = { 0x58, 0x01, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x00 };
    sp[8]         = owCrc8(sp, 8);
    char line[64];
    snprintf(line, sizeof(line), "58 01 4b 46 7f ff 0c 10 %02x", sp[8]);
    file("28-000001a2b3c4/w1_slave",
         std::string(line) + " : crc=" + std::string(line + 24) + " YES\n" + line + " t=21500\n");
    file("10-000802b4c5d6/w1_slave", "aa 00 4b 46 ff ff 0c 10 87 : crc=00 NO\naa 00 4b 46 ff ff 0c 10 87 t=85000\n");
    file("22-000000123456/w1_slave", "00 : crc=00 YES\n00 t=-5250\n");
    // After a bulk conversion the temperature file has the result
    file("42-000000000042/w1_slave", std::string(line) + " : crc=" + std::string(line + 24) + " YES\n" + line + " t=0\n");
    file("42-000000000042/temperature", "-1875\n");
    file("29-000000000001/state", "");
    file("w1_bus_master1/therm_bulk_read", "0\n");

    std::string kcfg = "\"buses\" : [ { \"type\" : \"kernel\", \"path\" : \"" + d +
                       "\" } ], \"interval\" : 60, \"error-count\" : 1, \"autodetect\" : false, \"sensors\" : [ "
                       "{ \"id\" : \"28-000001a2b3c4\", \"index\" : 1 }, { \"id\" : \"10-000802b4c5d6\", \"index\" : 2 }, "
                       "{ \"id\" : \"22-000000123456\", \"index\" : 3 }, { \"id\" : \"42-000000000042\", \"index\" : 4 } ]";
    ok        = collect(kcfg, ev, 4);
    bool k28 = false, k10 = false, k22 = false, k42 = false;
    for (const event_t &e : ev) {
      if ((VSCP_CLASS1_MEASUREMENT == e.vscp_class) && (1 == (e.data[0] & 7)) && near(getFloat(&e.data[1]), 21.5)) {
        k28 = true;
      }
      if ((VSCP_CLASS1_ERROR == e.vscp_class) && (2 == e.data[0])) {
        k10 = true;
      }
      if ((VSCP_CLASS1_MEASUREMENT == e.vscp_class) && (3 == (e.data[0] & 7)) && near(getFloat(&e.data[1]), -5.25)) {
        k22 = true;
      }
      if ((VSCP_CLASS1_MEASUREMENT == e.vscp_class) && (4 == (e.data[0] & 7)) && near(getFloat(&e.data[1]), -1.875)) {
        k42 = true;
      }
    }
    check(ok && k28, "Kernel: DS18B20 from w1_slave (scratchpad decoded): 21.5");
    check(ok && k10, "Kernel: CRC error in w1_slave gives CLASS1.ERROR");
    check(ok && k22, "Kernel: the kernel's t= value when the scratchpad is not there: -5.25");
    check(ok && k42, "Kernel: after a bulk conversion (therm_bulk_read) the temperature file: -1.875");

    std::string cmd = "rm -rf '" + d + "'";
    (void) !system(cmd.c_str());
  }
  else {
    check(false, "Kernel folder: mkdtemp failed");
  }

  // ---- A DS2480B on a pseudo terminal ----

  {
    CDs2480bEmulator emu;
    owrom_t r1, r2, r3;
    owRomFromString("28-000001a2b3c4", r1);
    owRomFromString("28-0000000000e3", r2); // A ROM byte 0xE3: sent twice in data mode
    owRomFromString("10-000802b4c5d6", r3);
    emu.m_bus.addDevice(r1, 19.75);
    emu.m_bus.addDevice(r2, -3.5);
    emu.m_bus.addDevice(r3, 41.0);
    if (emu.start()) {
      ok = collect("\"buses\" : [ { \"type\" : \"ds2480b\", \"device\" : \"" + emu.m_slave +
                     "\" } ], \"interval\" : 60",
                   ev,
                   3,
                   5000);
      std::map<int, double> mm = byIndex(ev);
      int good                 = 0;
      for (auto &p : mm) {
        if (near(p.second, 19.75) || near(p.second, -3.5) || near(p.second, 41.0)) {
          good++;
        }
      }
      check(ok && (3 == good), "DS2480B: search accelerator, three sensors read (19.75, -3.5, 41.0)");
      check(emu.m_escapes > 0, "DS2480B: a data byte 0xE3 is sent twice");
      emu.stop();
    }
    else {
      check(false, "DS2480B: no pseudo terminal");
    }
  }

  {
    // Something that is not a DS2480B on the serial port
    int fd = posix_openpt(O_RDWR | O_NOCTTY);
    grantpt(fd);
    unlockpt(fd);
    std::string slave = ptsname(fd);
    h = pOpen(config("\"buses\" : [ { \"type\" : \"ds2480b\", \"device\" : \"" + slave + "\" } ]").c_str(),
              (const char *) g_guid);
    check(0 == h, "DS2480B: a serial port without an adapter is refused");
    if (h) {
      pClose(h);
    }
    close(fd);
  }

  printf("\n%d passed, %d failed\n", g_passed, g_failed);
  return g_failed ? 1 : 0;
}
