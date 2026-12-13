# BlackDeck

Ultralight, type-first, terminal-style firmware for the **LilyGO T-Deck Plus** (ESP32-S3).
Written from scratch in C on ESP-IDF: no graphics library, no UI framework, a single task.

<p align="center">
  <img src="web/shots/launcher.png" width="640" alt="BlackDeck launcher">
</p>

## Features

- **MESH** – Meshtastic or MeshCore over LoRa: channels, contacts, direct messages, node list, traceroute, node map
- **Phone apps** – the official Meshtastic and MeshCore apps can connect over Bluetooth LE
- **USB drive** – the SD card shows up on a computer when the device is plugged in
- **MAP** – offline vector maps with GPS, pinch zoom, map packs on the SD card, marks, GPX tracks
- **FILES / EDIT / NOTES** – file manager, UTF-8 text editor, autosaving notes
- **Images and video** – JPEG, BMP and Motion-JPEG viewers
- **CHESS / GAMES** – a chess engine with ten levels and five arcade games
- **APPS** – small programs in a built-in scripting language (`.bda` files)
- **SETUP** – display, input, sound, WiFi, Bluetooth, GPS, time, power, storage

The full user manual (keys, mesh details, map packs, test status, known limitations) is in
[docs/MANUAL.md](docs/MANUAL.md).

## Screenshots

Taken in the desktop simulator, which runs the same code at the T-Deck's 320×240.

<table>
  <tr>
    <td align="center"><img src="web/shots/mapstreets.png" width="320" alt="Street-level map of Milan"><br><b>MAP</b> · streets and their names</td>
    <td align="center"><img src="web/shots/mapalps.png" width="320" alt="Map of the Dolomites with peaks"><br><b>MAP</b> · peaks, passes and huts</td>
  </tr>
  <tr>
    <td align="center"><img src="web/shots/mapregion.png" width="320" alt="Main roads around Milan"><br><b>MAP</b> · main roads and towns</td>
    <td align="center"><img src="web/shots/map.png" width="320" alt="Mesh nodes on the map"><br><b>MESH</b> · nodes on the map</td>
  </tr>
  <tr>
    <td align="center"><img src="web/shots/chat.png" width="320" alt="LoRa channel chat"><br><b>MESH</b> · channel chat</td>
    <td align="center"><img src="web/shots/telemetry.png" width="320" alt="Node details and telemetry"><br><b>MESH</b> · node details and telemetry</td>
  </tr>
  <tr>
    <td align="center"><img src="web/shots/edit.png" width="320" alt="Text editor"><br><b>EDIT</b> · UTF-8 text editor</td>
    <td align="center"><img src="web/shots/chess.png" width="320" alt="Chess against the engine"><br><b>CHESS</b> · play the machine</td>
  </tr>
  <tr>
    <td align="center"><img src="web/shots/image.png" width="320" alt="JPEG viewer"><br><b>FILES</b> · JPEG viewer</td>
    <td align="center"><img src="web/shots/stack.png" width="320" alt="Stack, a falling-blocks game"><br><b>GAMES</b> · five arcade games</td>
  </tr>
  <tr>
    <td align="center"><img src="web/shots/paper.png" width="320" alt="Paper theme in the display settings"><br><b>SETUP</b> · themes and fonts</td>
    <td align="center"><img src="web/shots/go.png" width="320" alt="Go menu over the launcher"><br><b>GO</b> · jump anywhere</td>
  </tr>
</table>

## Build and flash

You need [PlatformIO](https://platformio.org/install/cli).

```bash
pio run -e tdeck -t upload
```

If the serial port does not show up, power the device off, hold the trackball down and power it on again.
Copy the contents of `sdcard/` to a FAT32 SD card to install or update the example apps.
Flashing the firmware leaves the apps on the card unchanged.

A browser installer lives in `web/`; `tools/release.sh` builds the firmware and copies the images and an archive of the SD apps there (requires `zip`).

## Desktop simulator

The same code runs on a PC with SDL2 (needs `gcc`, `make`, `sdl2`):

```bash
make -C sim run
```

Arrow keys are the trackball, `Ctrl` is the trackball button, `Esc` goes back, the mouse is the touch screen.
Scripted, headless runs (used by the tests in `sim/tests/`) are described in the manual. Run `python3 sim/tests/v04.py` after building the simulator for the v0.4 regression checks.

## Source layout

```
src/core    framebuffer, fonts, input, TUI widgets, filesystem, config, launcher
src/apps    one folder per app: files, editor, media, chess, games, map, mesh, settings
src/mesh    mesh core, Meshtastic and MeshCore protocols, cryptography, MQTT
src/vm      compiler and virtual machine for .bda apps
src/hal     hardware abstraction: esp/ (T-Deck Plus) and sim/ (desktop)
sim         simulator build and test scripts
tools       generators (fonts, maps), tests, QEMU runner, release script
docs        manual, app language reference, map pack format
web         browser installer
```

Headers are included relative to `src/` (for example `#include "core/bd.h"`). Apps are plain blocking
functions that loop on `in_get()`; everything hardware-specific sits behind `src/hal/hal.h`.

## Documentation

- [docs/MANUAL.md](docs/MANUAL.md) – user manual, internals, test status
- [docs/APPS.md](docs/APPS.md) – writing `.bda` apps
- [docs/MAPS.md](docs/MAPS.md) – building map packs

## Status

Tested mostly in the desktop simulator and in Espressif's QEMU; the peripheral drivers and the
radio protocols are young, so expect rough edges on real hardware. Known limitations are listed in the manual.

## License

[MIT](LICENSE). Third-party parts keep their own licenses, listed under Credits.

## Credits

[Spleen](https://github.com/fcambus/spleen) font (BSD 2-Clause, [tools/fonts/LICENSE-spleen](tools/fonts/LICENSE-spleen)).
Map data © OpenStreetMap contributors (ODbL) and Natural Earth (public domain).

---

<p align="center"><a href="https://gslf.it"><code>:/# GSLF</code></a> - <a href="https://gslf.it">https://gslf.it</a></p>
