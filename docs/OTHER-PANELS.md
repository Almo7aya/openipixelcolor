# Other panels

What is known about iPixel Color panels other than the tested 32 × 32 one: the families openipixelcolor now
has untested builds for (below, [The MVSilicon families](#the-mvsilicon-families)), and the ones it doesn't run
on yet, collected for a future port (see
[Porting to another iPixel Color board](../CONTRIBUTING.md#porting-to-another-ipixel-color-board)). Sources are
listed at the end; facts from other projects are described in our own words, no code is copied.

## Boards

| Board | Seen in | Firmware lives in | Recovery if an install goes wrong |
|---|---|---|---|
| MVSilicon P2064AF2 (NDS32) | 32 × 32 (this project) | the chip's own 2 MiB flash | none: no programming port, so a build that can't take updates stays |
| JieLi AC6951C (BR23 family) | a 16 × 32 and a 32 × 16 panel; probably also the 32-wide board mapped in iPixel-CFW #3 | probably an external SPI flash chip (ZBIT ZB25VQ32, 4 MiB) | the flash chip can be read and written with a clip (below) |
| JieLi AC635N | 48 × 24 (firmware 23.x), 64 × 32 (24.x), the flexible 32 × 16 (17.x), 96 × 16 (18.x) and 192 × 32 (29.x); updated through JieLi's library (below) | the chip's 1 MiB flash, in two program banks | JieLi's USB download mode (needs JieLi's USB updater); the second bank may let a failed update fall back (not verified) |

The model byte names the size, not the board: two panels of the same size may have different boards (see
"MECHA" models below). That is why the web app goes by the stock firmware's family (its major version) as well
as the model byte before it installs.

## Firmware families

The stock firmware reports its version in the `0x8005` reply (bytes 4-5 the main chip, 6-7 the Bluetooth
module, each shown as major.minor). The major number names the firmware family: each family is one board
design, with its own update files.

| Panel | Model byte | Stock firmware | Takes the update path openipixelcolor uses (`0xC000`) | Source |
|---|---|---|---|---|
| 32 × 32, P2064AF2 | `81` | 3.x (3.17) | Yes: it is that firmware's own update path | this project |
| 48 × 24 | `89` | 23.09 (2025, Bluetooth module 1.15), later 23.11 | No: the family updates through JieLi's update service on another Bluetooth service (below; the panel never answered `0xC000`). openipixelcolor installs through that service instead (`firmware-jieli`, untested) | [issue #1](https://github.com/Almo7aya/openipixelcolor/issues/1), pypixelcolor #12, the app |
| 192 × 32 | `8F` | 29.12 (Bluetooth module 1.22) | Not tried. A separate Bluetooth chip, and an update the panel pulls piece by piece after `05 00 AA 55 02` (below); openipixelcolor's build for it doesn't talk to that chip yet, so it isn't released | ipixel-ble, the app, the 29.12 file |

## How the iPixel Color app updates each family

From the iPixel Color app for Android (version 3.8.1). The app turns the version into one number,
major × 100 + minor (3.17 → 317), asks the vendor's update server for that family's newest file, and installs
it one of two ways:

| Families (major) | How the app installs an update |
|---|---|
| 2, 3, 4, 5, 7, 8, 10, 13, 16 | Its own update commands on the normal command service: the first is `0D 00 00 C0 <blocks> <CRC32> <size>`, the same announce (`0xC000`) openipixelcolor uses |
| 11, 12, 14, 15, 17, 18, 19, 21-27 | JieLi's update library, on the Bluetooth service `AE00` (write `AE01`, notify `AE02`) |
| 28-33, 36, 38-45 | Its own update commands again; the update file is picked with two IDs from the panel's Bluetooth advertisement. For the 29.x family the app sends `05 00 AA 55 02` and the panel then asks for the file piece by piece (below) |

Families 2-16 that update the first way (2, 3, 4, 5, 7, 8, 10, 13, 16) also share the update file format of
our board: the same byte encoding, and the same bootloader header (`FHD\x03` at `0xD4`) once decoded. They run on
the same MVSilicon chip family as the 32 × 32 board, with the same update path (next section).

The larger and newer families run other firmware, some on JieLi chips. The 48 × 24 went from 23.09 to 23.11
through JieLi's library. Nothing should be installed on a panel before its family's update path is known (the
web app installs only on panels of a family with a build).

## The MVSilicon families

What their vendor firmware shows, studied the same way as the 32 × 32 board's ([HARDWARE.md](HARDWARE.md)). All of
them use the same update layout (staging at `0x108000`, update record at `0x1FF000`), the same Bluetooth link to
the module (SPI slave and UART2), the same key, the same LED controller and LED data DMA. openipixelcolor has a
build for each (`firmware/boards.json`); only family 3 has been tried on a real panel.

| Families | Panel | Model byte | How the panel is driven | RAM their firmware uses |
|---|---|---|---|---|
| 3, 8, 13 | 32 × 32 | `81` | 32 rows × 12 brightness slots × 32 pixels (`0x180` bytes a row), one row per DMA load; row address A-E on P1.8-12 from a DMA ring; identical in all three | up to `0x2001921C` (3), `0x200185D4` (8, 13) |
| 2, 4, 5, 7, 10, 16 | 64 × 64 | `80` (family 2 starts as `00`, the Wi-Fi model) | two RGB data triples (a byte: a pixel of the top half in bits 5-3, the one 32 rows below in bits 2-0), 8 bit planes of 32 lines × 64 pixels, 16 lines (`0x400` bytes) per DMA load, 24 loads a frame (the same 12 slots, each in two halves); the LED controller drives row address A-D, P1.12 is E; shift clock twice as fast, 64 pixels a line | up to `0x2002A2CC` (7) - `0x2002B988` (2, 4) |

Other differences: families 8 and 13 keep fewer items in their own picture store (101 against 200); families 5,
8, 10, 13 and 16 make P0.31 an output; the default orientation is the same quarter turn as on the 32 × 32 board
everywhere except families 5, 10 and 16 (one step further). The 64 × 64 builds draw at 32 × 32 and show it at
twice the size, so every effect, clock face, text, picture and animation works on them as it is.

## "MECHA" models

Some model bytes stand for two products. The app tells them apart by two IDs in the manufacturer data of the
panel's Bluetooth advertisement (a 4-digit and a 2- or 3-digit number):

| Model byte | Usual model | With IDs `0001` / `55`, `56` or `57` |
|---|---|---|
| `81` | 32 × 32 | `55`: a 32 × 32 "MECHA" model |
| `82` | 32 × 16 | `56`: a 16 × 32 "MECHA" model |
| `89` | 48 × 24 | `57`: a 48 × 24 "MECHA" model |
| `94` | 16 × 16 "MECHA" | (always) |

Web Bluetooth can't read the advertisement without an experimental browser feature, so the web app can't tell
these apart yet.

## JieLi boards

What others found on boards with the JieLi AC6951C (iPixel-CFW and pypixelcolor #13; the chip's markings are
sanded off, it was identified by its logo and pin-out):

- **Flash chip:** the pictures, and probably the firmware, live on the external SPI flash: disturbing its lines
  makes the panel show "Flash ERR". It can be read with a CH341A programmer and an 8-pin SOIC clip; hold the
  chip's `KEY` pin to ground first, which keeps the chip in reset and the LEDs off (iPixel-CFW's guide;
  skipping it damaged a panel). If the firmware is on it, a backup of that chip means a port to these boards
  can always be undone.
- **USB:** the USB pads show nothing on their own. JieLi chips enter a USB download mode when they see a
  special key (`0x16EF`) on the USB lines right at power-up (kagaimiq's jl-uboot-tool).
- **Button and pads:** `KEY` to ground while starting gives a production test mode. The button: short press
  rotates the picture, long press turns the panel off, double press shows demo scenes.
- **LEDs:** not quite HUB75, as far as was measured. Six FM6124 drivers take one red, one green and one blue
  data line from the chip for all 32 columns, and four TC7262 decoders switch the lines on in turn. A pin
  table, measured with a multimeter and maybe not exact, is in iPixel-CFW issue #3.
- **Tools:** JieLi's AC695N SDK, a partial AC6951 SDK with a Linux download tool, JieLi's tool pages, and
  kagaimiq's jielie notes on the chip family (iPixel-CFW issue #1). JieLi also has an Android app for
  Bluetooth updates; whether these panels accept it is not known.

## The JieLi panels

From the vendor's update files 23.11 (the file the app installs on 48 × 24 panels with the IDs `0001` / `15`),
17.16 (32 × 16, `0001` / `06`), 18.21 (96 × 16, `0001` / `07`) and 29.12 (192 × 32, `0001` / `22`) and the
programs inside them, read with JieLi's own disassembler. The port that uses these facts is in
[`firmware-jieli`](../firmware-jieli): built and installable from the web app, not tried on a real panel yet.
All four share the chip, the flash layout, the model key and JieLi's update scheme; the details below are the
48 × 24's, then what the others do differently.

- **Chip:** JieLi AC635N ("br23" in JieLi's AC63 SDK) with 1 MiB of flash and two program banks. The program
  runs from flash at `0x1E00120` and starts with the same start-up code as programs built with JieLi's public
  AC63 SDK.
- **Update file (`.ufw`):** a header, a list of entries and their data: four images of the flash (256-byte or
  4 KiB sectors, two layouts of the reserved areas; the panel's update code picks the one that matches its
  flash), JieLi's update loader, the build settings and a few small blocks made by JieLi's packing tool.
  Headers are scrambled with a fixed 16-bit key (`0xFFFF`), the program and the small blocks with this model's
  key (`0xDB62`). `firmware-jieli/tools/ufw_pack.py` describes the format and rebuilds the vendor's file byte
  for byte from its parts.
- **Checks on the panel** (names from the SDK's update library): the product ID in the file must match the
  panel's (`TR2410R003`), the file's key must match the panel's, and every part carries a CRC16.
- **LEDs:** one red, one green and one blue data line, driven by the program bit by bit:

  | Signal | Pin |
  |---|---|
  | Red, green, blue data | PC0, PC1, PC2 |
  | Shift clock | PA5 |
  | Latch | PA2 |
  | Output enable (high = dark) | PA3 |
  | Row address A-E | PA6-PA10 |

  48 columns are shifted for each row, the rightmost first. Each of the 24 rows has its own address: rows 0-15
  use addresses 0-15, rows 16-23 use 24-31. A timer interrupt shows one row of one bit plane at a time; the
  five top bits of each colour are lit for 100, 200, 400, 800 and 1600 timer ticks.
- **Other pins:** an external SPI flash chip on SPI2 in the SDK's pin set "B" (clock on USB D+, data out on USB
  D-, data in on PA13) with chip select PB11 (probably the picture store), a reset key on PB01 (held for 8
  seconds) and a debug UART named in the settings on PA05 / PB05 (PA05 is the LED clock while the program runs).
- **Updates:** JieLi's update service on the Bluetooth service `0xAE00`. Both ends first prove they know a
  fixed link key, with Bluetooth's E1 function and the fixed address `11 22 33 33 22 11` (the key is in JieLi's
  public SDK). Then packets `FE DC BA | flag | opcode | length | body | EF`: target info (`0x03`), the bytes of
  the file the panel asks to check (`0xE1`, `0xE2`), update mode (`0xE3`), then the panel asks for the file
  piece by piece (`0xE8`, `0xE5`) and writes it to its other bank, the result (`0xE6`) and a restart (`0xE7`).
  The iPixel Color app first sends `04 00 02 C0` on the panel's own command service. `webui/js/jlota.js`
  does the same.
- **64 × 32** (24.11, `TR2410R004`, IDs `0001` / `16`): Bluetooth and JieLi's update service on the AC635N, as on
  the 48 × 24; the LEDs as on the 192 × 32 below (two data lines per colour, PB7 read once at start chooses the
  parallel port when low), 64 columns.
- **32 × 16 and 96 × 16:** the same pins as the 48 × 24, 16 rows at addresses 0-15. The stock firmware uses
  eight bit planes, the lower four lit only while the next row's data is being shifted in.
- **192 × 32, Bluetooth and updates:** this board's AC635N doesn't run Bluetooth: a separate Bluetooth chip
  (the "BT" version the panel reports) talks to it over a fast UART on PB9/PB10, with SPI1 for larger data.
  The app updates it by writing `05 00 AA 55 02` to the command characteristic: the panel blanks its screen,
  echoes the five bytes and hands the link to JieLi's standard UART update code. From then on the panel asks
  for the parts of the `.ufw` it needs: a 12-byte notification `0C 00 A5 5A <offset u32> <length u32>`, which
  the app answers with `<length + 12 u16> A5 5A`, the same eight bytes and that many bytes of the file (in
  writes of up to 509 bytes). It reads only the header, the flash image that matches its flash and that
  image's program area, writes them to the bank that isn't running, checks it and restarts;
  `05 00 AA 55 01` means it worked. It checks the product ID (`TR2412R011`), the key and the CRCs, not who
  made the file. (From the app and the 29.12 program; how the Bluetooth chip turns the panel's UART frames
  into these notifications is inferred.)
- **192 × 32, the link to the Bluetooth chip:** UART2 at 3 Mbaud 8N1 on PB9 (to the chip) and PB10 (from
  it), and SPI1 with the AC635N as the slave (clock PB0, data in PB2, PB3 low while the chip sends). For each
  packet the phone writes, the chip first sends its length (2 bytes) on the UART, then clocks the whole packet
  in over SPI. Replies go back as bare packets on the UART. The chip decides the name, the advertisement (with
  the IDs) and the MTU by itself; nothing is sent to it at start. Its own message `0xC005` is answered with
  `08 00 05 C0 00 01 16 8F` once the panel has started. The stock firmware reports the Bluetooth version "1.22"
  as a constant of its own. The web app does the same in `webui/js/pullota.js` (boards.json
  `"update": "pull"`), with a time limit the app doesn't have: some failures send no status, so after 25 s
  without a request it stops and asks for the panel to be switched off and on. While the board isn't
  released it installs only after the debug menu's "Allow installing unreleased boards".
- **192 × 32:** two data lines per colour: PC0-PC2 for the top 16 rows, PC3-PC5 for the bottom 16, 16 row
  addresses. The stock firmware reads PB7 at start: held low, the chip's parallel port sends a row's bytes
  (one per column, the colour bits on its data lines D2-D7, which are PC0-PC5) with its write strobe on PA12 as
  the shift clock, and the row address is on PA5-PA8; otherwise the program clocks PA5 itself and the address
  is on PA6-PA10. Five bit planes, as on the 48 × 24.
- **Product IDs** in the update files: `TR2311R003` (32 × 16), `TR2311R002` (96 × 16), `TR2412R011` (192 × 32).
  Other boards share the families: 17.06 (`TR2403R005`, no write-protect table), 18.17 (`TR2401R010`, the
  parallel port) and 29.08 (the same product ID as 29.12, IDs `0001` / `30`).

## Model byte

Byte 4 of the `0x8001` reply names the model; the table is in [PROTOCOL.md](PROTOCOL.md#matrix-size). Seen on
real panels so far: `81` 32 × 32, `83` 64 × 16, `85` 64 × 20, `89` 48 × 24 and `8F` 192 × 32 (the last two
from ipixel-atom-rhythm).

## The reply to the time command (`0x8001`)

- Byte 4 is the model byte.
- Byte 10 is a password flag: the app treats `1` as "password set" (`FF` is seen when there is none). Only the
  iPixel Color app checks the password: the panel still takes commands, the password travels in plain text,
  and the clear command removes it (pypixelcolor #63).
- Some panels don't always answer it. ipixel-atom-rhythm asks again every 2 s, for up to 6 s, before it sends
  anything else. The web app asks once and waits 4 s.

## How the stock firmware takes content

For reference, as ipixel-ble and ipixel-atom-rhythm describe it for panels of any size. Values are
little-endian, and every command starts with its 2-byte length.

- **Files** (text, pictures, GIFs, saved on the panel): the payload is split into frames of at most 12288
  bytes. Each frame starts with a 15-byte header: frame length (2), data type (2: `00 01` text, `02 00`
  picture, `03 00` GIF), option (1: 0 first frame, 2 the next ones), total payload length (4), CRC32 of the
  whole payload (4), a marker (1: 2 for a GIF, else 0) and the save slot (1). Pictures are PNG files and GIFs
  are GIF files at the panel's size. The panel answers each frame with 5 bytes starting `05`; the last byte is
  0 invalid command, 1 next frame, 2 no space, 3 complete. The app uses 12288-byte frames for models `00`,
  `80` and `81`, and 4096-byte frames for the others.
- **Live frames** (shown, not saved): first `05 00 04 01 01` (live drawing on; `… 00` turns it off), then raw
  RGB, 3 bytes a pixel, row by row from the top, in blocks of at most 12288 bytes:
  `<length> 00 00 <0 first block, 2 the next ones> <width × height × 3, 4 bytes> <RGB>`. The panel answers
  `05 00 00 00 01` for the next block and `05 00 00 00 02` at the end of a picture. A 192 × 32 panel takes
  about 2.4 pictures a second. Without live drawing on, the panel shows its Bluetooth sign over each picture.
- **Pixels:** `<length> 05 01 00 R G B x0 y0 x1 y1 …`. Coordinates are single bytes, so panels wider than 255
  pixels can't be drawn this way.
- **Music bars:** `10 00 01 02 <style 0-4> <11 levels 0-15>`, drawn by the panel in its own layout (on 48 × 24:
  8 bars shown twice).
- **Writes:** large panels drop writes without response; write with response and wait for each answer (the
  web app already does).

Brightness (`0x8004`), power (`0x0107`) and the time are the same commands openipixelcolor accepts (see
[Commands compatible with the vendor app](PROTOCOL.md#commands-compatible-with-the-vendor-app)).

## What a port still needs

- Photos of the board with the chip markings readable (or, when they are sanded off, the chip's logo and
  pin-out).
- The update path of that firmware family: a recording of the iPixel Color app updating the panel, or, on a
  JieLi board, a backup of the flash chip and a way to write it.

Reports come in through the **Support for another panel** issue form, which the web app opens with the
panel's details filled in.

## Sources

- [Issue #1](https://github.com/Almo7aya/openipixelcolor/issues/1): a 48 × 24 panel on stock firmware 23.11.
- The iPixel Color app for Android, version 3.8.1, and the update files its server hands out: studied for the
  facts above (how each family updates, the "MECHA" models, frame sizes, how each MVSilicon family drives its
  panel). Nothing from them is in this repository.
- [RigsbyPaul/ipixel-ble](https://github.com/RigsbyPaul/ipixel-ble) (MIT): a Home Assistant integration for
  these panels, tested on 192 × 32 panels.
- [RigsbyPaul/ipixel-atom-rhythm](https://github.com/RigsbyPaul/ipixel-atom-rhythm): music bars on these panels
  from an ESP32-S3, tested on 48 × 24 and 192 × 32 panels. No licence file: only facts are taken from it.
- [lucagoc/pypixelcolor](https://github.com/lucagoc/pypixelcolor) (MIT): the model byte table; issues
  [#12](https://github.com/lucagoc/pypixelcolor/issues/12) (48 × 24 versions),
  [#13](https://github.com/lucagoc/pypixelcolor/issues/13) (the JieLi chip),
  [#63](https://github.com/lucagoc/pypixelcolor/issues/63) (the password); the
  [guide to Android Bluetooth logs](https://github.com/lucagoc/pypixelcolor/blob/main/docs/guides/android_ble_logs.md).
- [lucagoc/iPixel-CFW](https://github.com/lucagoc/iPixel-CFW): a custom firmware attempt for the JieLi boards,
  with the [flash chip guide](https://github.com/lucagoc/iPixel-CFW/blob/main/docs/dumping_spi_flash.md) and
  issues [#1](https://github.com/lucagoc/iPixel-CFW/issues/1) (tools),
  [#2](https://github.com/lucagoc/iPixel-CFW/issues/2) (USB) and
  [#3](https://github.com/lucagoc/iPixel-CFW/issues/3) (the LED wiring). No licence file: only facts.
- [kagaimiq/jielie](https://github.com/kagaimiq/jielie) and
  [kagaimiq/jl-uboot-tool](https://github.com/kagaimiq/jl-uboot-tool): notes and tools for JieLi chips,
  among them the scrambling (`ENC`) and CRC16 that JieLi files use.
- [Jieli-Tech/fw-AC63_BT_SDK](https://github.com/Jieli-Tech/fw-AC63_BT_SDK) (Apache-2.0, with precompiled
  libraries) and JieLi's toolchain: the AC635N register map, the update library's structure names, and the
  disassembler used on the family 23 program.
- [quarkslab/ghidra-jieli](https://github.com/quarkslab/ghidra-jieli) (Apache-2.0): a Ghidra processor
  module for JieLi's CPUs, used for a first look at the family 23 program.

As of November 2026.
