// w1kernel.cpp
//
// 1-Wire temperature sensors through the Linux kernel. See w1kernel.h.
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

#include <algorithm>
#include <ctype.h>
#include <chrono>
#include <dirent.h>
#include <errno.h>
#include <fstream>
#include <sstream>
#include <string.h>
#include <sys/stat.h>
#include <thread>

#include "w1kernel.h"

CW1Kernel::CW1Kernel(void)
{
  m_path = W1_KERNEL_DEFAULT_PATH;
}

bool
CW1Kernel::open(const std::string &path, std::string &errmsg)
{
  m_path = path.empty() ? W1_KERNEL_DEFAULT_PATH : path;
  while ((m_path.length() > 1) && ('/' == m_path.back())) {
    m_path.pop_back();
  }
  struct stat st;
  if ((0 != stat(m_path.c_str(), &st)) || !S_ISDIR(st.st_mode)) {
    errmsg = m_path + " is not there: the kernel has no 1-Wire bus (load w1-gpio, ds2490 or ds2482)";
    return false;
  }
  return true;
}

// The names in a folder
static std::vector<std::string>
listFolder(const std::string &path)
{
  std::vector<std::string> names;
  DIR *dir = opendir(path.c_str());
  if (NULL == dir) {
    return names;
  }
  struct dirent *ent;
  while (NULL != (ent = readdir(dir))) {
    if ('.' != ent->d_name[0]) {
      names.push_back(ent->d_name);
    }
  }
  closedir(dir);
  std::sort(names.begin(), names.end());
  return names;
}

std::vector<std::string>
CW1Kernel::listMasters(void) const
{
  std::vector<std::string> masters;
  for (const std::string &name : listFolder(m_path)) {
    if (0 == name.compare(0, 13, "w1_bus_master")) {
      masters.push_back(name);
    }
  }
  return masters;
}

std::vector<owrom_t>
CW1Kernel::listDevices(void) const
{
  std::vector<owrom_t> roms;
  for (const std::string &name : listFolder(m_path)) {
    owrom_t rom;
    if (owRomFromString(name, rom)) {
      roms.push_back(rom);
    }
  }
  return roms;
}

static bool
readFile(const std::string &path, std::string &text, std::string &errmsg)
{
  std::ifstream in(path);
  if (!in) {
    errmsg = "Failed to open " + path + ": " + strerror(errno);
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  if (in.bad()) {
    errmsg = "Failed to read " + path + ": " + strerror(errno);
    return false;
  }
  text = ss.str();
  return true;
}

static bool
writeFile(const std::string &path, const std::string &text)
{
  std::ofstream out(path);
  if (!out) {
    return false;
  }
  out << text;
  out.flush();
  return !out.fail();
}

bool
CW1Kernel::convertAll(void)
{
  std::vector<std::string> triggered;
  for (const std::string &master : listMasters()) {
    std::string file = m_path + "/" + master + "/therm_bulk_read";
    if (writeFile(file, "trigger\n")) {
      triggered.push_back(file);
    }
  }
  if (triggered.empty()) {
    return false;
  }

  // therm_bulk_read reads -1 while a conversion is going on
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  for (const std::string &file : triggered) {
    while (std::chrono::steady_clock::now() < end) {
      std::string text, errmsg;
      if (!readFile(file, text, errmsg) || (0 != text.compare(0, 2, "-1"))) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  }
  return true;
}

bool
CW1Kernel::parseW1Slave(uint8_t family, const std::string &text, double &celsius, std::string &errmsg)
{
  // 72 01 4b 46 7f ff 0e 10 57 : crc=57 YES
  // 72 01 4b 46 7f ff 0e 10 57 t=23125
  std::istringstream ss(text);
  std::string line1, line2;
  std::getline(ss, line1);
  std::getline(ss, line2);

  if (line1.empty()) {
    errmsg = "the sensor does not answer";
    return false;
  }
  if (std::string::npos == line1.find("YES")) {
    errmsg = "CRC error";
    return false;
  }

  // Decode the scratchpad like on the other buses (MAX31850 faults,
  // DS18S20 count registers, resolution)
  uint8_t sp[9];
  int n = 0;
  std::istringstream hex(line1);
  std::string tok;
  while ((n < 9) && (hex >> tok) && (2 == tok.length()) && isxdigit(tok[0]) && isxdigit(tok[1])) {
    sp[n++] = static_cast<uint8_t>(std::stoul(tok, nullptr, 16));
  }
  if ((9 == n) && (0 == owCrc8(sp, 9))) {
    return owDecodeTemperature(family, sp, celsius, errmsg);
  }

  // Otherwise the kernel's value
  size_t pos = line2.find("t=");
  if (std::string::npos == pos) {
    errmsg = "no temperature in w1_slave";
    return false;
  }
  try {
    celsius = std::stol(line2.substr(pos + 2)) / 1000.0;
  }
  catch (...) {
    errmsg = "no temperature in w1_slave";
    return false;
  }
  return true;
}

bool
CW1Kernel::readTemperature(const owrom_t &rom, bool bBulk, double &celsius, std::string &errmsg)
{
  std::string text;

  // The result of the bulk conversion, in millidegrees (empty if the
  // conversion is not done)
  if (bBulk && readFile(m_path + "/" + owRomToString(rom) + "/temperature", text, errmsg)) {
    try {
      size_t pos = 0;
      long milli = std::stol(text, &pos);
      celsius    = milli / 1000.0;
      return true;
    }
    catch (...) {
      // Not there: read w1_slave
    }
  }

  if (!readFile(m_path + "/" + owRomToString(rom) + "/w1_slave", text, errmsg)) {
    return false;
  }
  return parseW1Slave(rom[0], text, celsius, errmsg);
}

bool
CW1Kernel::setResolution(const owrom_t &rom, int resolution, std::string &errmsg)
{
  std::string file = m_path + "/" + owRomToString(rom) + "/resolution";
  if (!writeFile(file, std::to_string(resolution) + "\n")) {
    errmsg = "Failed to write " + file + ": " + strerror(errno);
    return false;
  }
  return true;
}
