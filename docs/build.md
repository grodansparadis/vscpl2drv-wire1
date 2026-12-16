# Build the driver from source

The driver is built with CMake on Linux: on the Raspberry Pi itself (32-bit or 64-bit Raspberry Pi OS), on another Linux computer, or cross-compiled for the Pi on a PC. The VSCP common code, [spdlog](https://github.com/gabime/spdlog) and [nlohmann/json](https://github.com/nlohmann/json) are fetched by CMake (`FetchContent`): you need a compiler, CMake, OpenSSL and expat. No 1-Wire library (owfs, libusb) is needed: the driver uses the Linux kernel interfaces directly.

## On the Raspberry Pi or another Linux computer

Install the prerequisites (Raspberry Pi OS, Debian, Ubuntu):

```bash
sudo apt update
sudo apt install build-essential cmake git libssl-dev libexpat1-dev pandoc
```

pandoc is optional; it makes the man page.

Build:

```bash
git clone https://github.com/grodansparadis/vscpl2drv-wire1.git
cd vscpl2drv-wire1
./build-unix.sh
```

or by hand:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

The driver is *build/libvscpl2drv-wire1.so*. Install it with

```bash
sudo cmake --install build
```

and make packages (Debian, RPM, TGZ, ZIP) with

```bash
cd build
cpack
```

## Cross-compiling for the Raspberry Pi

On a Debian bookworm PC (the base of Raspberry Pi OS 12), for 64-bit Raspberry Pi OS (arm64):

```bash
sudo dpkg --add-architecture arm64
sudo apt update
sudo apt install cmake g++-aarch64-linux-gnu libssl-dev:arm64 libexpat1-dev:arm64
cmake -S . -B build-arm64 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
  -DCPACK_DEBIAN_PACKAGE_ARCHITECTURE=arm64 \
  -DOPENSSL_INCLUDE_DIR=/usr/include \
  -DOPENSSL_SSL_LIBRARY=/usr/lib/aarch64-linux-gnu/libssl.so \
  -DOPENSSL_CRYPTO_LIBRARY=/usr/lib/aarch64-linux-gnu/libcrypto.so \
  -DEXPAT_INCLUDE_DIR=/usr/include -DEXPAT_LIBRARY=/usr/lib/aarch64-linux-gnu/libexpat.so
cmake --build build-arm64 --parallel
cpack --config build-arm64/CPackConfig.cmake -G DEB -B build-arm64/packages
```

For 32-bit Raspberry Pi OS (armhf) use `armhf`, `g++-arm-linux-gnueabihf`, `arm-linux-gnueabihf` and `CMAKE_SYSTEM_PROCESSOR=armv7l` in the same places. The CI builds both this way.

## Tests

The build makes *test-wire1*, which loads the driver through the Level II driver API with simulated 1-Wire buses (the sensors are simulated bit by bit), a folder laid out like the kernel's */sys/bus/w1/devices* and a DS2480B adapter emulated on a pseudo terminal, and checks the search, the measurement events, the interval, the units, autodetection and the error events. Run it with

```bash
ctest --test-dir build --output-on-failure
```

The CI runs it on every push: on Linux x86-64, and for arm64 and armhf under QEMU.

## CMake presets

*CMakePresets.json* has the presets `linux-debug` and `linux-release`:

```bash
cmake --preset linux-release
cmake --build build/linux-release
```

[filename](./bottom-copyright.md ':include')
