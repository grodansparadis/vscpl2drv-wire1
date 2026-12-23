// wire1.cpp:
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman and contributors, the VSCP Project
// <info@vscp.org>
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
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//
// ----------------------------------------------------------------------------
//  The main driver class of the 1-Wire driver. It finds the temperature
//  sensors on the 1-Wire buses, reads them at the configured interval and
//  sends the temperatures to the host as measurement events.
// ----------------------------------------------------------------------------


#include <algorithm>
#include <fstream>
#include <chrono>
#include <cmath>
#include <set>
#include <thread>
#include <iostream>
#include <string>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <glob.h>
#include <unistd.h>

#include <vscp.h>
#include <vscphelper.h>

#include "spdlog/async.h"
#include "spdlog/sinks/rotating_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"

#include "wire1.h"

// Read an optional value from the configuration. A value of the wrong type or
// out of range is logged and the default is kept.
template<typename T>
static void
readConfigValue(const json &j, const char *name, T &value)
{
  if (!j.contains(name)) {
    return;
  }
  try {
    value = j[name].get<T>();
  }
  catch (const std::exception &ex) {
    spdlog::error("ReadConfig: Failed to read '{}' Error='{}'", name, ex.what());
  }
}

// Read a byte (0-255) from the configuration
static void
readConfigByte(const json &j, const char *name, uint8_t &value)
{
  int v = value;
  readConfigValue(j, name, v);
  if ((v < 0) || (v > 255)) {
    spdlog::error("ReadConfig: '{}' must be 0-255, is {}. {} is used.", name, v, value);
    return;
  }
  value = static_cast<uint8_t>(v);
}

// Read a port value (0-255) or -1 (leave the pins as they are)
static void
readConfigPortValue(const json &j, const char *name, int &value)
{
  int v = value;
  readConfigValue(j, name, v);
  if ((v < -1) || (v > 255)) {
    spdlog::error("ReadConfig: '{}' must be -1 or 0-255, is {}. {} is used.", name, v, value);
    return;
  }
  value = v;
}

// The driver's logger is the default spdlog logger of the library. When an
// instance is closed it is replaced by one without sinks, so a later
// instance in the same process (a driver restart, a failed open followed by
// a new one) can log and set up its own. spdlog::shutdown() is not used: it
// would destroy the thread pool another instance may still use.
static void
releaseLogger(void)
{
  spdlog::drop("logger");
  spdlog::drop("vscpl2drv-wire1-idle");
  spdlog::set_default_logger(std::make_shared<spdlog::logger>("vscpl2drv-wire1-idle"));
}

// Forward declaration of worker thread
void *
workerThread(void *pData);

////////////////////////////////////////////////////////////////////////////////
// Constructor
//

CWire1Drv::CWire1Drv(void)
{
  m_bQuit = false;


  vscp_clearVSCPFilter(&m_rxfilter); // Accept all events

  m_workerThread = 0;
  m_bDebug       = false;
  m_bWriteEnable = false;
  m_maxQueueSize = MAX_ITEMS_IN_QUEUE;

// Initialise semaphores
  sem_init(&m_semSendQueue, 0, 0);
  sem_init(&m_semReceiveQueue, 0, 0);

  // Initialise mutexes
  pthread_mutex_init(&m_mutexSendQueue, NULL);
  pthread_mutex_init(&m_mutexReceiveQueue, NULL);

  // Setting up logging defaults
  m_bConsoleLogEnable = true;
  m_consoleLogLevel   = spdlog::level::info;
  m_consoleLogPattern = "[vscpl2drv-wire1: %c] [%^%l%$] %v";

  m_bEnableFileLog = false;
  m_fileLogLevel   = spdlog::level::info;
  m_fileLogPattern = "[vscpl2drv-wire1: %c] [%^%l%$] %v";
  m_path_to_log_file = "/tmp/vscpl2drv-wire1.log";
  m_max_log_size  = 5242880; // 5 MB
  m_max_log_files = 7;

  // Init logging pool
  if (nullptr == spdlog::thread_pool()) {
    spdlog::init_thread_pool(8192, 1);
  }

  // Flush log every five seconds
  spdlog::flush_every(std::chrono::seconds(5));

  ////////////////////////////////////////////////////////
  //      Log files are configured in doLoadConfig      //
  ////////////////////////////////////////////////////////

  // Sensor defaults
  m_interval      = 30;
  m_unit          = W1_UNIT_CELSIUS;
  m_vscpClass     = VSCP_CLASS1_MEASUREMENT;
  m_coding        = measurementCoding::FLOAT;
  m_index         = 0;
  m_zone          = 0;
  m_subzone       = 0;
  m_bAutodetect   = true;
  m_bGuidFromId   = false;
  m_resolution    = 0;
  m_rescan        = 60;
  m_errorCount    = 3;
  m_bReportErrors = true;
  m_bAutodetectI2c = false;
  m_j_buses       = json::array();
  m_j_sensors     = json::array();
}

////////////////////////////////////////////////////////////////////////////////
// Destructor
//

CWire1Drv::~CWire1Drv(void)
{
  close();

  sem_destroy(&m_semSendQueue);
  sem_destroy(&m_semReceiveQueue);

  pthread_mutex_destroy(&m_mutexSendQueue);
  pthread_mutex_destroy(&m_mutexReceiveQueue);

  // Clear send queue
  while (!m_sendQueue.empty()) {
    vscpEvent *pEvent = m_sendQueue.front();
    m_sendQueue.pop_front();
    vscp_deleteEvent_v2(&pEvent);
  }

  // Clear receive queue
  while (!m_receiveQueue.empty()) {
    vscpEvent *pEvent = m_receiveQueue.front();
    m_receiveQueue.pop_front();
    vscp_deleteEvent_v2(&pEvent);
  }

}

////////////////////////////////////////////////////////////////////////////////
// open
//

