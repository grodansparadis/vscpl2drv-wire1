# CMakeLists.txt
#
# Build instructions for the vscpl2drv-wire1 driver (Linux: Raspberry Pi
# 32/64-bit and other Linux computers).
#
# Copyright (c) 2000-2026 Åke Hedman and contributors, the VSCP Project
#
# SPDX-License-Identifier: MIT
#
# This file is distributed under the MIT license.
# See LICENSE for the complete license text.
#

cmake_minimum_required(VERSION 3.5)

# Parse version from version.h file FIRST
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h" VERSION_H_CONTENT)

# Extract and validate the year.month.patch components.
foreach(COMPONENT MAJOR MINOR PATCH)
    string(REGEX MATCH "#define[ \t]+VSCPL2DRV_WIRE1_${COMPONENT}_VERSION[ \t]+([0-9]+)" VERSION_MATCH "${VERSION_H_CONTENT}")
    if(NOT VERSION_MATCH)
        message(FATAL_ERROR "Missing or invalid VSCPL2DRV_WIRE1_${COMPONENT}_VERSION in src/version.h")
    endif()
    set(VERSION_${COMPONENT} "${CMAKE_MATCH_1}")
endforeach()

# Construct year.month.patch version string.
set(PROJECT_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")

project(vscpl2drv-wire1 VERSION ${PROJECT_VERSION} LANGUAGES CXX C)
set(PACKAGE_AUTHOR "Ake Hedman, the VSCP Project")

# The driver uses Linux kernel interfaces
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "vscpl2drv-wire1 works on Linux only (Raspberry Pi and other Linux computers).")
endif()

message(STATUS "Project version: ${PROJECT_VERSION}")

# Create cmake directory if it doesn't exist and configure version header
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cmake")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/version_generated.h"
    @ONLY
)

SET(MAJOR_VERSION "${VERSION_MAJOR}")
SET(MINOR_VERSION "${VERSION_MINOR}")
SET(PATCH_VERSION "${VERSION_PATCH}")

