
# ATC_RTL_BLE_OEPL

[![Build firmware](https://github.com/atc1441/ATC_RTL_BLE_OEPL/actions/workflows/build-release.yml/badge.svg)](https://github.com/atc1441/ATC_RTL_BLE_OEPL/actions/workflows/build-release.yml)

<p align="center">
  <img src="Overview.jpg" width="600">
</p>

Custom E-Paper firmware for Realtek RTL8762ESL and RTL8752HJL microcontrollers. This firmware enables the integration of E-Paper displays (Electronic Shelf Labels / ESL) into the **OpenEPaperLink** ecosystem, using either Bluetooth Low Energy (BLE) or 802.15.4 wireless communication.

## Features
- **OpenEPaperLink Compatibility:** Full support of the OEPL protocol for image updates via Bluetooth Low Energy (BLE) or 802.15.4.
- **Image Formats:** Supports RAW formats (1bpp, 2bpp(BWR/BWRY)) as well as ZLIB compressed images for faster transmission.
- **Memory Management:** Efficient use of external SPI flash (EEPROM) to store up to 5 images in different slots.
- **OTA Updates:** Support for Over-the-Air firmware updates via BLE.
- **Ultra-Low Power:** Optimized for minimal power consumption using the Deep Sleep mode (DLPS) of the Realtek chips.
- **Battery Monitoring:** Integrated measurement and transmission of battery voltage to the Access Point.

## Supported & Tested Models
Every supported hardware type gets its own firmware binary. The file name contains
the panel/tag type and is intentionally kept below 32 characters, because the
OpenEPaperLink AP cannot handle longer firmware file names.

| Firmware file | Chip | Radio | Panel / tag | OEPL type | Build |
|---|---|---|---|---|---|
| `ATC_OEPL_BLE_8752_ELM35.bin` | RTL8752HJL | BLE | **ELM35R2C4P** 3.5" BWRY, 224x480 | `0x53` | `make PANEL=ELM35` |
| `ATC_OEPL_BLE_8752_FPC7909.bin` | RTL8752HJL | BLE | **FPC-7909 / ELM75R8B4C** 7.5" BWRY, 800x480 | `0x4C` | `make PANEL=FPC7909` |
| `ATC_OEPL_BLE_8752_HINK28.bin` | RTL8752HJL | BLE | **HINK-E0276A01 / EL028R8B4C** 2.8" BWRY, 128x296 | `0x6E` | `make PANEL=HINK` |
| `ATC_OEPL_BLE_8762_EL058.bin` | RTL8762ESL | BLE | **EL058R2CRN** 5.85" BWR, 272x792 | `0x41` | `make` |
| `ATC_OEPL_BLE_8762_EL097.bin` | RTL8762ESL | BLE | **EL097R2CRN** 9.7" BWR, 960x672 | `0x2E` | `make` |
| `ATC_OEPL_ZB_8752_ELM35.bin` | RTL8752HJL | 802.15.4 | **ELM35R2C4P** 3.5" BWRY, 224x480 | `0x53` | `make` |

## Prebuilt Firmware
Every push to `main` builds all of the firmware files above and publishes them,
with a version number, under
[Releases](https://github.com/atc1441/ATC_RTL_BLE_OEPL/releases) (see
`.github/workflows/build-release.yml`). Just download the `.bin` of your tag type
there, no toolchain needed.

## Project Structure
The repository contains separate projects for the supported chip and hardware variants:

<p align="center">
  <img src="RTL8752HJL_Chip.jpg" width="300" title="RTL8752HJL">
  <img src="RTL8762ESL_Chip.jpg" width="300" title="RTL8762ESL">
</p>

- `ATC_RTL_BLE_OEPL_8752HJL/`: BLE firmware for the RTL8752HJL chip.
- `ATC_RTL_BLE_OEPL_8762ESL/`: BLE firmware for the RTL8762ESL chip.
- `ATC_RTL_BLE_OEPL_8762ESL_97/`: BLE firmware for the EL097R2CRN 9.7" BWR tag based on RTL8762ESL.
- `ATC_RTL_ZB_OEPL_8752HJL/`: OEPL(802.15.4) firmware for the RTL8752HJL chip (see below). PLEASE NOTE: This firmware has a breaking bug and hangs after a few hours of working fine, its something with the radio not recovering after sleep

### ATC_RTL_ZB_OEPL_8752HJL - 802.15.4 Variant

This firmware implements the OpenEPaperLink protocol over **IEEE 802.15.4** instead of BLE, targeting the **RTL8752HJL** chip. Although the project is named with a "ZB" (Zigbee) prefix - reflecting the 802.15.4 radio layer used by the chip's SDK - it does **not** run standard Zigbee. It uses the **custom OEPL 802.15.4 protocol**, which is incompatible with regular Zigbee coordinators.


## Prerequisites
Before you start, ensure the following tools are installed:
- **ARM GNU Toolchain:** `arm-none-eabi-gcc` (must be in your PATH).
- **Make:** To run the build scripts.
- **Python 3:** Required for the flashing tool.
- **PySerial:** Install the dependency with:
  ```bash
  pip install pyserial
  ```

## Compiling
1. Navigate to the `gcc` folder of the desired project:
   ```bash
   cd ATC_RTL_BLE_OEPL_8752HJL/gcc
   # OR
   cd ATC_RTL_BLE_OEPL_8762ESL/gcc
    # OR
    cd ATC_RTL_BLE_OEPL_8762ESL_97/gcc
   # OR
   cd ATC_RTL_ZB_OEPL_8752HJL/gcc
   ```
2. Start the compilation process:
   ```bash
   make
   ```
   For **RTL8752HJL BLE** a plain `make` builds a separate binary for every
   supported panel. A single panel can be built with:
   ```bash
   make PANEL=ELM35     # ELM35R2C4P 3.5" (upstream default)
   make PANEL=FPC7909   # Solum 7.5" FPC-7909
   make PANEL=HINK      # Solum 2.8" HINK-E0276A01
   ```
   `make names` lists the resulting file names, `make clean` removes all build
   output. The panel is a compile time option (`src/panel_config.h`), each panel
   therefore uses its own object directory `build/<PANEL>/`.

   The finished binary files will be located in the `bin/` subfolder, one `.bin`
   per hardware type (see the table above).

   The build appends the Realtek MP header with `prepend_header.exe`. On
   Linux/macOS this Windows tool can be run through wine:
   ```bash
   make PREPEND="wine prepend_header.exe"
   ```

## Flashing
Flashing is done serially via a USB-to-UART adapter.

<p align="center">
  <img src="Flashing_Pinout.jpg" width="600">
</p>

### Hardware Preparation
1. **Wiring:**
   - Adapter **TX** -> SoC **RX**
   - Adapter **RX** -> SoC **TX**
   - Adapter **3.3V** -> SoC **VCC** (Ensure 3.3V is used, higher voltage may damage the chip!)
   - Connect common **GND**.
2. **Download Mode:**
   - **Manual:** Connect the **DL pin** of the tag to **GND** and restart the tag (power cycle or reset). The chip is now in bootloader mode.
   - **Automatic:** You can also use an "auto-reset" circuit (like the one used in ESP32 boards). Connect the adapter's **DTR** and **RTS** signals to the SoC's **RST** and **DL** pins respectively. The flashing tool will then automatically enter the bootloader.

### Flashing Process
The `Makefile` contains predefined commands for flashing. You can specify the COM port directly.

- **Full Flash (Initial installation):**
  Writes both the system blob and the actual firmware.
  ```bash
  make flash-all-pt COM_PORT=COM3
  ```

- **Firmware Update Only:**
  Writes only the app firmware (faster, for subsequent changes).
  ```bash
  make flash-pt COM_PORT=COM3
  ```

*The flash targets of the RTL8752HJL BLE project build and flash one panel, add
`PANEL=` to select it, for example `make flash-pt PANEL=FPC7909 COM_PORT=COM3`.*

*Note: The `-pt` (passthrough) suffix opens a terminal for serial logs after flashing. Exit this with `Ctrl+C`.*

## Usage
After a successful flash, the tag restarts and sends Bluetooth advertisements.

There are several ways to interact with the flashed tag:
- **OpenEPaperLink Access Point:** An OEPL AP can find and manage the tag. The unique ID (MAC address) is displayed in the logs during startup.
- **Home Assistant:** The tag can be integrated into Home Assistant using the [OEPL Integration](https://github.com/OpenEPaperLink/Home_Assistant_Integration).
- **Web-based Upload Tool:** You can upload images directly from your browser using this tool: [ATC_BLE_OEPL_Image_Upload](https://atc1441.github.io/ATC_BLE_OEPL_Image_Upload.html).

---
Based on Realtek RTL8762E SDK v1.5.0 and RTL8752H v1.3.0 SDK.
**Note on Licensing:** All files originating from the Realtek SDK remain under the original license and ownership of Realtek.
