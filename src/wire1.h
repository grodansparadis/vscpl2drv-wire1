// wire1.h:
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
//  The main driver class of the 1-Wire driver. It finds 1-Wire temperature
//  sensors (DS18B20, DS18S20, DS1822, DS1825, MAX31850, DS28EA00) on the
//  kernel's 1-Wire buses and on DS2482 and DS2480B adapters, reads them at
//  the configured interval and sends the temperatures as VSCP measurement
//  events in the configured unit.
// ----------------------------------------------------------------------------

#if !defined(VSCP_WIRE1_DRV_H__INCLUDED_)
#define VSCP_WIRE1_DRV_H__INCLUDED_


#include <chrono>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>
#include <string>

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <semaphore.h>
#include <syslog.h>
#include <unistd.h>

#include <time.h>

#include <guid.h>
#include <vscp.h>

#include <nlohmann/json.hpp> // Needs C++11  -std=c++11

#include "spdlog/sinks/rotating_file_sink.h"
#include "spdlog/spdlog.h"

#include "onewire.h"
#include "owsim.h"
#include "w1kernel.h"

// https://github.com/nlohmann/json
using json = nlohmann::json;

// Maximum number of events in the send queue
const uint16_t MAX_ITEMS_IN_QUEUE = 32000;

#define DRIVER_COPYRIGHT "Copyright © 2000-2026 Ake Hedman, the VSCP Project, https://www.vscp.org"

// Temperature units (the VSCP unit codes of a temperature)
#define W1_UNIT_KELVIN     0
#define W1_UNIT_CELSIUS    1
#define W1_UNIT_FAHRENHEIT 2

// Data coding of CLASS1.MEASUREMENT events
enum class measurementCoding { FLOAT, STRING, NORMALIZED };

// Kinds of 1-Wire buses
enum class busType { KERNEL, DS2482, DS2480B, SIMULATE };

// A temperature sensor
struct sensor_t {
  owrom_t rom;             // 1-Wire ROM id
  std::string name;        // Name in the log
  uint8_t index;           // Sensor index of its events
  uint8_t zone;            // Zone of its events
  uint8_t subzone;         // Subzone of its events
  double offset;           // Correction added to the reading (degrees C)
  bool bConfigured;        // In 'sensors' (not found by autodetection)
  bool bOwnGuid;           // The events have the sensor's own GUID
  uint8_t guid[16];        // The sensor's GUID
  bool bFound;             // Found on a bus
  bool bFirst;             // No reading yet (85 C is the power-on value)
  int failures;            // Failed readings in a row
  bool bErrorReported;     // CLASS1.ERROR sent
  std::string bus;         // The bus it is on
};

// A 1-Wire bus
struct bus_t {
  busType type;
  std::string name;                       // Name in the log
  std::string device;                     // I2C bus, serial port or kernel folder
  uint8_t address;                        // DS2482 I2C address
  std::vector<uint8_t> channels;          // DS2482-800 channels (one list per channel below)
  COwMaster *pmaster;                     // DS2482, DS2480B, simulated bus
  CW1Kernel *pkernel;                     // The kernel's buses
  std::vector<std::vector<owrom_t>> roms; // The sensors on each channel
  std::vector<bool> parasite;             // A channel has parasite powered sensors
  std::set<owrom_t> others;               // Other devices (logged once)
  bool bNoStrongPullupLogged;             // Logged that parasite power is not supported
  std::thread thread;                     // Reader thread
};

class CWire1Drv {

public:
  CWire1Drv(void);
  ~CWire1Drv(void);

  /*!
    @brief Init and start the driver
    @param path Path to configuration file (or JSON configuration string)
    @param pguid Pointer to GUID for the driver
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int open(std::string &path, const uint8_t *pguid);

  /*!
    @brief Close the driver
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int close(void);

  /*!
    @brief Load configuration from file or JSON string
    @param path Path to configuration file or a JSON configuration string
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
            VSCP_ERROR_PARSING if there is a parsing error.
  */
  int doLoadConfig(std::string &path);