SET(CPACK_PACKAGE_DESCRIPTION "1-Wire temperature sensor driver")
SET(CPACK_PACKAGE_DESCRIPTION_SUMMARY "VSCP level II driver that reads 1-Wire temperature sensors (DS18B20 and others) through the Linux kernel or DS2482 and DS2480B adapters and reports the temperatures")
SET(CPACK_PACKAGE_VENDOR "the VSCP Project")
SET(CPACK_PACKAGE_CONTACT "akhe@vscp.org")
SET(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")

set(APP_LOW_NAME "vscpl2drv-wire1")
set(APP_URL "https://github.com/grodansparadis/vscpl2drv-wire1")

# Man build and install
add_subdirectory(man)

## --- C++20 build flags ---
set(CMAKE_CXX_STANDARD 20)

# 64-bit file offsets and inode numbers on 32-bit systems (armhf): without
# them reading a folder whose entries have large inode numbers fails
add_compile_definitions(_FILE_OFFSET_BITS=64)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

# Build locations
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

option(BUILD_SHARED_LIBS "Build using shared libraries" ON)
option(BUILD_TESTING "Build the tests" ON)

# Where the VSCP daemon looks for Level II drivers
set(VSCP_LEVEL2_DRV_DIR /var/lib/vscp/drivers/level2/)

# Generate position-independent code (-fPIC)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Disable abi warnings (nlohmann, ARM)
add_compile_options(-Wno-psabi)

include(GNUInstallDirs)

#   ===========================  cpack  ===========================
IF(EXISTS "${CMAKE_ROOT}/Modules/CPack.cmake")
  INCLUDE(InstallRequiredSystemLibraries)

  SET(CPACK_SET_DESTDIR ON)
  SET(CPACK_PACKAGING_INSTALL_PREFIX "/var/lib/vscp/drivers")
  SET(CPACK_GENERATOR "DEB" "RPM" "TGZ" "ZIP")

  set(CPACK_PACKAGE_NAME ${APP_LOW_NAME})
  SET(CPACK_PACKAGE_VERSION_MAJOR "${MAJOR_VERSION}")
  SET(CPACK_PACKAGE_VERSION_MINOR "${MINOR_VERSION}")
  SET(CPACK_PACKAGE_VERSION_PATCH "${PATCH_VERSION}")
  SET(CPACK_PACKAGE_FILE_NAME "${CMAKE_PROJECT_NAME}_${MAJOR_VERSION}.${MINOR_VERSION}.${PATCH_VERSION}")
  SET(CPACK_SOURCE_PACKAGE_FILE_NAME "${CMAKE_PROJECT_NAME}_${MAJOR_VERSION}.${MINOR_VERSION}.${PATCH_VERSION}")

  # name_version_architecture.deb, so the arm64, armhf and amd64 packages
  # have different names
  SET(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  SET(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  SET(CPACK_DEBIAN_PACKAGE_DEPENDS " libexpat-dev, libssl-dev")
  SET(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
  SET(CPACK_DEBIAN_PACKAGE_SECTION "network")

  SET(CPACK_COMPONENTS_ALL Libraries ApplicationData)
  INCLUDE(CPack)
ENDIF(EXISTS "${CMAKE_ROOT}/Modules/CPack.cmake")

set(CMAKE_INCLUDE_CURRENT_DIR ON)

include(FetchContent)

set(VSCP_FETCH_CONTENT_OPTIONS)
if(NOT CMAKE_VERSION VERSION_LESS "3.18")
  list(APPEND VSCP_FETCH_CONTENT_OPTIONS SOURCE_SUBDIR "__vscp_sources_only__")
endif()
if(NOT CMAKE_VERSION VERSION_LESS "3.24")
  list(APPEND VSCP_FETCH_CONTENT_OPTIONS DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()

FetchContent_Declare(
  vscp
  # Only a handful of VSCP source files are compiled directly into the driver,
  # so a pinned source tarball is used instead of the whole repository.
  # Get URL_HASH
  # curl -sL https://codeload.github.com/grodansparadis/vscp/tar.gz/<commit> | sha256sum
  URL https://codeload.github.com/grodansparadis/vscp/tar.gz/1071f20f5335bfacc96708e138304da9a2678e33
  URL_HASH SHA256=48072258dc476030667bab6559d43c1162b1e2a861eb455144f475b862089d5e
  ${VSCP_FETCH_CONTENT_OPTIONS}
)
if(CMAKE_VERSION VERSION_LESS "3.18")
  FetchContent_GetProperties(vscp)
  if(NOT vscp_POPULATED)
    FetchContent_Populate(vscp)
  endif()
else()
  FetchContent_MakeAvailable(vscp)
endif()

FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.17.0
)
FetchContent_MakeAvailable(spdlog)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.12.0
)
FetchContent_MakeAvailable(nlohmann_json)

find_package(OpenSSL REQUIRED)
include(FindEXPAT)
find_package(EXPAT REQUIRED)

set(VSCP_COMMON_SOURCES
  ${vscp_SOURCE_DIR}/src/vscp/common/guid.cpp
  ${vscp_SOURCE_DIR}/src/vscp/common/vscpdatetime.cpp
  ${vscp_SOURCE_DIR}/src/vscp/common/vscphelper.cpp
  ${vscp_SOURCE_DIR}/src/vscp/common/vscphelperlogging.cpp
  ${vscp_SOURCE_DIR}/src/vscp/common/vscphelperlogging-forward.cpp
  ${vscp_SOURCE_DIR}/src/common/vscphelper-common.cpp
  ${vscp_SOURCE_DIR}/src/common/vscpbase64.c
  ${vscp_SOURCE_DIR}/src/common/vscp-aes.c
  ${vscp_SOURCE_DIR}/src/common/crc.c
  ${vscp_SOURCE_DIR}/src/common/crc8.c
  ${vscp_SOURCE_DIR}/src/common/vscpmd5.c
)

add_library(vscp-common STATIC ${VSCP_COMMON_SOURCES})
target_include_directories(vscp-common PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${vscp_SOURCE_DIR}/src/vscp/common
  ${vscp_SOURCE_DIR}/src/common
  ${EXPAT_INCLUDE_DIRS}
)
target_link_libraries(vscp-common PUBLIC
  spdlog::spdlog_header_only
  nlohmann_json::nlohmann_json
  OpenSSL::Crypto
  ${EXPAT_LIBRARIES}
)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# The driver: all sources in src/
file(GLOB DRIVER_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(${PROJECT_NAME} ${DRIVER_SOURCES})

target_compile_definitions(${PROJECT_NAME} PRIVATE
    PROJECT_VERSION_MAJOR=${VERSION_MAJOR}
    PROJECT_VERSION_MINOR=${VERSION_MINOR}
    PROJECT_VERSION_PATCH=${VERSION_PATCH}
    PROJECT_VERSION="${PROJECT_VERSION}"
)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_BINARY_DIR})
target_link_libraries(${PROJECT_NAME} PRIVATE
  m
  dl
  Threads::Threads
  OpenSSL::SSL
  OpenSSL::Crypto
  vscp-common
)

# Tests: load the driver through the Level II driver API with simulated
# hardware and check what it does
if(BUILD_TESTING AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test-wire1.cpp)
  enable_testing()
  # The 1-Wire code and the simulated bus are built into the test too: it
  # emulates a DS2480B adapter on a pseudo terminal
  add_executable(test-wire1 ./tests/test-wire1.cpp ./src/onewire.cpp ./src/owsim.cpp)
  target_include_directories(test-wire1 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${vscp_SOURCE_DIR}/src/vscp/common
    ${vscp_SOURCE_DIR}/src/common
  )
  target_link_libraries(test-wire1 PRIVATE dl Threads::Threads)
  add_dependencies(test-wire1 ${PROJECT_NAME})
  add_test(NAME test-wire1 COMMAND test-wire1 $<TARGET_FILE:${PROJECT_NAME}>)
  set_tests_properties(test-wire1 PROPERTIES TIMEOUT 120)
endif()

# Install
install(TARGETS ${PROJECT_NAME}
        LIBRARY DESTINATION ${VSCP_LEVEL2_DRV_DIR})
install(FILES ${CMAKE_SOURCE_DIR}/resources/linux/wire1.json
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/vscpl2drv-wire1/")
