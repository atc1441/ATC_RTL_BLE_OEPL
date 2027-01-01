# EL122R2CRN 12.2" BWR / RTL8762ESL

This project adds a build for the **SoluM EL122R2CRN 12.2" BWR** electronic
shelf label. It sits next to `ATC_RTL_BLE_OEPL_8762ESL` and
`ATC_RTL_BLE_OEPL_8762ESL_97` so the 5.85" and 9.7" builds stay untouched, and
it starts from the 9.7" port: same SoC, same SDK, same software SPI.

Contributed through
[issue #9](https://github.com/atc1441/ATC_RTL_BLE_OEPL/issues/9).

## Hardware

| Item | EL122R2CRN |
|---|---|
| SoC | Realtek RTL8762ESL |
| Display | 12.2" BWR |
| Resolution | 960 x 768 |
| OEPL hardware type | `0x2D` |
| Controller RAM | two banks of 960 x 384, selected by command |
| EPD RAM planes | Black/white (`0xA4`) + red (`0xA6`) per bank |
| BUSY polarity | HIGH = busy |
| External image flash | 512 KiB |

The pinout is the same as in the EL097R2CRN board support: RESET `P0_0`,
D/C `P0_1`, CS `P0_2`, CLK `P0_4`, EPD_PWR `P0_5`, MOSI `P0_6`, BS `P3_2`,
BUSY `P3_3`.

## The two banks

The panel is driven as two 960 x 384 memory banks rather than one 960 x 768
frame. Both banks use the same data entry mode that worked on the hardware
(`0x02`, X decreasing, Y increasing, X window 959..0, Y window 0..383); the
bank is chosen by the high bit of the RAM command.

The two physical halves sit 180 degrees apart. Turning the second half with
the controller's own address modes made the other half go solid red, which
points at an interaction between the hardware entry modes. So the second half
is turned **in software** instead:

- every logical row selects its Y address explicitly (383, 382, … 0) instead
  of relying on the automatic direction,
- the X counter is set per colour plane,
- for the horizontal half of the turn, the OEPL-to-EPD bit and byte reversal
  that the first bank needs and the reversal the rotation needs cancel out, so
  the rotated bank receives each row in the order it arrives.

Everything stays row by row: no full-frame buffer in RAM, for RAW and for
compressed images alike, and the status screen uses the same path.

Three build options are available; change **one at a time** and `make clean`
in between:

```bash
make EL122_SLAVE_SW_ROTATE=0   # no software rotation of the second bank
make EL122_FIRST_BANK=0        # swap which half goes into which bank
make EL122_BOOT_SCREEN_ON_START=1   # draw the boot screen on every reset
```

The boot screen is off by default, so a reset leaves the picture that is on
the panel alone until a client sends a new one.

## External image-flash layout

A 960 x 768 BWR image needs `960 * 768 / 8 * 2 = 184320` bytes, so one slot
plus its header is rounded up to a 4 KiB boundary at `0x2E000` (188416 bytes)
and there is room for exactly one image before the OTA staging area:

```text
0x00000 - 0x2DFFF   image slot (one)
0x45000 - 0x69FFF   OTA staging area (unchanged)
0x7F000             optional flash self-test sector (self-test disabled)
```

Those bounds are checked at compile time, so a layout that no longer fits
fails the build instead of the panel.

The firmware also **refuses image transfers** unless the external flash
answers with a plausible JEDEC capacity (at least 512 KiB), and it rejects a
RAW image whose size is not exactly one or two planes, rather than erasing a
slot for data that cannot fit the panel.

## Building

From the repository root:

```bash
cd ATC_RTL_BLE_OEPL_8762ESL_122/gcc
make
```

Output: `bin/ATC_OEPL_BLE_8762_EL122.bin`. The project reuses the SDK, loader,
vendor system image and header tool of `ATC_RTL_BLE_OEPL_8762ESL`, so it only
builds inside this repository.

## Flashing

The application lives at `0x832000`, the same address as the other RTL8762ESL
builds. With a working system image already on the tag, only the application
needs writing:

```bash
make flash-pt COM_PORT=COM3
```

Do not use `flash-all-pt` on a tag that already runs: it rewrites the vendor
system image as well.

## Tests

`tests/` holds host tests that need no hardware:

```bash
bash tests/check_host.sh
```

- `check_geometry.c` — the panel geometry, the bank split and the flash
  layout, including that the image slot is sector aligned and ends before the
  OTA area.
- `check_draw_banks.c` — the real `drawing.c` against a mock controller: for
  RAW 1bpp and 2bpp (and, where the host has zlib headers, for compressed
  images too) it checks that all four 46080-byte bank planes are written, that
  every row address is selected exactly once, and that every pixel byte
  matches what the software rotation should produce.

These verify the firmware's own arithmetic on the host, without a tag.