  /*!
    @brief Save configuration to file
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int doSaveConfig(void);

  /*!
    @brief Start the driver worker thread
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int start(void);

  /*!
    @brief Stop the driver worker thread
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int stop(void);

  /*!
    @brief Restart the driver worker thread
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int restart(void);

  /*!
    @brief Add an event to the send queue (host --> driver --> device)

    Events written to the driver by the host application (for example the
    VSCP daemon) end up here. The worker thread picks them up and should
    deliver them to the device/service this driver interfaces.

    @param pEvent Pointer to the VSCP event. The driver takes over ownership
      of the event and will free it when it has been handled.
    @return VSCP_ERROR_SUCCESS on success, otherwise VSCP error code.
  */
  int addEvent2SendQueue(const vscpEvent *pEvent);

  /*!
    @brief Add an event to the receive queue (device --> driver --> host)

    Call this method when the device/service this driver interfaces has
    produced data that should be sent as a VSCP event to the host
    application.

    @param pEvent Pointer to the VSCP event. The driver takes over ownership
      of the event and will free it when it has been handled.
    @return VSCP_ERROR_SUCCESS on success, otherwise VSCP error code.
  */
  int addEvent2ReceiveQueue(const vscpEvent *pEvent);

  /*!
    @brief Add an event ex to the receive queue (device --> driver --> host)
    @param ex Reference to the VSCP event ex
    @return VSCP_ERROR_SUCCESS on success, otherwise VSCP error code.
  */
  int addEvent2ReceiveQueue(vscpEventEx &ex);

  /*!
    @brief Open the configured buses, or find them (the kernel's buses and
      DS2482 bridges), and look for the sensors on them
    @return Number of buses that are used
  */
  size_t openBuses(void);

  /*!
    @brief Stop the reader threads and close the buses
  */
  void closeBuses(void);

  /*!
    @brief Open one bus from its configuration
    @param j The bus configuration
    @return true on success (the bus is added to m_buses)
  */
  bool openBus(const json &j);

  /*!
    @brief Look for sensors on a bus
    @param bus The bus
  */
  void scanBus(bus_t &bus);

  /*!
    @brief Read all sensors of a bus and send their measurement events
    @param bus The bus
  */
  void readBus(bus_t &bus);

  /*!
    @brief Read the sensors on one channel of a bus (DS2482, DS2480B, simulated)
  */
  void readChannel(bus_t &bus, size_t ch);

  /*!
    @brief A sensor was found on a bus: use it (configured or autodetect)
    @param rom The sensor
    @param bus The bus
  */
  void sensorFound(const owrom_t &rom, const bus_t &bus);

  /*!
    @brief The result of reading a sensor
    @param rom The sensor
    @param bOk true if there is a temperature
    @param celsius The temperature
    @param errmsg Why there is no temperature
  */
  void sensorResult(const owrom_t &rom, bool bOk, double celsius, const std::string &errmsg);

  /*!
    @brief Report the configured sensors that are not on any bus
  */
  void reportMissingSensors(void);

  /*!
    @brief The reader thread of a bus
  */
  void busThread(bus_t *pbus);

  /*!
    @brief Convert a temperature in degrees Celsius to a unit
    @param celsius Temperature in degrees Celsius
    @param unit W1_UNIT_KELVIN, _CELSIUS or _FAHRENHEIT
    @return The temperature in the unit
  */
  static double convertTemperature(double celsius, uint8_t unit);

  /*!
    @brief Set the GUID of a sensor's event: the sensor's own, the one from
      its 1-Wire id ('guid-from-id') or the driver's
  */
  void setEventGuid(vscpEventEx &ex, const sensor_t &sensor);

  /*!
    @brief Make the measurement event of a temperature
    @param ex Event to fill in (GUID, class, type, data)
    @param sensor The sensor
    @param celsius Temperature in degrees Celsius
    @return true on success
  */
  bool makeMeasurementEvent(vscpEventEx &ex, const sensor_t &sensor, double celsius);

