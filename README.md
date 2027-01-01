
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
- **Readable log over BLE:** what the tag prints on its UART can be followed over a BLE connection, so a tag on a wall can be watched without a wire to it (see below).
- **Hangs up an unused connection:** a BLE link costs power for as long as it is open, so a tag that has received nothing for five minutes disconnects by itself and goes back to advertising. A transfer keeps the link for as long as it runs.
- **Reports what the panel shows:** the advertisement carries a CRC of the image version that is on the display plus a wake-up reason, so an AP notices a restart or a picture that came from somewhere else and sends its content again (see below).

### What the tag reports over BLE
The advertisement is the OEPL manufacturer block (company id `0x1337`, version
byte `2`), with two fields appended behind the version 2 layout:

| off | len | field |
|---|---|---|
| 0 | 2 | company id `0x1337` |
| 2 | 1 | advertisement version, `2` |
| 3 | 2 | OEPL hardware type |
| 5 | 2 | firmware version (`FIRMWARE_VERSION`) |
| 7 | 2 | capabilities, `CAPABILITY_ADV_EXTENDED` (`0x0200`) says the last 3 bytes are present |
| 9 | 2 | battery, mV |
| 11 | 1 | temperature, °C |
| 12 | 1 | advertisement counter |
| 13 | 2 | **image CRC**: CRC-16/CCITT-FALSE over the 8 version bytes of the image on the panel, `0x313E` (the CRC of eight zeroes) while the tag shows its own status screen |
| 15 | 1 | **wake-up reason**: event counter in the high nibble, reason in the low one; `0x08` after a restart, `0x00` once a client has served the tag |

The version byte stays `2` on purpose: a receiver that only knows version 2
reads its own 13 bytes and ignores the rest, while a receiver that knows these
fields reads them because the manufacturer data is 3 bytes longer. Raising the
version would make the tag disappear from every receiver that does not know
the new number.

The full 8-byte image version does not fit in an advertisement. It can be read
over a connection with the BLE command `35` (`BLE_CMD_GET_IMG_VER`, no
payload), answered with `215` (`BLE_CMD_ACK_IMG_VER`): 8 bytes image version,
2 bytes of the same CRC, 1 byte image slot (`0xFF` when the panel shows no
transferred image).

### The tag's log over BLE
Command `34` (`BLE_CMD_LOG_STREAM`) with payload `01` starts the stream, `00`
stops it. While it runs, the tag sends what it prints as `214`
(`BLE_CMD_ACK_LOG_DATA`) — the payload is the text and nothing else. Text that
has been sent is dropped from the tag's ring buffer, so nothing arrives twice.

The ring is 512 bytes and is taken from the heap the first time a client asks,
so a tag nobody follows pays nothing for it; a tag that prints faster than the
connection carries the text away drops its oldest lines. The stream switches
itself off when the connection ends, so it is never left running for whoever
connects next.

