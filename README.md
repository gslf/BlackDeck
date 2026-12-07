# BlackDeck

Ultralight, type-first, terminal-style firmware for the **LilyGO T-Deck Plus** (ESP32-S3).
Written from scratch in C on ESP-IDF: no graphics library, no UI framework, a single task.

```
 :#/ BLACKDECK                              87% 21:39
 > FILES        browse storage                      F
   MESH         LoRa chat and map                   M
   MAP          offline maps and GPS                O
   EDIT         text editor                         E
   NOTES        quick notepad                       N
   CHESS        play the machine                    C
   GAMES        retro arcade                        G
   APPS         installed programs                  A
   SETUP        hardware settings                   S
   KEYS         shortcuts                           K
 > _
```

## Features

- **MESH** – Meshtastic or MeshCore over LoRa: channels, contacts, direct messages, node list, traceroute, node map
- **Phone apps** – the official Meshtastic and MeshCore apps can connect over Bluetooth LE
- **USB drive** – the SD card shows up on a computer when the device is plugged in
- **MAP** – offline vector maps with GPS, map packs on the SD card, marks, GPX tracks
- **FILES / EDIT / NOTES** – file manager, UTF-8 text editor, autosaving notes
- **Images and video** – JPEG, BMP and Motion-JPEG viewers
- **CHESS / GAMES** – a chess engine with ten levels and five arcade games
- **APPS** – small programs in a built-in scripting language (`.bda` files)
- **SETUP** – display, input, sound, WiFi, Bluetooth, GPS, mesh radio, time, power, storage

The full user manual (keys, mesh details, map packs, test status, known limitations) is in
[docs/MANUAL.md](docs/MANUAL.md).

## Build and flash

You need [PlatformIO](https://platformio.org/install/cli).

```bash
pio run -e tdeck -t upload
```

If the serial port does not show up, power the device off, hold the trackball down and power it on again.
Then copy the contents of `sdcard/` to a FAT32 SD card to get the example apps.

A browser installer lives in `web/`; `tools/release.sh` builds the firmware and copies the images there.

## Desktop simulator

The same code runs on a PC with SDL2 (needs `gcc`, `make`, `sdl2`):

```bash
make -C sim run
```

Arrow keys are the trackball, `Ctrl` is the trackball button, `Esc` goes back, the mouse is the touch screen.
Scripted, headless runs (used by the tests in `sim/tests/`) are described in the manual.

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
