# openipixelcolor for JieLi panels

openipixelcolor for iPixel Color panels built on a JieLi Bluetooth chip (AC635N): the 48 × 24 and 64 × 32
panels and the flexible 32 × 16, 96 × 16 and 192 × 32 panels. **Built, not tried on a real panel yet**: see
[Trying it](#trying-it-on-a-panel).

The app is the same as on the other boards ([`../firmware/src/app`](../firmware/src/app): effects, clock faces,
text, pictures, animations, the Bluetooth commands), laid out for each panel's own size. What's different is
underneath: JieLi's SDK runs the chip, Bluetooth and the update service, and the files here give the app what it
expects from a panel.

| Part | Where | State |
|---|---|---|
| LED panel driver (bit-banged rows or the parallel port, 5-bit colour, brightness) | `src/port_display.c` | Written from the stock firmwares' drivers. 48 × 24 and 96 × 16: right (dim brightness flickered up to 111; up to 113 the 96 × 16's slow shifting left the effects ~10 frames a second, 114 shifts faster and keeps the handler under about half the CPU). 32 × 16: pictures that aren't the same along a row come out garbled, not solved (scanning row by row like its stock firmware, 111-112, was worse) |
| Bluetooth: the panel's command service 0x00FA and JieLi's update service 0xAE00 | `src/oipc_ble.c`, `src/port_link.c` | Works on the 32 × 16 and the 48 × 24 |
| The 192 × 32's link to its separate Bluetooth chip, and the update through it | `src/port_btchip.c` | Untested |
| External flash (animations, settings, picture, text) | `src/port_xflash.c`, `src/port_app.c` | Not used from 113: opening SPI2 on its pins hung the 32 × 16 and the 48 × 24 every time, and no second chip has been found. Settings go into JieLi's settings store; no animations, pictures or text strips are kept |
| Key (PB01), crash count, rescue mode, start-up notes | `src/port_sys.c`, `src/oipc_main.c` | Rescue mode and the notes work on the 32 × 16; the key is untested |
| Build with JieLi's SDK and toolchain | `build.py`, `fetch.py`, `sdk.patch` | Done; the CI builds it |
| Update file packer and checker | `tools/ufw_pack.py`, `tools/ufw_check.py` | Done: rebuilds the vendor's own 23.11, 24.11, 17.16, 18.21 and 29.12 files byte for byte |
| Installing from the web app (JieLi's update service; on the 192 × 32 the panel asks for the file) | `../webui/js/jlota.js`, `../webui/js/pullota.js` | From the stock firmware: works on the 32 × 16, 96 × 16, 48 × 24 and 192 × 32. From openipixelcolor: works on the 32 × 16 only; on the 96 × 16, 48 × 24 and 192 × 32 the panel finds an error in what it wrote, in rescue mode too and with the vendor's own file. Cause: these panels' flash is laid out in 256-byte units, so JieLi's update code erases the first 3.5 KiB of the other half (it shares a 4 KiB sector with the boot code) with page erases (0x81), which their flash chips ignore; the first install from stock works because that half is still empty. This draft enables the experimental updater and removes the initial-install pause for hardware testing; a stuck panel may still need a USB reflash. The page logs which part of the file the panel reads, and 114 reports the update library's own code for a failure |

**OTA recovery investigation:** see [OTA-RECOVERY.md](OTA-RECOVERY.md) for the offline compatibility check and experimental erase fix. No Bluetooth-only recovery for already stuck panels has been verified. Use only hardware with a known recovery procedure.

## Boards

`boards/<model>/` describes one panel model:

- `board.json`: chip, flash layout, keys and IDs, read from the vendor's update file.
- `isd_config.ini`: the panel's flash and pin settings, in the format of JieLi's tools.
- `key_check.bin`, `wp_flash.bin`, `blimit.bin`: small data blocks that JieLi's packing tool makes for each
  product (a key check, a table of flash chip write-protect settings, a programmer limit). They are taken
  from the vendor's update file and contain no program code.

| Model | Panel | Chip | Stock firmware | Panel wiring |
|---|---|---|---|---|
| `tr2311r003` | 32 × 16 (sold as 16 × 32) | JieLi AC635N, 1 MiB flash | 17.x (CID 0001, PID 06) | one data line per colour, 16 rows |
| `tr2311r002` | 96 × 16 (sold as 16 × 96) | JieLi AC635N, 1 MiB flash | 18.x (CID 0001, PID 07) | one data line per colour, 16 rows |
| `tr2410r003` | 48 × 24 | JieLi AC635N, 1 MiB flash | 23.x (CID 0001, PID 15) | one data line per colour, 24 rows |
| `tr2410r004` | 64 × 32 (sold as 32 × 64) | JieLi AC635N, 1 MiB flash | 24.x (CID 0001, PID 16) | two per colour, 16 row addresses; parallel port or CPU clock (PB7) |
| `tr2412r011` | 192 × 32 (sold as 32 × 192) | JieLi AC635N, 1 MiB flash | 29.x (CID 0001, PID 22) | two per colour, 16 row addresses; parallel port or CPU clock (PB7) |

Other models share some of these firmware families (17.06, 18.17 and 29.08 are other boards): the web app only
offers a build to a panel whose IDs match.

**The 192 × 32's Bluetooth is a separate chip**, which the build talks to as the stock firmware does
([below](#the-192--32s-bluetooth-chip)); the web app installs through it the way the iPixel Color app does (the
panel asks for the file piece by piece). It also has less memory to spare than the others:
the six effects that keep a grid of the whole panel (fire, life, ripples, sand, ants, maze) are left out on it
(`BOARD_FX_RAM` in `../firmware/src/app/board.h`).

## Building

On Linux (WSL works) with Python 3, `make` and `git`:

```sh
python3 -I firmware-jieli/fetch.py ~/jieli          # JieLi's toolchain and SDK, at the versions build.py expects
python3 -I firmware-jieli/build.py --version 108     # every board -> firmware-jieli/build/openipixelcolor-108-jieli-<w>x<h>.ufw
python3 -I firmware-jieli/build.py --board tr2410r003 --version 108                # one board
```

Each build also prints how much RAM is left for JieLi's system and Bluetooth (heap); it stops below 48 KiB.

Neither the toolchain nor the SDK is part of this repository. `build.py` works in the SDK's folder: it applies
`sdk.patch` (two update banks, JieLi's update service on, the debug UART and the SDK's key handling off, the CPU
at 96 MHz, the update service telling the app while an update runs, and two switches only the 192 × 32 turns
on: below), links this repository in as `apps/oipc`, and
runs the SDK's own Makefile for the AC635N ("br23") with the source list changed: the SDK example's Bluetooth
server is replaced by `src/oipc_ble.c`, and the app and `src/` are added. Then it packs `app.bin` into a `.ufw`
with the board's profile and checks the result.

`webui/serve.py` offers the newest `.ufw` in `build/` for the connected panel's size as "the build on this
computer".

## Trying it on a panel

What's needed: one of the panels above with its stock firmware, Chrome or Edge on a computer or Android phone.

1. Open the web app, **Connect**, and pick the panel. Under **Device**, the card says to check the model: other
   panels share the stock firmware's family, and only the model with the IDs in the table has this build.
   **Check the model**, pick the panel again in the list.
2. **Install**, read the warning, tick it, install. The page goes through JieLi's own update service, as the
   iPixel Color app does: the panel keeps its old firmware in the other bank until the new one is complete,
   then restarts. The page connects again and checks the version.
3. What to look at and report (an issue, or a comment on #1):
   - Does it start? The boot screen is the openipixelcolor ring with a name band.
   - Is the picture upright and the right way round (the text on the boot screen readable)? Colours right?
     Any flicker or dark rows? (Orientation can be turned half way round under Device; a mirrored picture
     can't, so tell us.) On the 192 × 32, do the top and bottom halves line up?
   - Brightness from low to high, effects, clock faces, text, a picture, an animation.
   - Does the button work: a short press shows the next effect, a long press steps the brightness?
   - Device → Storage: is the extra memory chip there, and how big?
   - Install the same version again from the page (updates from openipixelcolor itself).

If the panel starts but something is wrong, install a fixed build the same way. Holding the button while
switching the panel on starts it in rescue mode (Bluetooth and updates only), and so does a crash three times
in a row. These boards have no console, so each start keeps a note of how far it got (`src/oipc_main.c`); after a
crash the web app shows it in the activity log as "an earlier crash was at 0x…". Copy that line into the
report: the first two digits are the step the start had reached, the next two which part of it (or how long
the display had been running), the last four why the chip restarted. A start after one that died finding the
external flash or starting the display leaves that part out, so the panel can still be reached (without
animations, or without a picture); the start after a good one tries everything again, except the external
flash, which that firmware version then leaves out for good.

While an update is being installed the panel goes dark and the app pauses (no drawing, no flash writes);
if the update fails, stops arriving for 20 s, or the connection ends, it carries on. After a failed update
the panel reports the update library's code in place of the crash note ("the last update stopped with
0xLLEEBBVV": EE the code, LL, BB and VV which kind of flash, bank and layout it runs from), and the install log
shows it. On a panel without a button, rescue mode comes from switching it off within 10 s of switching it
on, three times in a row: the fourth start is rescue mode. Going back to the stock firmware: the vendor's update file can be installed from **Install a different
file**, and the iPixel Color app may offer its own update. If the panel doesn't start at all, it needs JieLi's
USB updater and the vendor's firmware.

## The 192 × 32's Bluetooth chip

On the 192 × 32 the AC635N doesn't do Bluetooth: a separate chip advertises the panel, takes the phone's writes
and passes each packet on whole ([docs/OTHER-PANELS.md](../docs/OTHER-PANELS.md#the-jieli-panels)).
`src/port_btchip.c` is the AC635N's side of that link:

- The chip first sends a packet's length (2 bytes) on UART2 (PB10, 3 Mbaud), then clocks the whole packet in on
  SPI1, the AC635N being the slave (clock PB0, data PB2, PB3 low while it sends). The UART interrupt arms SPI1's
  DMA for exactly that length; the packet goes into the same ring as on the other boards (`src/port_link.c`),
  so the app takes it as usual. Replies go back as bare packets on UART2 (PB9).
- `0xC005` comes from the chip itself: it gets the stock firmware's answer, `08 00 05 C0 00 01 16 8F`, once the
  boot screen is over (in rescue mode at once). Its bytes 4-5 are passed on as the module's version, which the
  web app shows under Device (what the chip means by them isn't known).
- `05 00 AA 55 02` hands over to an update, in the stock firmware's order: the panel goes dark, echoes the five
  bytes, closes UART2, and starts JieLi's UART update (the SDK's `uart_update.c`, slave, on UART1 through the
  pin crossbar) on PB10/PB9. The chip then feeds it the `.ufw` piece by piece, the same route the iPixel Color
  app takes for 29.x; the panel restarts into the new bank when it's done. If it fails, the panel stays dark
  until it's switched off and on, and the old firmware starts. Other payloads are only echoed.
- The SDK's own Bluetooth isn't started on this board, so the AC635N advertises nothing and the RAM the
  Bluetooth tasks would take stays free; JieLi's update service (`0xAE00`) isn't there either. `build.py` gives
  this board two defines: `OIPC_NO_BT_STACK` (`sdk.patch`: the SDK's app shell then starts our app instead of
  Bluetooth) and `USER_UART_UPDATE_ENABLE=1` (the SDK's own switch for its UART update; `sdk.patch` keeps it 0
  for the others and stops the SDK's demo board from starting it at power-up).

What the stock firmware doesn't settle is a named constant at the top of `port_btchip.c`, set as the stock
firmware sets it: SPI1 samples on the falling clock edge with the clock idle low (mode 1), its CS enable bit is
set, a packet counts only if PB3 is low when it has arrived, `0xC005` is answered after the boot screen.
Packets longer than 4608 bytes aren't taken (`OIPC_PKT_MAX`, as on the other JieLi boards; the stock firmware
takes up to 12 320).

First things to check on a real panel: does the web app connect and read the versions (`0x8005`: the link works
both ways)? Does the Bluetooth module version under Device show something other than 0.00 (the chip's
`0xC005` arrived)? Do long packets work (a picture, an animation upload)? Then an update through
`05 00 AA 55 02`.

## How the update file works

See [docs/OTHER-PANELS.md](../docs/OTHER-PANELS.md#the-jieli-panels) and the comments at the
top of `tools/ufw_pack.py`.

## License

openipixelcolor's GPL-2.0, with the [exception](../LICENSE-EXCEPTION) that allows linking with JieLi's SDK.