Streaming does not keep the connection alive by itself: the idle timeout above
counts what the tag *receives*, and text it sends out is not a sign that anyone
is still listening. [The upload
page](https://atc1441.github.io/ATC_BLE_OEPL_Image_Upload.html) shows it under
Tag Info.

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
| `ATC_OEPL_BLE_8762_EL122.bin` | RTL8762ESL | BLE | **EL122R2CRN** 12.2" BWR, 960x768 | `0x2D` | `make` |
| `ATC_OEPL_ZB_8752_ELM35.bin` ⚠️ | RTL8752HJL | 802.15.4 | **ELM35R2C4P** 3.5" BWRY, 224x480 | `0x53` | `make` |

⚠️ **Only** `ATC_OEPL_ZB_8752_ELM35.bin`, the 802.15.4 (`ZB`) variant, has a known
stability bug and stops working after a few hours, see
[Known issue](#zb-known-issue). **All BLE firmware files above are not affected
and work fine.**

## Prebuilt Firmware
Every push to `main` builds all of the firmware files above and publishes them
under [Releases](https://github.com/atc1441/ATC_RTL_BLE_OEPL/releases) (see
`.github/workflows/build-release.yml`). Just download the `.bin` of your tag type
there, no toolchain needed.

### Firmware version
All projects share **one** version, defined in
[`common/firmware_version.h`](common/firmware_version.h):

```c
#define FIRMWARE_VERSION 0x0057
```

This single value is

- reported to the OpenEPaperLink AP (BLE advertisement / 802.15.4 TagInfo),
- shown on the boot/status screen of the tag as `FW: v0057`,
- the GitHub release tag: `FIRMWARE_VERSION 0x0057` is published as release
  **`v0057`**.

So the version of a release is exactly the version the tag reports to the AP.
Bump that one define to make a new version, the CI build fails if a project
starts defining its own `FIRMWARE_VERSION` again. Pushing without bumping it
replaces the release of the current version instead of adding a new one.

## Project Structure
The repository contains separate projects for the supported chip and hardware variants:

<p align="center">
  <img src="RTL8752HJL_Chip.jpg" width="300" title="RTL8752HJL">
  <img src="RTL8762ESL_Chip.jpg" width="300" title="RTL8762ESL">
</p>

- `ATC_RTL_BLE_OEPL_8752HJL/`: BLE firmware for the RTL8752HJL chip.
- `ATC_RTL_BLE_OEPL_8762ESL/`: BLE firmware for the RTL8762ESL chip.
- `ATC_RTL_BLE_OEPL_8762ESL_97/`: BLE firmware for the EL097R2CRN 9.7" BWR tag based on RTL8762ESL.
- `ATC_RTL_BLE_OEPL_8762ESL_122/`: BLE firmware for the EL122R2CRN 12.2" BWR tag based on RTL8762ESL (see its own [README](ATC_RTL_BLE_OEPL_8762ESL_122/README_EL122R2CRN.md)).
- `common/`: shared across all projects, currently the firmware version (see above).
- `ATC_RTL_ZB_OEPL_8752HJL/`: OEPL(802.15.4) firmware for the RTL8752HJL chip (see below). ⚠️ **Experimental, this project alone has a known stability bug** - it stops working after a few hours, see [Known issue](#zb-known-issue). The three BLE projects above are not affected.

### ATC_RTL_ZB_OEPL_8752HJL - 802.15.4 Variant

This firmware implements the OpenEPaperLink protocol over **IEEE 802.15.4** instead of BLE, targeting the **RTL8752HJL** chip. Although the project is named with a "ZB" (Zigbee) prefix - reflecting the 802.15.4 radio layer used by the chip's SDK - it does **not** run standard Zigbee. It uses the **custom OEPL 802.15.4 protocol**, which is incompatible with regular Zigbee coordinators.

<a id="zb-known-issue"></a>

#### Known issue: the 802.15.4 firmware stops working after a few hours

> [!WARNING]
> **This affects only the 802.15.4 / `ZB` firmware of this chapter
> (`ATC_RTL_ZB_OEPL_8752HJL` / `ATC_OEPL_ZB_8752_ELM35.bin`).**
> The BLE firmware (`ATC_RTL_BLE_OEPL_8752HJL`, `ATC_RTL_BLE_OEPL_8762ESL`,
> `ATC_RTL_BLE_OEPL_8762ESL_97`) works fine and is **not** affected by any of
> the following.
>
> **The 802.15.4 firmware is experimental, do not use it for a tag you depend on.**
>
> It works fine after flashing, receives images and sleeps as expected,
> but after a few hours of normal operation the 802.15.4 radio does not come back
> up after a sleep cycle: the PHY grant never arrives (`mac_GrantPHYStatus()`
> keeps failing), the tag stops talking to the AP and stops updating its display.
>
> What is already in the firmware to limit the damage, and still is not enough:
>
> - a 30 second AON watchdog, paused while the chip is in DLPS
>   (`AON_WDG_Config(1, 30000, 1, 1)` in `ATC_RTL_ZB_OEPL_8752HJL/src/main.c`),
> - a self reboot when the radio does not come up, which carries the current
>   channel through the reset reason, so the tag can rejoin the AP without a
>   visible display refresh (`0xE0 | chIdx` in `show_phy_error_and_reset()`,
>   `ATC_RTL_ZB_OEPL_8752HJL/src/zigbee.c`).
>
> The tag can recover from single occurrences this way, but it still ends up dead
> after a few hours, so the root cause is not fixed. It is most likely a
> radio/power management (DLPS) interaction in the Realtek 802.15.4 stack that is
> not understood yet.
>
> **If you want a tag that keeps running, flash the BLE firmware of the same
> chip instead, that one is stable.** Help with debugging the 802.15.4 radio
> wakeup is very welcome.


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
    cd ATC_RTL_BLE_OEPL_8762ESL_122/gcc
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
