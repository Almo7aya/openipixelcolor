# openipixelcolor for JieLi panels

openipixelcolor for iPixel Color panels built on a JieLi Bluetooth chip, starting with the 48 × 24 panel (stock
firmware 23.x, JieLi AC635N). **Built, not tried on a real panel yet**: see [Trying it](#trying-it-on-a-panel).

The app is the same as on the other boards ([`../firmware/src/app`](../firmware/src/app): effects, clock faces,
text, pictures, animations, the Bluetooth commands). It draws at 32 × 32; on the 48 × 24 panel the picture is
shown at 24 × 24 in the middle. What's different is underneath: JieLi's SDK runs the chip, Bluetooth and the
update service, and the files here give the app what it expects from a panel.

| Part | Where | State |
|---|---|---|
| LED panel driver (bit-banged rows, 5-bit colour, brightness) | `src/port_display.c` | Written from the stock firmware's driver; untested |
| Bluetooth: the panel's command service 0x00FA and JieLi's update service 0xAE00 | `src/oipc_ble.c`, `src/port_link.c` | Untested |
| External flash (animations, settings, picture, text) | `src/port_xflash.c`, `src/port_app.c` | Untested |
| Key (PB01), crash count, rescue mode | `src/port_sys.c`, `src/oipc_main.c` | Untested |
| Build with JieLi's SDK and toolchain | `build.py`, `fetch.py`, `sdk.patch` | Done; the CI builds it |
| Update file packer and checker | `tools/ufw_pack.py`, `tools/ufw_check.py` | Done: rebuilds the vendor's own 23.11 file byte for byte |
| Installing from the web app (JieLi's update service) | `../webui/js/jlota.js` | Done; tested against a simulated panel (`../tools/ci/jlota_test.mjs`) |

## Boards

`boards/<model>/` describes one panel model:

- `board.json`: chip, flash layout, keys and IDs, read from the vendor's update file.
- `isd_config.ini`: the panel's flash and pin settings, in the format of JieLi's tools.
- `key_check.bin`, `wp_flash.bin`, `blimit.bin`: small data blocks that JieLi's packing tool makes for each
  product (a key check, a table of flash chip write-protect settings, a programmer limit). They are taken
  from the vendor's update file and contain no program code.

| Model | Panel | Chip | Stock firmware |
|---|---|---|---|
| `tr2410r003` | 48 × 24 | JieLi AC635N, 1 MiB flash | 23.x (CID 0001, PID 15) |

## Building

On Linux (WSL works) with Python 3, `make` and `git`:

```sh
python3 -I firmware-jieli/fetch.py ~/jieli          # JieLi's toolchain and SDK, at the versions build.py expects
python3 -I firmware-jieli/build.py --version 108     # -> firmware-jieli/build/openipixelcolor-108-family23-48x24.ufw
```

Neither the toolchain nor the SDK is part of this repository. `build.py` works in the SDK's folder: it applies
`sdk.patch` (two update banks, JieLi's update service on, the debug UART and the SDK's key handling off, the CPU
at 96 MHz), links this repository in as `apps/oipc`, and runs the SDK's own Makefile for the AC635N ("br23")
with the source list changed: the SDK example's Bluetooth server is replaced by `src/oipc_ble.c`, and the app
and `src/` are added. Then it packs `app.bin` into a `.ufw` with the board's profile and checks the result.

`webui/serve.py` offers the newest `.ufw` in `build/` as "the build on this computer" when a JieLi panel is
connected.

## Trying it on a panel

What's needed: a 48 × 24 panel with stock firmware 23.x, Chrome or Edge on a computer or Android phone.

1. Open the web app, **Connect**, and pick the panel. Under **Device**, the card says to check the model: other
   panels share the 23.x firmware, and only the model with the IDs 0001 / 15 has this build. **Check the model**,
   pick the panel again in the list.
2. **Install**, read the warning, tick it, install. The page goes through JieLi's own update service, as the
   iPixel Color app does: the panel keeps its old firmware in the other bank until the new one is complete,
   then restarts. The page connects again and checks the version.
3. What to look at and report (an issue, or a comment on #1):
   - Does it start? The boot screen is the openipixelcolor ring with a name band.
   - Is the picture upright and the right way round (the text on the boot screen readable)? Colours right?
     Any flicker or dark rows? (Orientation can be turned under Device; a mirrored picture can't, so tell us.)
   - Brightness from low to high, effects, clock faces, text, a picture, an animation.
   - Does the button work: a short press shows the next effect, a long press steps the brightness?
   - Device → Storage: is the extra memory chip there, and how big?
   - Install the same version again from the page (updates from openipixelcolor itself).

If the panel starts but something is wrong, install a fixed build the same way. Holding the button while
switching the panel on starts it in rescue mode (Bluetooth and updates only), and so does a crash three times
in a row. Going back to the stock firmware: the vendor's update file can be installed from **Install a different
file**, and the iPixel Color app may offer its own update. If the panel doesn't start at all, it needs JieLi's
USB updater and the vendor's firmware.

## How the update file works

See [docs/OTHER-PANELS.md](../docs/OTHER-PANELS.md#the-jieli-48--24-panel-family-23) and the comments at the
top of `tools/ufw_pack.py`.

## License

openipixelcolor's GPL-2.0, with the [exception](../LICENSE-EXCEPTION) that allows linking with JieLi's SDK.