  /*!
    @brief Send CLASS1.ERROR for a sensor (open thermocouple, converter lost)
    @param sensor The sensor
    @param type Error type
  */
  void sendSensorError(const sensor_t &sensor, uint16_t type);

  /*!
    @brief Called by the worker thread when it starts
  */
  void workerStarted(void);

  /*!
    @brief Act on an event from the host (it has passed the rx-filter)
    @param pEvent The event
  */
  void handleHostEvent(const vscpEvent *pEvent);

  /*!
    @brief Periodic work, called by the worker thread between events
  */
  void poll(void);

public:
  /// Parsed Config file
  json m_j_config;

  // ------------------------------------------------------------------------

  // * * * Configuration

  /// Path to configuration file
  std::string m_path;

  /// True if config is remote writable
  bool m_bWriteEnable;

  /// Filters events we are not interested in
  vscpEventFilter m_rxfilter;

  /////////////////////////////////////////////////////////
  //                   Thermocouples
  /////////////////////////////////////////////////////////

  double m_interval;                         // Seconds between readings
  uint8_t m_unit;                            // Unit of the temperatures
  uint16_t m_vscpClass;                      // Class of the measurement events
  measurementCoding m_coding;                // Data coding (CLASS1.MEASUREMENT)
  uint8_t m_index;                           // First sensor index for found sensors
  uint8_t m_zone;                            // Zone for found sensors
  uint8_t m_subzone;                         // Subzone for found sensors
  bool m_bAutodetect;                        // Use sensors not in 'sensors'
  bool m_bGuidFromId;                        // Events with the sensor's 1-Wire GUID
  int m_resolution;                          // 9-12 bits, 0 to leave it as it is
  double m_rescan;                           // Seconds between searches for sensors (0: at start only)
  int m_errorCount;                          // Failed readings in a row before an error is reported
  bool m_bReportErrors;                      // Send CLASS1.ERROR for sensors that fail
  json m_j_buses;                            // Configured buses
  json m_j_sensors;                          // Configured sensors
  bool m_bAutodetectI2c;                     // 'autodetect-i2c' was given
  std::vector<std::string> m_autodetectI2c;  // I2C buses to look for DS2482 bridges on

  std::vector<bus_t *> m_buses;              // The buses in use
  std::map<owrom_t, sensor_t> m_sensors;     // The sensors (configured and found)
  std::mutex m_sensorMutex;                  // Protects m_sensors

  bool m_bEnableFileLog;                       // True to enable logging
  spdlog::level::level_enum m_fileLogLevel;    // log level
  std::string m_fileLogPattern;                // log file pattern
  std::string m_path_to_log_file;              // Path to logfile
  uint32_t m_max_log_size;                     // Max size for logfile before rotating occurs
  uint16_t m_max_log_files;                    // Max log files to keep
  bool m_bConsoleLogEnable;                    // True to enable logging to console
  spdlog::level::level_enum m_consoleLogLevel; // log level
  std::string m_consoleLogPattern;             // Console log pattern

  // ------------------------------------------------------------------------

  bool m_bQuit;  // Flag to indicate that the worker thread should quit
  bool m_bDebug; // Debug flag (gives extra debug output)
  cguid m_guid;  // Driver GUID

  sem_t m_semReceiveQueue; // Semaphore for receive queue
  pthread_mutex_t m_mutexReceiveQueue;   // Mutex for receive queue
  std::list<vscpEvent *> m_receiveQueue; // Receive queue

  sem_t m_semSendQueue; // Semaphore for send queue
  pthread_mutex_t m_mutexSendQueue;   // Mutex for send queue
  std::list<vscpEvent *> m_sendQueue; // Send queue

  pthread_t m_workerThread; // Worker thread for the driver

private:
  uint16_t m_maxQueueSize; // Max size of send/receive queues
};

#endif // !defined(VSCP_WIRE1_DRV_H__INCLUDED_)