int
CWire1Drv::open(std::string &path, const uint8_t *pguid)
{
  int rv;

  // Must have a valid GUID
  if (NULL == pguid) {
    return VSCP_ERROR_PARAMETER;
  }

  // Set GUID
  m_guid.getFromArray(pguid);

  // Save path for config file
  m_path = path;

  // Read configuration file
  if (VSCP_ERROR_SUCCESS != (rv = doLoadConfig(path))) {
    spdlog::error("[vscpl2drv-wire1] Failed to load configuration file.");
    return rv;
  }

  // Open the buses and look for the sensors
  m_bQuit = false;
  if (0 == openBuses()) {
    spdlog::critical("[vscpl2drv-wire1] No 1-Wire bus found. Load the kernel's 1-Wire support (w1-gpio, ds2490, "
                     "ds2482) or set the adapter in 'buses'.");
    closeBuses();
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  // Start the worker thread
  if (VSCP_ERROR_SUCCESS != start()) {
    spdlog::critical("[vscpl2drv-wire1] Failed to start driver.");
    m_bQuit = true;
    closeBuses();
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  // Everything is OK
  m_bQuit = false;

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// close
//

int
CWire1Drv::close(void)
{
  // Do nothing if already terminated
  if (m_bQuit) {
    releaseLogger();
    return VSCP_ERROR_SUCCESS;
  }

  // Stop the worker thread
  stop();

  closeBuses();

  releaseLogger();

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// doLoadConfig
//

int
CWire1Drv::doLoadConfig(std::string &path)
{
  // Take away possible whitespace
  vscp_trim(path);

  // If first character of path is "{" we expect path to be a JSON
  // configuration string for us to parse
  if ('{' == path.at(0)) {
    spdlog::info("Configuration appears to be a JSON string.");
    try {
      m_j_config = json::parse(path);
    }
    catch (json::parse_error) {
      spdlog::critical("Failed to parse JSON configuration.");
      return VSCP_ERROR_PARSING;
    }
    catch (std::exception &e) {
      spdlog::critical("Failed to parse configuration. Exception='{}'", e.what());
      return VSCP_ERROR_PARSING;
    }
    catch (...) {
      spdlog::critical("Failed to parse configuration due to unknown error.");
      return VSCP_ERROR_PARSING;
    }
  }
  // If path is a file read it
  else if (vscp_fileExists(path)) {
    spdlog::info("Configuration appears to be a file.");
    try {
      std::ifstream in(path, std::ifstream::in);
      in >> m_j_config;
    }
    catch (json::parse_error) {
      spdlog::critical("Failed to parse JSON configuration.");
      return VSCP_ERROR_PARSING;
    }
    catch (std::exception &e) {
      spdlog::critical("Failed to parse configuration. Exception='{}'", e.what());
      return VSCP_ERROR_PARSING;
    }
    catch (...) {
      spdlog::critical("Failed to parse configuration due to unknown error.");
      return VSCP_ERROR_PARSING;
    }
  }
  else {
    // Configuration file does not exist
    return VSCP_ERROR_PARAMETER;
  }

  // Enable extra debug output
  if (m_j_config.contains("debug")) {
    try {
      m_bDebug = m_j_config["debug"].get<bool>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'debug' Error='{0}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'debug' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'debug' Defaults will be used.");
  }

  // write
  if (m_j_config.contains("write")) {
    try {
      m_bWriteEnable = m_j_config["write"].get<bool>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'write' Error='{0}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'write' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'write' Defaults will be used.");
  }

  // Receive filter
  if (m_j_config.contains("rx-filter")) {
    try {
      std::string filter = m_j_config["rx-filter"].get<std::string>();
      if (!vscp_readFilterFromString(&m_rxfilter, filter.c_str())) {
        spdlog::error("ReadConfig: Failed to parse 'rx-filter' filter='{}'", filter);
      }
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'rx-filter' Error='{}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'rx-filter' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'rx-filter' Defaults will be used.");
  }

  // Max queue size
  if (m_j_config.contains("max-queue-size")) {
    try {
      m_maxQueueSize = m_j_config["max-queue-size"].get<uint16_t>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'max-queue-size' Error='{}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'max-queue-size' due to unknown error.");
    }
  }

  // Measurement interval in seconds
  readConfigValue(m_j_config, "interval", m_interval);
  if (m_interval < 1) {
    spdlog::error("ReadConfig: 'interval' must be at least 1 s (a conversion takes 750 ms). 1 s is used.");
    m_interval = 1;
  }

  // Unit: "C", "K", "F" or the VSCP unit code 0 (K), 1 (C), 2 (F)
  if (m_j_config.contains("unit")) {
    const json &u = m_j_config["unit"];
    std::string str;
    if (u.is_number_integer()) {
      str = std::to_string(u.get<int>());
    }
    else if (u.is_string()) {
      str = u.get<std::string>();
      vscp_makeUpper(str);
    }
    if (("K" == str) || ("0" == str) || ("KELVIN" == str)) {
      m_unit = W1_UNIT_KELVIN;
    }
    else if (("C" == str) || ("1" == str) || ("CELSIUS" == str)) {
      m_unit = W1_UNIT_CELSIUS;
    }
    else if (("F" == str) || ("2" == str) || ("FAHRENHEIT" == str)) {
      m_unit = W1_UNIT_FAHRENHEIT;
    }
    else {
      spdlog::error("ReadConfig: 'unit' must be C, K or F. Celsius is used.");
    }
  }

  // Class of the measurement events
  int vscpClass = m_vscpClass;
  readConfigValue(m_j_config, "vscp-class", vscpClass);
  switch (vscpClass) {
    case VSCP_CLASS1_MEASUREMENT:
    case VSCP_CLASS1_MEASUREMENT64:
    case VSCP_CLASS1_MEASUREZONE:
    case VSCP_CLASS1_MEASUREMENT32:
    case VSCP_CLASS2_MEASUREMENT_STR:
    case VSCP_CLASS2_MEASUREMENT_FLOAT:
      m_vscpClass = static_cast<uint16_t>(vscpClass);
      break;
    default:
      spdlog::error("ReadConfig: 'vscp-class' {} is not supported (10, 60, 65, 70, 1040 or 1060). 10 is used.",
                    vscpClass);
      m_vscpClass = VSCP_CLASS1_MEASUREMENT;
      break;
  }

  // Data coding of CLASS1.MEASUREMENT
  std::string coding = "float";
  readConfigValue(m_j_config, "coding", coding);
  vscp_makeLower(coding);
  if ("float" == coding) {
    m_coding = measurementCoding::FLOAT;
  }
  else if ("string" == coding) {
    m_coding = measurementCoding::STRING;
  }
  else if ("normalized" == coding) {
    m_coding = measurementCoding::NORMALIZED;
  }
  else {
    spdlog::error("ReadConfig: 'coding' must be float, string or normalized. float is used.");
    m_coding = measurementCoding::FLOAT;
  }

  readConfigByte(m_j_config, "index", m_index);
  readConfigByte(m_j_config, "zone", m_zone);
  readConfigByte(m_j_config, "subzone", m_subzone);
  readConfigValue(m_j_config, "autodetect", m_bAutodetect);
  readConfigValue(m_j_config, "guid-from-id", m_bGuidFromId);

  readConfigValue(m_j_config, "resolution", m_resolution);
  if (m_resolution && ((m_resolution < 9) || (m_resolution > 12))) {
    spdlog::error("ReadConfig: 'resolution' must be 9-12 (bits) or 0 (leave it). 0 is used.");
    m_resolution = 0;
  }

  readConfigValue(m_j_config, "rescan", m_rescan);
  if (m_rescan < 0) {
    m_rescan = 0;
  }

  readConfigValue(m_j_config, "error-count", m_errorCount);
  if (m_errorCount < 1) {
    m_errorCount = 1;
  }

  readConfigValue(m_j_config, "report-errors", m_bReportErrors);

  if (m_j_config.contains("autodetect-i2c")) {
    m_bAutodetectI2c = true;
    readConfigValue(m_j_config, "autodetect-i2c", m_autodetectI2c);
  }

  if (m_j_config.contains("buses")) {
    if (m_j_config["buses"].is_array()) {
      m_j_buses = m_j_config["buses"];
    }
    else {
      spdlog::error("ReadConfig: 'buses' must be a list.");
    }
  }

  if (m_j_config.contains("sensors")) {
    if (m_j_config["sensors"].is_array()) {
      m_j_sensors = m_j_config["sensors"];
    }
    else {
      spdlog::error("ReadConfig: 'sensors' must be a list.");
    }
  }

  ///////////////////////////////////////////////////////////////////////////
  //                             Logging
  ///////////////////////////////////////////////////////////////////////////

  if (m_j_config.contains("logging") && m_j_config["logging"].is_object()) {

    json j = m_j_config["logging"];

    // Logging: file-enable-log
    if (j.contains("file-enable-log")) {
      try {
        m_bEnableFileLog = j["file-enable-log"].get<bool>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-enable-log' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-enable-log' due to unknown error.");
      }
    }

    // Logging: file-log-level
    if (j.contains("file-log-level")) {
      std::string str;
      try {
        str = j["file-log-level"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-log-level' Error='{0}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-log-level' due to unknown error.");
      }
      vscp_makeLower(str);
      if (std::string::npos != str.find("off")) {
        m_fileLogLevel = spdlog::level::off;
      }
      else if (std::string::npos != str.find("critical")) {
        m_fileLogLevel = spdlog::level::critical;
      }
      else if (std::string::npos != str.find("err")) {
        m_fileLogLevel = spdlog::level::err;
      }
      else if (std::string::npos != str.find("warn")) {
        m_fileLogLevel = spdlog::level::warn;
      }
      else if (std::string::npos != str.find("info")) {
        m_fileLogLevel = spdlog::level::info;
      }
      else if (std::string::npos != str.find("debug")) {
        m_fileLogLevel = spdlog::level::debug;
      }
      else if (std::string::npos != str.find("trace")) {
        m_fileLogLevel = spdlog::level::trace;
      }
      else {
        spdlog::error("ReadConfig: LOGGING 'file-log-level' has invalid value [{}]. Default value used.", str);
      }
    }

    // Logging: file-pattern
    if (j.contains("file-pattern")) {
      try {
        m_fileLogPattern = j["file-pattern"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-pattern' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-pattern' due to unknown error.");
      }
    }

    // Logging: file-path
    if (j.contains("file-path")) {
      try {
        m_path_to_log_file = j["file-path"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-path' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-path' due to unknown error.");
      }
    }

    // Logging: file-max-size
    if (j.contains("file-max-size")) {
      try {
        m_max_log_size = j["file-max-size"].get<uint32_t>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-max-size' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-max-size' due to unknown error.");
      }
    }

    // Logging: file-max-files
    if (j.contains("file-max-files")) {
      try {
        m_max_log_files = j["file-max-files"].get<uint16_t>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-max-files' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-max-files' due to unknown error.");
      }
    }

    // Logging: console-enable-log
    if (j.contains("console-enable-log")) {
      try {
        m_bConsoleLogEnable = j["console-enable-log"].get<bool>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-enable-log' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-enable-log' due to unknown error.");
      }
    }

    // Logging: console-log-level
    if (j.contains("console-log-level")) {
      std::string str;
      try {
        str = j["console-log-level"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-log-level' Error='{0}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-log-level' due to unknown error.");
      }
      vscp_makeLower(str);
      if (std::string::npos != str.find("off")) {
        m_consoleLogLevel = spdlog::level::off;
      }
      else if (std::string::npos != str.find("critical")) {
        m_consoleLogLevel = spdlog::level::critical;
      }
      else if (std::string::npos != str.find("err")) {
        m_consoleLogLevel = spdlog::level::err;
      }
      else if (std::string::npos != str.find("warn")) {
        m_consoleLogLevel = spdlog::level::warn;
      }
      else if (std::string::npos != str.find("info")) {
        m_consoleLogLevel = spdlog::level::info;
      }
      else if (std::string::npos != str.find("debug")) {
        m_consoleLogLevel = spdlog::level::debug;
      }
      else if (std::string::npos != str.find("trace")) {
        m_consoleLogLevel = spdlog::level::trace;
      }
      else {
        spdlog::error("ReadConfig: LOGGING 'console-log-level' has invalid value [{}]. Default value used.", str);
      }
    }

    // Logging: console-pattern
    if (j.contains("console-pattern")) {
      try {
        m_consoleLogPattern = j["console-pattern"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-pattern' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-pattern' due to unknown error.");
      }
    }

  } // Logging
  else {
    spdlog::info("ReadConfig: No logging has been setup.");
  }

  ///////////////////////////////////////////////////////////////////////////
  //                          Setup logger
  ///////////////////////////////////////////////////////////////////////////

  // Console log
  auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();

  if (m_bConsoleLogEnable) {
    console_sink->set_level(m_consoleLogLevel);
    console_sink->set_pattern(m_consoleLogPattern);
  }
  else {
    // If disabled set to off
    console_sink->set_level(spdlog::level::off);
  }

  std::vector<spdlog::sink_ptr> sinks{ console_sink };

  // The file log, if it is enabled. A log file that cannot be opened must not
  // stop the driver (spdlog throws): it then logs to the console only.
  std::string fileLogError;
  if (m_bEnableFileLog) {
    try {
      auto rotating_file_sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(m_path_to_log_file.c_str(), m_max_log_size, m_max_log_files);
      rotating_file_sink->set_level(m_fileLogLevel);
      rotating_file_sink->set_pattern(m_fileLogPattern);
      sinks.push_back(rotating_file_sink);
    }
    catch (const std::exception &ex) {
      fileLogError = ex.what();
    }
  }
  auto logger = std::make_shared<spdlog::async_logger>("logger",
                                                       sinks.begin(),
                                                       sinks.end(),
                                                       spdlog::thread_pool(),
                                                       spdlog::async_overflow_policy::block);
  // The sinks have the levels: the logger passes everything to them
  logger->set_level(spdlog::level::trace);
  spdlog::drop("logger"); // From an earlier configuration of this or another instance
  spdlog::register_logger(logger);
  spdlog::set_default_logger(logger);

  if (!fileLogError.empty()) {
    // Shown on the console even when the console log is off
    fprintf(stderr, "[vscpl2drv-wire1] No log file: %s\n", fileLogError.c_str());
    spdlog::error("No log file: {}", fileLogError);
  }

  spdlog::debug("Read configuration.");

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// doSaveConfig
//

int
CWire1Drv::doSaveConfig(void)
{
  // The driver has no settings that can be changed remotely
  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// start
//

int
CWire1Drv::start(void)
{
  spdlog::debug("[vscpl2drv-wire1] Starting worker thread...");

  m_bQuit = false;

  if (pthread_create(&m_workerThread, NULL, workerThread, this)) {
    spdlog::error("[vscpl2drv-wire1] Unable to start the worker thread.");
    return VSCP_ERROR_ERROR;
  }

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// stop
//

int
CWire1Drv::stop(void)
{
  // Tell the thread it's time to quit
  m_bQuit = true;

  spdlog::debug("[vscpl2drv-wire1] Terminating worker thread.");

// Wait for thread to finish and clean up
  if (!m_workerThread) { // Check if thread was created
    // Not started
    return VSCP_ERROR_SUCCESS;
  }
  pthread_join(m_workerThread, NULL);
  m_workerThread = 0; // Reset thread ID

  // The reader threads of the buses
  for (bus_t *pbus : m_buses) {
    if (pbus->thread.joinable()) {
      pbus->thread.join();
    }
  }

  spdlog::debug("[vscpl2drv-wire1] Terminated worker thread.");

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// restart
//

int
CWire1Drv::restart(void)
{
  if (VSCP_ERROR_SUCCESS != stop()) {
    spdlog::warn("[vscpl2drv-wire1] Failed to stop driver.");
  }

  if (VSCP_ERROR_SUCCESS != start()) {
    spdlog::warn("[vscpl2drv-wire1] Failed to start driver.");
  }

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////
// addEvent2SendQueue
//
//  Add event to send queue (host --> driver --> device)
//

int
CWire1Drv::addEvent2SendQueue(const vscpEvent *pEvent)
{
  pthread_mutex_lock(&m_mutexSendQueue);
  if (m_maxQueueSize && (m_sendQueue.size() >= m_maxQueueSize)) {
    pthread_mutex_unlock(&m_mutexSendQueue);
    spdlog::warn("[vscpl2drv-wire1] Send queue full, dropping event.");
    return VSCP_ERROR_FIFO_FULL;
  }
  m_sendQueue.push_back((vscpEvent *) pEvent);
  sem_post(&m_semSendQueue);
  pthread_mutex_unlock(&m_mutexSendQueue);
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////
// addEvent2ReceiveQueue
//
//  Add event to receive queue (device --> driver --> host)
//

int
CWire1Drv::addEvent2ReceiveQueue(const vscpEvent *pEvent)
{
  pthread_mutex_lock(&m_mutexReceiveQueue);
  if (m_maxQueueSize && (m_receiveQueue.size() >= m_maxQueueSize)) {
    pthread_mutex_unlock(&m_mutexReceiveQueue);
    spdlog::warn("[vscpl2drv-wire1] Receive queue full, dropping event.");
    return VSCP_ERROR_FIFO_FULL;
  }
  m_receiveQueue.push_back((vscpEvent *) pEvent);
  pthread_mutex_unlock(&m_mutexReceiveQueue);
  sem_post(&m_semReceiveQueue);
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////
// addEvent2ReceiveQueue
//

int
CWire1Drv::addEvent2ReceiveQueue(vscpEventEx &ex)
{
  vscpEvent *pev = new vscpEvent();
  if (NULL == pev) {
    spdlog::error("[vscpl2drv-wire1] addEvent2ReceiveQueue - Unable to allocate event storage.");
    return VSCP_ERROR_MEMORY;
  }

  pev->pdata = NULL;

  if (!vscp_convertEventExToEvent(pev, &ex)) {
    spdlog::error("[vscpl2drv-wire1] Failed to convert event from ex to ev.");
    vscp_deleteEvent(pev);
    return VSCP_ERROR_ERROR;
  }

  // The rx-filter is for events from the host: the driver's own events
  // always go to the host
  if (VSCP_ERROR_SUCCESS != addEvent2ReceiveQueue(pev)) {
    vscp_deleteEvent(pev);
    return VSCP_ERROR_FIFO_FULL;
  }

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// openBuses
//

// True on a Raspberry Pi
static bool
isRaspberryPi(void)
{
  std::ifstream in("/proc/device-tree/model");
  std::string model;
  std::getline(in, model);
  return std::string::npos != model.find("Raspberry Pi");
}

// Parse a byte value from a number or a string ("0x18")
static bool
jsonByte(const json &j, uint8_t &value)
{
  try {
    long v;
    if (j.is_number_integer()) {
      v = j.get<long>();
    }
    else if (j.is_string()) {
      v = std::stol(j.get<std::string>(), nullptr, 0);
    }
    else {
      return false;
    }
    if ((v < 0) || (v > 255)) {
      return false;
    }
    value = static_cast<uint8_t>(v);
    return true;
  }
  catch (...) {
    return false;
  }
}

size_t
CWire1Drv::openBuses(void)
{
  closeBuses();

  // The configured sensors
  {
    std::lock_guard<std::mutex> lock(m_sensorMutex);
    m_sensors.clear();
    for (const json &j : m_j_sensors) {
      if (!j.is_object()) {
        spdlog::error("[vscpl2drv-wire1] A sensor must be an object: {}", j.dump());
        continue;
      }
      if (!j.value("enable", true)) {
        continue;
      }
      std::string id = j.value("id", std::string());
      owrom_t rom;
      if (!owRomFromString(id, rom)) {
        spdlog::error("[vscpl2drv-wire1] A sensor needs an 'id' like \"28-00080192afa8\": {}", j.dump());
        continue;
      }
      if (m_sensors.count(rom)) {
        spdlog::error("[vscpl2drv-wire1] Sensor {} is in 'sensors' twice.", id);
        continue;
      }
      sensor_t sensor;
      sensor.rom            = rom;
      sensor.name           = j.value("name", id);
      sensor.index          = m_index;
      sensor.zone           = m_zone;
      sensor.subzone        = m_subzone;
      sensor.offset         = 0;
      sensor.bConfigured    = true;
      sensor.bOwnGuid       = false;
      sensor.bFound         = false;
      sensor.bFirst         = true;
      sensor.failures       = 0;
      sensor.bErrorReported = false;
      readConfigByte(j, "index", sensor.index);
      readConfigByte(j, "zone", sensor.zone);
      readConfigByte(j, "subzone", sensor.subzone);
      readConfigValue(j, "offset", sensor.offset);
      if (j.contains("guid") && j["guid"].is_string()) {
        cguid guid;
        guid.getFromString(j["guid"].get<std::string>());
        memcpy(sensor.guid, guid.getGUID(), 16);
        sensor.bOwnGuid = true;
      }
      if (!owIsTemperatureFamily(rom[0])) {
        spdlog::warn("[vscpl2drv-wire1] Sensor '{}' ({}) is not a temperature sensor the driver knows.",
                     sensor.name,
                     id);
      }
      m_sensors[rom] = sensor;
    }
  }

  // The configured buses
  if (m_j_buses.is_array() && !m_j_buses.empty()) {
    for (const json &j : m_j_buses) {
      openBus(j);
    }
  }
  else {
    // Autodetect: the kernel's buses, and DS2482 bridges on the I2C buses
    CW1Kernel kernel;
    std::string errmsg;
    if (kernel.open(W1_KERNEL_DEFAULT_PATH, errmsg) && !kernel.listMasters().empty()) {
      openBus(json{ { "type", "kernel" } });
    }
    else {
      spdlog::info("[vscpl2drv-wire1] The kernel has no 1-Wire bus master.");
    }

    std::vector<std::string> i2c = m_autodetectI2c;
    if (!m_bAutodetectI2c && isRaspberryPi()) {
      i2c.push_back("/dev/i2c-1"); // The I2C bus on the Raspberry Pi header
    }
    for (const std::string &dev : i2c) {
      for (uint8_t addr = 0x18; addr <= 0x1F; addr++) {
        if (CDs2482::probe(dev, addr)) {
          openBus(json{ { "type", "ds2482" }, { "device", dev }, { "address", addr } });
        }
      }
    }
  }

  // Look for the sensors
  for (bus_t *pbus : m_buses) {
    scanBus(*pbus);
  }
  reportMissingSensors();

  // With more than eight sensors the sensor index of CLASS1.MEASUREMENT
  // (0-7) is not enough
  {
    std::lock_guard<std::mutex> lock(m_sensorMutex);
    if ((m_sensors.size() > 8) && (VSCP_CLASS1_MEASUREMENT == m_vscpClass) && !m_bGuidFromId) {
      spdlog::warn("[vscpl2drv-wire1] {} sensors: CLASS1.MEASUREMENT has sensor index 0-7 only. Use "
                   "'guid-from-id', or 'vscp-class' 65, 1040 or 1060.",
                   m_sensors.size());
    }
  }

  return m_buses.size();
}

///////////////////////////////////////////////////////////////////////////////
// openBus
//

bool
CWire1Drv::openBus(const json &j)
{
  if (!j.is_object()) {
    spdlog::error("[vscpl2drv-wire1] A bus must be an object: {}", j.dump());
    return false;
  }
  if (!j.value("enable", true)) {
    return false;
  }

  std::string type = j.value("type", std::string("kernel"));
  vscp_makeLower(type);
  std::string errmsg;

  if ("kernel" == type) {
    CW1Kernel *pkernel = new CW1Kernel();
    if (!pkernel->open(j.value("path", std::string(W1_KERNEL_DEFAULT_PATH)), errmsg)) {
      spdlog::error("[vscpl2drv-wire1] {}", errmsg);
      delete pkernel;
      return false;
    }
    bus_t *pbus   = new bus_t();
    pbus->type    = busType::KERNEL;
    pbus->name    = j.value("name", "kernel " + pkernel->getPath());
    pbus->device  = pkernel->getPath();
    pbus->address = 0;
    pbus->pkernel = pkernel;
    pbus->pmaster = NULL;
    pbus->roms.resize(1);
    pbus->parasite.resize(1, false);
    pbus->bNoStrongPullupLogged = false;
    m_buses.push_back(pbus);
    std::vector<std::string> masters = pkernel->listMasters();
    spdlog::info("[vscpl2drv-wire1] Using the kernel's 1-Wire buses in {} ({} bus master{}).",
                 pbus->device,
                 masters.size(),
                 (1 == masters.size()) ? "" : "s");
    return true;
  }

  if ("ds2482" == type) {
    std::string device = j.value("device", std::string("/dev/i2c-1"));
    std::vector<uint8_t> addresses;
    if (!j.contains("address") || (j["address"].is_string() && ("auto" == j["address"].get<std::string>()))) {
      for (uint8_t addr = 0x18; addr <= 0x1F; addr++) {
        if (CDs2482::probe(device, addr)) {
          addresses.push_back(addr);
        }
      }
      if (addresses.empty()) {
        spdlog::error("[vscpl2drv-wire1] No DS2482 found on {} (0x18-0x1F).", device);
        return false;
      }
    }
    else {
      uint8_t addr;
      if (!jsonByte(j["address"], addr)) {
        spdlog::error("[vscpl2drv-wire1] 'address' of a DS2482 must be 0x18-0x1F or \"auto\": {}", j.dump());
        return false;
      }
      addresses.push_back(addr);
    }

    bool bOk = false;
    for (uint8_t addr : addresses) {
      CDs2482 *pds = new CDs2482();
      if (!pds->open(device, addr, errmsg)) {
        spdlog::error("[vscpl2drv-wire1] {}", errmsg);
        delete pds;
        continue;
      }
      bus_t *pbus   = new bus_t();
      pbus->type    = busType::DS2482;
      pbus->device  = device;
      pbus->address = addr;
      pbus->pmaster = pds;
      pbus->pkernel = NULL;
      pbus->bNoStrongPullupLogged = false;

      // Channels: the configured ones, or all of a DS2482-800
      if (j.contains("channels") && j["channels"].is_array()) {
        for (const json &c : j["channels"]) {
          uint8_t ch;
          if (!jsonByte(c, ch) || (ch > (pds->isDs2482_800() ? 7 : 0))) {
            spdlog::error("[vscpl2drv-wire1] Channel {} of the DS2482 at 0x{:02X} does not exist.", c.dump(), addr);
            continue;
          }
          pbus->channels.push_back(ch);
        }
      }
      else {
        int n = pds->isDs2482_800() ? 8 : 1;
        for (int ch = 0; ch < n; ch++) {
          pbus->channels.push_back(static_cast<uint8_t>(ch));
        }
      }
      if (pbus->channels.empty()) {
        pbus->channels.push_back(0);
      }
      pbus->roms.resize(pbus->channels.size());
      pbus->parasite.resize(pbus->channels.size(), false);
      char buf[64];
      snprintf(buf, sizeof(buf), "DS2482%s %s 0x%02X", pds->isDs2482_800() ? "-800" : "-100", device.c_str(), addr);
      pbus->name = buf;
      if (j.contains("name") && j["name"].is_string()) {
        pbus->name = j["name"].get<std::string>();
        if (addresses.size() > 1) {
          snprintf(buf, sizeof(buf), " 0x%02X", addr);
          pbus->name += buf;
        }
      }
      m_buses.push_back(pbus);
      spdlog::info("[vscpl2drv-wire1] Using the {} ({} channel{}).",
                   pbus->name,
                   pbus->channels.size(),
                   (1 == pbus->channels.size()) ? "" : "s");
      bOk = true;
    }
    return bOk;
  }

  if (("ds2480b" == type) || ("ds2480" == type) || ("serial" == type)) {
    std::string device = j.value("device", std::string("/dev/ttyUSB0"));
    CDs2480b *pds      = new CDs2480b();
    if (!pds->open(device, errmsg)) {
      spdlog::error("[vscpl2drv-wire1] {}", errmsg);
      delete pds;
      return false;
    }
    bus_t *pbus   = new bus_t();
    pbus->type    = busType::DS2480B;
    pbus->name    = j.value("name", pds->name());
    pbus->device  = device;
    pbus->address = 0;
    pbus->pmaster = pds;
    pbus->pkernel = NULL;
    pbus->channels.push_back(0);
    pbus->roms.resize(1);
    pbus->parasite.resize(1, false);
    pbus->bNoStrongPullupLogged = false;
    m_buses.push_back(pbus);
    spdlog::info("[vscpl2drv-wire1] Using the {}.", pbus->name);
    return true;
  }

  if (("simulate" == type) || ("simulated" == type)) {
    std::string name = j.value("name", std::string("simulated bus"));
    CSimBus *psim    = new CSimBus(name);
    if (j.contains("sensors") && j["sensors"].is_array()) {
      for (const json &s : j["sensors"]) {
        owrom_t rom;
        if (!s.is_object() || !owRomFromString(s.value("id", std::string()), rom)) {
          spdlog::error("[vscpl2drv-wire1] A simulated sensor needs an 'id' like \"28-00080192afa8\": {}", s.dump());
          continue;
        }
        CSimDevice *pdev      = psim->addDevice(rom, s.value("temperature", 21.0));
        pdev->m_bParasite     = s.value("parasite", false);
        pdev->m_bCrcError     = s.value("crc-error", false);
        pdev->m_bPowerOn      = s.value("power-on", false);
        pdev->m_bThermocouple = s.value("thermocouple", false);
        pdev->m_bFault        = s.value("fault", false);
        pdev->m_bPresent      = s.value("present", true);
        pdev->m_resolution    = s.value("resolution", 12);
      }
    }
    bus_t *pbus   = new bus_t();
    pbus->type    = busType::SIMULATE;
    pbus->name    = name;
    pbus->device  = "";
    pbus->address = 0;
    pbus->pmaster = psim;
    pbus->pkernel = NULL;
    pbus->channels.push_back(0);
    pbus->roms.resize(1);
    pbus->parasite.resize(1, false);
    pbus->bNoStrongPullupLogged = false;
    m_buses.push_back(pbus);
    spdlog::info("[vscpl2drv-wire1] Using the {}.", name);
    return true;
  }

  spdlog::error("[vscpl2drv-wire1] Unknown bus type '{}' (kernel, ds2482, ds2480b or simulate).", type);
  return false;
}

///////////////////////////////////////////////////////////////////////////////
// closeBuses
//

void
CWire1Drv::closeBuses(void)
{
  for (bus_t *pbus : m_buses) {
    if (pbus->thread.joinable()) {
      pbus->thread.join();
    }
  }
  for (bus_t *pbus : m_buses) {
    delete pbus->pmaster;
    delete pbus->pkernel;
    delete pbus;
  }
  m_buses.clear();
}

///////////////////////////////////////////////////////////////////////////////
// scanBus
//

void
CWire1Drv::scanBus(bus_t &bus)
{
  if (busType::KERNEL == bus.type) {
    for (const owrom_t &rom : bus.pkernel->listDevices()) {
      if (!owIsTemperatureFamily(rom[0])) {
        if (bus.others.insert(rom).second) {
          std::string family = owFamilyName(rom[0]);
          spdlog::info("[vscpl2drv-wire1] {} on the {} is not a temperature sensor{}.",
                       owRomToString(rom),
                       bus.name,
                       family.empty() ? "" : " (" + family + ")");
        }
        continue;
      }
      if (std::find(bus.roms[0].begin(), bus.roms[0].end(), rom) == bus.roms[0].end()) {
        bus.roms[0].push_back(rom);
        if (m_resolution) {
          std::string errmsg;
          if (!bus.pkernel->setResolution(rom, m_resolution, errmsg)) {
            spdlog::debug("[vscpl2drv-wire1] {}", errmsg);
          }
        }
      }
      sensorFound(rom, bus);
    }
    return;
  }

  COwMaster *pm = bus.pmaster;
  for (size_t ch = 0; ch < bus.channels.size(); ch++) {

    std::string where = bus.name;
    if (busType::DS2482 == bus.type) {
      CDs2482 *pds = static_cast<CDs2482 *>(pm);
      if (!pds->selectChannel(bus.channels[ch])) {
        spdlog::error("[vscpl2drv-wire1] {}: failed to select channel {}: {}",
                      bus.name,
                      bus.channels[ch],
                      pds->getLastError());
        continue;
      }
      if (bus.channels.size() > 1) {
        where += " channel " + std::to_string(bus.channels[ch]);
      }
    }

    std::vector<owrom_t> roms;
    std::string errmsg;
    if (!pm->search(roms, errmsg)) {
      spdlog::error("[vscpl2drv-wire1] {}: search failed: {}", where, errmsg);
      // The devices found before the error are used
    }

    for (const owrom_t &rom : roms) {
      if (!owIsTemperatureFamily(rom[0])) {
        if (bus.others.insert(rom).second) {
          std::string family = owFamilyName(rom[0]);
          spdlog::info("[vscpl2drv-wire1] {} on the {} is not a temperature sensor{}.",
                       owRomToString(rom),
                       where,
                       family.empty() ? "" : " (" + family + ")");
        }
        continue;
      }

      bool bNew = std::find(bus.roms[ch].begin(), bus.roms[ch].end(), rom) == bus.roms[ch].end();
      if (bNew) {
        bus.roms[ch].push_back(rom);

        // Resolution of DS18B20 type sensors (not kept in the EEPROM, so it
        // is set each time the sensor is found)
        if (m_resolution && (0x10 != rom[0])) {
          uint8_t sp[9];
          if (pm->select(rom) && pm->writeByte(OW_CMD_READ_SCRATCHPAD) && pm->readBytes(sp, 9) &&
              (0 == owCrc8(sp, 9)) && !((0x3B == rom[0]) && (sp[4] & 0x80))) {
            uint8_t cfg = static_cast<uint8_t>(((m_resolution - 9) << 5) | 0x1F);
            if (!pm->select(rom) || !pm->writeByte(OW_CMD_WRITE_SCRATCHPAD) || !pm->writeByte(sp[2]) ||
                !pm->writeByte(sp[3]) || !pm->writeByte(cfg)) {
              spdlog::warn("[vscpl2drv-wire1] {}: failed to set the resolution of {}.", where, owRomToString(rom));
            }
          }
        }
      }
      sensorFound(rom, bus);
    }

    // Parasite powered sensors on the channel: Read Power Supply answers 0
    if (!roms.empty()) {
      uint8_t bit = 1;
      if (pm->skipRom() && pm->writeByte(OW_CMD_READ_POWER) && pm->touchBit(1, bit)) {
        bool bParasite = (0 == bit);
        if (bParasite && !bus.parasite[ch]) {
          spdlog::info("[vscpl2drv-wire1] {}: there are parasite powered sensors.", where);
        }
        bus.parasite[ch] = bParasite;
        if (bParasite && !pm->canStrongPullup() && !bus.bNoStrongPullupLogged) {
          spdlog::warn("[vscpl2drv-wire1] {}: parasite powered sensors need a strong pull-up, which the {} "
                       "does not give here. Power the sensors from VDD.",
                       where,
                       bus.name);
          bus.bNoStrongPullupLogged = true;
        }
      }
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// sensorFound
//

void
CWire1Drv::sensorFound(const owrom_t &rom, const bus_t &bus)
{
  std::lock_guard<std::mutex> lock(m_sensorMutex);

  auto it = m_sensors.find(rom);
  if (it != m_sensors.end()) {
    sensor_t &sensor = it->second;
    if (!sensor.bFound) {
      sensor.bFound = true;
      sensor.bus    = bus.name;
      spdlog::info("[vscpl2drv-wire1] Sensor '{}' ({}, {}) on the {}: index {}, zone {}, subzone {}.",
                   sensor.name,
                   owRomToString(rom),
                   owFamilyName(rom[0]),
                   bus.name,
                   sensor.index,
                   sensor.zone,
                   sensor.subzone);
    }
    return;
  }

  if (!m_bAutodetect) {
    spdlog::debug("[vscpl2drv-wire1] {} on the {} is not in 'sensors' (autodetect is off).",
                  owRomToString(rom),
                  bus.name);
    return;
  }

  // The first free sensor index from 'index'
  std::set<uint8_t> indexes;
  for (const auto &s : m_sensors) {
    indexes.insert(s.second.index);
  }
  uint8_t index = m_index;
  while (indexes.count(index) && (index < 255)) {
    index++;
  }

  sensor_t sensor;
  sensor.rom            = rom;
  sensor.name           = owRomToString(rom);
  sensor.index          = index;
  sensor.zone           = m_zone;
  sensor.subzone        = m_subzone;
  sensor.offset         = 0;
  sensor.bConfigured    = false;
  sensor.bOwnGuid       = false;
  sensor.bFound         = true;
  sensor.bFirst         = true;
  sensor.failures       = 0;
  sensor.bErrorReported = false;
  sensor.bus            = bus.name;
  m_sensors[rom]        = sensor;
  spdlog::info("[vscpl2drv-wire1] Found {} ({}) on the {}: index {}, zone {}, subzone {}.",
               sensor.name,
               owFamilyName(rom[0]),
               bus.name,
               sensor.index,
               sensor.zone,
               sensor.subzone);
}

///////////////////////////////////////////////////////////////////////////////
// reportMissingSensors
//

void
CWire1Drv::reportMissingSensors(void)
{
  std::vector<sensor_t> missing;
  {
    std::lock_guard<std::mutex> lock(m_sensorMutex);
    for (auto &s : m_sensors) {
      if (s.second.bConfigured && !s.second.bFound && !s.second.bErrorReported) {
        s.second.bErrorReported = true;
        missing.push_back(s.second);
      }
    }
  }
  for (const sensor_t &sensor : missing) {
    spdlog::error("[vscpl2drv-wire1] Sensor '{}' ({}) is not on any bus.", sensor.name, owRomToString(sensor.rom));
    if (m_bReportErrors) {
      sendSensorError(sensor, VSCP_TYPE_ERROR_HARDWARE);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// readBus
//

void
CWire1Drv::readBus(bus_t &bus)
{
  if (busType::KERNEL == bus.type) {
    if (bus.roms[0].empty()) {
      return;
    }
    // All at once if the kernel lets us, otherwise each sensor converts
    // when it is read
    bool bBulk = bus.pkernel->convertAll();
    for (const owrom_t &rom : bus.roms[0]) {
      if (m_bQuit) {
        return;
      }
      double celsius = 0;
      std::string errmsg;
      bool bOk = bus.pkernel->readTemperature(rom, bBulk, celsius, errmsg);
      sensorResult(rom, bOk, celsius, errmsg);
    }
    return;
  }

  for (size_t ch = 0; ch < bus.channels.size(); ch++) {
    if (m_bQuit) {
      return;
    }
    if (!bus.roms[ch].empty()) {
      readChannel(bus, ch);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// readChannel
//

void
CWire1Drv::readChannel(bus_t &bus, size_t ch)
{
  COwMaster *pm = bus.pmaster;

  if (busType::DS2482 == bus.type) {
    CDs2482 *pds = static_cast<CDs2482 *>(pm);
    if (!pds->selectChannel(bus.channels[ch])) {
      for (const owrom_t &rom : bus.roms[ch]) {
        sensorResult(rom, false, 0, "failed to select channel: " + pds->getLastError());
      }
      return;
    }
  }

  // Start a conversion on all sensors of the channel at once
  bool bParasite = bus.parasite[ch] && pm->canStrongPullup();
  if (!pm->skipRom() || !pm->writeByte(OW_CMD_CONVERT_T, bParasite)) {
    std::string errmsg = pm->getLastError().empty() ? "the conversion did not start" : pm->getLastError();
    for (const owrom_t &rom : bus.roms[ch]) {
      sensorResult(rom, false, 0, errmsg);
    }
    return;
  }

  int convMs = owConversionTimeMs(m_resolution ? m_resolution : 12);
  if (bParasite || bus.parasite[ch]) {
    // The sensors cannot tell when they are done
    std::this_thread::sleep_for(std::chrono::milliseconds(convMs));
    if (bParasite) {
      pm->endStrongPullup();
    }
  }
  else {
    // Externally powered sensors answer 1 in a read slot when done
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(convMs + 250);
    uint8_t bit = 0;
    while (!m_bQuit && pm->touchBit(1, bit) && !bit && (std::chrono::steady_clock::now() < end)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

  for (const owrom_t &rom : bus.roms[ch]) {
    if (m_bQuit) {
      return;
    }
    uint8_t sp[9];
    if (!pm->select(rom) || !pm->writeByte(OW_CMD_READ_SCRATCHPAD) || !pm->readBytes(sp, 9)) {
      sensorResult(rom, false, 0, pm->getLastError().empty() ? "bus error" : pm->getLastError());
      continue;
    }
    bool bAllOnes = true;
    for (uint8_t b : sp) {
      if (0xFF != b) {
        bAllOnes = false;
      }
    }
    if (bAllOnes) {
      sensorResult(rom, false, 0, "the sensor does not answer");
      continue;
    }
    if (0 != owCrc8(sp, 9)) {
      sensorResult(rom, false, 0, "CRC error");
      continue;
    }
    double celsius = 0;
    std::string errmsg;
    bool bOk = owDecodeTemperature(rom[0], sp, celsius, errmsg);
    sensorResult(rom, bOk, celsius, errmsg);
  }
}

///////////////////////////////////////////////////////////////////////////////
// sensorResult
//

void
CWire1Drv::sensorResult(const owrom_t &rom, bool bOk, double celsius, const std::string &errmsg)
{
  sensor_t sensor;
  bool bSendError       = false;
  bool bSendMeasurement = false;
  {
    std::lock_guard<std::mutex> lock(m_sensorMutex);
    auto it = m_sensors.find(rom);
    if (it == m_sensors.end()) {
      return; // Not used (autodetect off)
    }
    sensor_t &s = it->second;

    if (bOk) {
      // 85 C at the first reading is the power-on value: the conversion did
      // not happen (a later 85 C is a temperature)
      if (s.bFirst && (85.0 == celsius)) {
        s.bFirst = false;
        spdlog::debug("[vscpl2drv-wire1] Sensor '{}': power-on value 85 C left out.", s.name);
        return;
      }
      s.bFirst   = false;
      s.failures = 0;
      if (s.bErrorReported) {
        spdlog::info("[vscpl2drv-wire1] Sensor '{}' answers again.", s.name);
        s.bErrorReported = false;
      }
      bSendMeasurement = true;
    }
    else {
      s.failures++;
      spdlog::debug("[vscpl2drv-wire1] Sensor '{}': {} ({} in a row).", s.name, errmsg, s.failures);
      if ((s.failures >= m_errorCount) && !s.bErrorReported) {
        spdlog::error("[vscpl2drv-wire1] Sensor '{}' ({}): {}.", s.name, owRomToString(rom), errmsg);
        s.bErrorReported = true;
        bSendError       = m_bReportErrors;
      }
    }
    sensor = s;
  }

  if (bSendError) {
    sendSensorError(sensor, VSCP_TYPE_ERROR_HARDWARE);
  }

  if (bSendMeasurement) {
    celsius += sensor.offset;
    if (m_bDebug) {
      spdlog::debug("[vscpl2drv-wire1] Sensor '{}': {:.3f} C.", sensor.name, celsius);
    }
    vscpEventEx ex;
    if (!makeMeasurementEvent(ex, sensor, celsius)) {
      spdlog::error("[vscpl2drv-wire1] Failed to make the measurement event of sensor '{}'.", sensor.name);
      return;
    }
    if (VSCP_ERROR_SUCCESS != addEvent2ReceiveQueue(ex)) {
      spdlog::warn("[vscpl2drv-wire1] The measurement of sensor '{}' was dropped (queue full).", sensor.name);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// busThread
//

void
CWire1Drv::busThread(bus_t *pbus)
{
  auto usec      = [](double s) { return std::chrono::microseconds(static_cast<int64_t>(s * 1e6)); };
  auto nextRead  = std::chrono::steady_clock::now();
  auto nextScan  = nextRead + usec(m_rescan);

  while (!m_bQuit) {
    auto now = std::chrono::steady_clock::now();

    if ((m_rescan > 0) && (now >= nextScan)) {
      scanBus(*pbus);
      reportMissingSensors();
      nextScan = std::chrono::steady_clock::now() + usec(m_rescan);
    }

    if (now >= nextRead) {
      readBus(*pbus);
      nextRead += usec(m_interval);
      if (nextRead < now) {
        nextRead = now + usec(m_interval);
      }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

///////////////////////////////////////////////////////////////////////////////
// workerStarted
//

void
CWire1Drv::workerStarted(void)
{
  // The reader threads of the buses
  for (bus_t *pbus : m_buses) {
    pbus->thread = std::thread(&CWire1Drv::busThread, this, pbus);
  }
}

///////////////////////////////////////////////////////////////////////////////
// handleHostEvent
//

void
CWire1Drv::handleHostEvent(const vscpEvent * /*pEvent*/)
{
  // The driver only sends events
}

///////////////////////////////////////////////////////////////////////////////
// poll
//

void
CWire1Drv::poll(void)
{
  // The buses are read by their own threads
}

///////////////////////////////////////////////////////////////////////////////
// convertTemperature
//

double
CWire1Drv::convertTemperature(double celsius, uint8_t unit)
{
  switch (unit) {
    case W1_UNIT_KELVIN:
      return celsius + 273.15;
    case W1_UNIT_FAHRENHEIT:
      return celsius * 1.8 + 32.0;
    default:
      return celsius;
  }
}

// Store a value MSB first
static void
putBigEndian(uint8_t *p, const void *pvalue, size_t size)
{
  const uint8_t *v = static_cast<const uint8_t *>(pvalue);
  for (size_t i = 0; i < size; i++) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    p[i] = v[size - 1 - i];
#else
    p[i] = v[i];
#endif
  }
}

///////////////////////////////////////////////////////////////////////////////
// setEventGuid
//

void
CWire1Drv::setEventGuid(vscpEventEx &ex, const sensor_t &sensor)
{
  if (sensor.bOwnGuid) {
    memcpy(ex.GUID, sensor.guid, 16);
  }
  else if (m_bGuidFromId) {
    // FF:FF:FF:FF:FF:FF:FF:FF + the 1-Wire id: the family code in the MSB
    // byte, the serial number, the CRC in the LSB byte
    memset(ex.GUID, 0xFF, 8);
    ex.GUID[8] = sensor.rom[0];
    for (int i = 0; i < 6; i++) {
      ex.GUID[9 + i] = sensor.rom[6 - i];
    }
    ex.GUID[15] = sensor.rom[7];
  }
  else {
    memcpy(ex.GUID, m_guid.getGUID(), 16);
  }
}

///////////////////////////////////////////////////////////////////////////////
// makeMeasurementEvent
//

bool
CWire1Drv::makeMeasurementEvent(vscpEventEx &ex, const sensor_t &sensor, double celsius)
{
  memset(&ex, 0, sizeof(ex));
  ex.head       = VSCP_PRIORITY_NORMAL;
  ex.vscp_class = m_vscpClass;
  ex.vscp_type  = VSCP_TYPE_MEASUREMENT_TEMPERATURE;
  setEventGuid(ex, sensor);
  vscp_setEventExToNow(&ex);

  switch (m_vscpClass) {

    case VSCP_CLASS1_MEASUREMENT: {
      // Sensor index 0-7 in the data coding byte
      double value = convertTemperature(celsius, m_unit);
      uint8_t idx  = sensor.index & 7;
      if (measurementCoding::STRING == m_coding) {
        return vscp_makeStringMeasurementEventEx(&ex, value, m_unit, idx);
      }
      if (measurementCoding::NORMALIZED == m_coding) {
        uint16_t size = 0;
        if (!vscp_convertFloatToNormalizedEventData(ex.data, &size, value, m_unit, idx)) {
          return false;
        }
        ex.sizeData = size;
        return true;
      }
      return vscp_makeFloatMeasurementEventEx(&ex, static_cast<float>(value), m_unit, idx);
    }

    case VSCP_CLASS1_MEASUREMENT64: {
      // Double, always in the standard unit (Kelvin)
      double value = convertTemperature(celsius, W1_UNIT_KELVIN);
      putBigEndian(ex.data, &value, 8);
      ex.sizeData = 8;
      return true;
    }

    case VSCP_CLASS1_MEASUREMENT32: {
      // Float, always in the standard unit (Kelvin)
      float value = static_cast<float>(convertTemperature(celsius, W1_UNIT_KELVIN));
      putBigEndian(ex.data, &value, 4);
      ex.sizeData = 4;
      return true;
    }

    case VSCP_CLASS1_MEASUREZONE: {
      // Index, zone, subzone, then a normalized integer in the standard unit
      uint8_t buf[VSCP_LEVEL2_MAXDATA];
      uint16_t size = 0;
      double value  = convertTemperature(celsius, W1_UNIT_KELVIN);
      if (!vscp_convertFloatToNormalizedEventData(buf, &size, value, W1_UNIT_KELVIN, 0) || (size > 5)) {
        return false;
      }
      ex.data[0] = sensor.index;
      ex.data[1] = sensor.zone;
      ex.data[2] = sensor.subzone;
      memcpy(ex.data + 3, buf, size);
      ex.sizeData = 3 + size;
      return true;
    }

    case VSCP_CLASS2_MEASUREMENT_STR:
      return vscp_makeLevel2StringMeasurementEventEx(&ex,
                                                     VSCP_TYPE_MEASUREMENT_TEMPERATURE,
                                                     convertTemperature(celsius, m_unit),
                                                     m_unit,
                                                     sensor.index,
                                                     sensor.zone,
                                                     sensor.subzone);

    case VSCP_CLASS2_MEASUREMENT_FLOAT:
      return vscp_makeLevel2FloatMeasurementEventEx(&ex,
                                                    VSCP_TYPE_MEASUREMENT_TEMPERATURE,
                                                    convertTemperature(celsius, m_unit),
                                                    m_unit,
                                                    sensor.index,
                                                    sensor.zone,
                                                    sensor.subzone);
  }

  return false;
}

///////////////////////////////////////////////////////////////////////////////
// sendSensorError
//

void
CWire1Drv::sendSensorError(const sensor_t &sensor, uint16_t type)
{
  vscpEventEx ex;
  memset(&ex, 0, sizeof(ex));
  ex.head       = VSCP_PRIORITY_NORMAL;
  ex.vscp_class = VSCP_CLASS1_ERROR;
  ex.vscp_type  = type;
  setEventGuid(ex, sensor);
  ex.sizeData = 3;
  ex.data[0]  = sensor.index;
  ex.data[1]  = sensor.zone;
  ex.data[2]  = sensor.subzone;
  vscp_setEventExToNow(&ex);
  addEvent2ReceiveQueue(ex);
}

///////////////////////////////////////////////////////////////////////////////
//                           Worker thread
///////////////////////////////////////////////////////////////////////////////

//
// The worker thread takes the events from the host (the driver acts on none
// of them). The buses are read by their own threads (busThread).
//

void *
workerThread(void *pData)
{
  CWire1Drv *pDrv = (CWire1Drv *) pData;
  if (NULL == pDrv) {
    spdlog::error("[vscpl2drv-wire1] workerThread: Invalid CWire1Drv pointer.");
    return NULL;
  }

  spdlog::info("[vscpl2drv-wire1] Worker thread started.");

  pDrv->workerStarted();

  while (!pDrv->m_bQuit) {

    //--------------------------------------------------------------------
    // Wait (max 100 ms) for an event from the host to send to the device
    //--------------------------------------------------------------------

    bool bEventAvailable = false;

    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == -1) {
      continue;
    }
    ts.tv_nsec += 50 * 1000000L; // 50 ms
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_sec++;
      ts.tv_nsec -= 1000000000;
    }
    if (sem_timedwait(&pDrv->m_semSendQueue, &ts) == 0) {
      bEventAvailable = true;
    }

    if (bEventAvailable && !pDrv->m_bQuit) {

      // Get the event from the send queue
      vscpEvent *pEvent = NULL;
      pthread_mutex_lock(&pDrv->m_mutexSendQueue);
      if (!pDrv->m_sendQueue.empty()) {
        pEvent = pDrv->m_sendQueue.front();
        pDrv->m_sendQueue.pop_front();
      }
      pthread_mutex_unlock(&pDrv->m_mutexSendQueue);

      if (NULL == pEvent) {
        continue;
      }

      if (pDrv->m_bDebug) {
        std::string str;
        vscp_convertEventToString(str, pEvent);
        spdlog::debug("[vscpl2drv-wire1] Event from host: {}", str);
      }

      if (vscp_doLevel2Filter(pEvent, &pDrv->m_rxfilter)) {
        pDrv->handleHostEvent(pEvent);
      }
      vscp_deleteEvent_v2(&pEvent);
    }

    // Periodic work (readings, timers, polling)
    pDrv->poll();
  }

  spdlog::info("[vscpl2drv-wire1] Worker thread terminated.");

  return NULL;
}
