# BlackDeck manual

Ultralight, *type-first*, terminal-style firmware for the **LilyGO T-Deck Plus** (ESP32-S3).
Written from scratch in C on ESP-IDF: no graphics library, no UI framework.

```
 BLACKDECK                                  87% 21:39
 > FILES        browse storage                      F
   EDIT         text editor                         E
   NOTES        quick notepad                       N
   CHESS        play the machine                    C
   GAMES        retro arcade                        G
   APPS         installed programs                  A
   SETUP        hardware settings                   S
   KEYS         shortcuts                           K
 > _
```

## What it does

| App | |
|---|---|
| **MESH** | **Meshtastic** or **MeshCore** LoRa network: channels, direct messages, nodes, vector map — see below |
| **MAP** | offline vector map with GPS: street detail from packs on the SD card, built-in world map without them; GPX tracks, marks — see below |
| **FILES** | browse `/sd` and `/int` (internal flash), copy/cut/paste, rename, delete, new folder/file, install apps |
| **EDIT** | UTF-8 editor with gap buffer, word wrap, find, undo/redo, selection and clipboard, save as (files up to 512 KB) |
| **NOTES** | notes with autosave in `/int/notes` (works without an SD card) |
| **Images** | baseline JPEG and BMP: fit to screen, zoom, pan, previous/next |
| **Video** | Motion-JPEG in AVI or `.mjpeg`: pause, ±5 s seek, frame-skip. No sound |
| **CHESS** | full chess against the CPU (10 levels), moves by trackball, touch or by typing them: standard notation (`e4`, `Nf3`, `exd5`, `O-O`, `e8=Q`) or coordinates (`e2e4`) |
| **GAMES** | Serpent, Stack, Wall, Mines, Duel |
| **APPS** | single-file `.bda` programs, run by a VM — see [APPS.md](APPS.md) |
| **SETUP** | display, theme, font, key backlight, trackball, touch, audio, WiFi + NTP, Bluetooth LE, GPS, time zone, CPU, battery, storage |
| **KEYS** | reassignable global shortcuts |

### Keys

The T-Deck has no Esc and no Ctrl, so the **microphone key** (left of the space bar) is the modifier,
written `^`: hold it and press another key. The trackball (●) moves, selects and goes back.

| | |
|---|---|
| roll ● | arrows |
| click ● | select / menu |
| hold ● for half a second | back |
| hold the modifier key alone for half a second | back (when the keyboard reports raw keys) |
| tap `^` | open the menu in EDIT and NOTES |
| `^` + `space` | GO menu, then a letter |
| `^` + `Shift` + letter | direct jump (F, E, N, C, G, A, S, K, M mesh, O map; L turns the screen off, P screenshot, U/D brightness) |
| `^` + `q` | back, leave a game or interrupt a script |

The top bar shows, from the left: `^` while the modifier is held, `M` mesh on (with the unread count), `W` WiFi, `b` Bluetooth on (`B` = a phone is connected),
`G` GPS (lower case = no fix yet), a lightning bolt while charging, the battery level (`!` in front when it is low) and the clock. At 15% and again at 5%
the device beeps and shows a warning. The T-Deck has no
charger-status pin, so charging is inferred: a USB host is attached, or the battery voltage is above what a resting cell
can show, or it jumped when the cable was plugged in. On a plain wall charger, mid-charge, the bolt can therefore be missed.

The microphone key needs the keyboard's "raw" mode, which LilyGO added to the keyboard firmware in June 2025.
BlackDeck asks for it and detects the answer by itself; on a keyboard with older firmware the microphone key
sends nothing, and the modifier is the trackball held down (● + key), as before. `SETUP > Keyboard & input` shows
which of the two is in use. In raw mode held keys repeat and `Sym` + microphone types `0`.

## Installation

**From the browser** (Chrome/Edge): open `web/index.html` served over HTTPS or localhost and press *Install*.

```bash
tools/release.sh
```

```bash
python3 -m http.server -d web 8000
```

**From the command line** with PlatformIO:

```bash
pio run -e tdeck -t upload
```

If the port does not show up: power off, hold the trackball down (GPIO0) and power back on.

Then copy the contents of `sdcard/` to the SD card (FAT32) to get the example apps.

## Simulator

The same code runs on the desktop with SDL2 (all you need is `gcc`, `make`, `sdl2`):

```bash
make -C sim run
```

Arrows = trackball, `Ctrl` = trackball button (tap = click, held = back, `Ctrl`+key = shortcut),
`Esc` = back, `F12` = screenshot, mouse = touch. `/sd` and `/int` are the folders `sim/root/sd` and `sim/root/int`.

Automated tests without a window: a key script produces PNG screenshots.

```bash
tools/shot.sh sim/tests/t1.txt
```

`make -C sim SAN=1` builds with AddressSanitizer + UBSan.

## Mesh: Meshtastic and MeshCore

Open `MESH` and press `s` to choose the **network** and **region**. The radio needs a region to transmit.
Press `^q` to return to the conversation list. Each network has its own channels, nodes and chat history.
The page shows only the options of the selected network (Meshtastic: hop limit, modem preset, channel, telemetry, MQTT;
MeshCore: radio preset, channels).

| | Meshtastic | MeshCore |
|---|---|---|
| Default EU radio | 869.525 MHz, 250 kHz, SF11, sync 0x2B | 869.618 MHz, 62.5 kHz, SF8, CR 4/8, sync 0x12 |
| Channels | default primary (LongFast) or private with name + base64 key | Public + up to 3 open or private channels |
| Direct messages | PKI (X25519 + AES-CCM), ACKs and retransmissions | ECDH + AES/HMAC, ACKs, direct path after the first exchange |
| Presence | NodeInfo and position, like a CLIENT node | Ed25519-signed advert, chat node |
| Forwarding | rebroadcasts other nodes' packets (flooding) | does not repeat (like a companion client) |
| Telemetry | shows battery, voltage, channel use, uptime and weather sensors of other nodes; broadcasts its own battery and airtime every hour | — |
| Trace route | every hop to a node and back, with the SNR of each link; answers and relays other nodes' traces | — |
| MQTT | gateway over WiFi: uplinks what it hears, receives what the broker has, optionally repeats it on the radio | — |

In `MESH`: `enter` opens a chat (type and press enter), `c` contacts, `n` nodes, `m` map, `a` advert, `s` settings.
`CONTACTS` (also reached from the *New message...* row) lists everyone a direct message can be sent to: `enter` opens the
chat, typing filters by name, `tab` saves a contact — saved contacts are marked `*`, listed first and never dropped when
the node table fills up.
In the node list, `enter` on a node offers Message, Show on map, Info (with its telemetry), Save in contacts and Trace route;
`t` shows the last trace.

**MQTT (Meshtastic).** Connect WiFi, then switch on `MQTT gateway over WiFi` in `MESH > s`. The default is the
public server `mqtt.meshtastic.org` with its public login and the topic root `msh` (topics look like
`msh/EU_868/2/e/LongFast/!nodeid`). Packets travel encrypted exactly as on air. `MQTT: send what I hear` uplinks your
own packets and those of nodes that allow it; `MQTT: repeat on the radio` (off by default) rebroadcasts on LoRa what
arrives from the broker — on the public server only once, with no further hops. The client (`src/mesh/mqtt.c`) is
MQTT 3.1.1 over plain TCP, QoS 0, no TLS.
The map is vector-based and lives entirely in the firmware (162 KB, [Natural Earth](https://www.naturalearthdata.com) data,
public domain): coastlines at two levels of detail (about 1 km at the finest), dashed borders, large lakes,
1,153 cities that appear as you zoom, a graticule, distance rings around your GPS position, a line and bearing to the selected node (pinch or `+`/`-` to zoom, `n` next node, `c` center on you,
`w` world).

The data is regenerated with `tools/mkmap.py FOLDER` from the Natural Earth GeoJSON files listed in the script.

The core (`src/mesh/mesh*.c`) keeps nodes and messages in `/int/mesh`, listens to the channel before transmitting and
honors the region's duty cycle (10% in the EU). The cryptography (`src/mesh/crypto/`: AES, SHA-2, X25519,
Ed25519) is purpose-written, 10 KB, with no dependencies.

**What is verified and what is not.** Cryptography: 120,000 comparisons against OpenSSL, and the same results on the chip
emulated in QEMU. Meshtastic: 464 checks, including the official PKI vector from the firmware, traceroute through
one and two relays, and every message we build accepted by `protoc`.
MeshCore: 356 checks, including a real advert and a real Public message captured off the air. Over a million
random packets per protocol under ASan. Two simulators talking to each other with real packets
(`tools/mesh/pair.sh mt`, `tools/mesh/pair.sh mc`), and two simulators joined only by a local MQTT broker
(`tools/mesh/mqtt_pair.sh`). **Not verified: a real MQTT broker, the SX1262 driver and any exchange on
air with real Meshtastic or MeshCore devices.**

### Chats, history and deleting

Up to 1500 messages per network are kept. When the store is full, the oldest message of the busiest conversation
is dropped, so a busy channel cannot erase a quiet direct chat.

| Where | Key | |
|---|---|---|
| chat | `↑` `↓` | highlight a message (`←` `→` jump half a screen) |
| chat | `^d`, or click / `enter` on an empty line | delete the highlighted message, or the whole conversation from the menu |
| MESH home | `d` | delete the selected conversation |
| NODES | `d` | delete the node; the node menu also has *Delete all nodes...* |
| CONTACTS | `^d` | delete the contact |

A deleted node comes back when it is heard again; its direct chat is kept until you delete it.

### MeshCore channels

In `MESH > s > Channels`, choose **Add a channel** and type the name. Leave the key empty to join
an open [MeshCore hashtag channel](https://github.com/meshcore-dev/MeshCore/blob/main/docs/companion_protocol.md).
For example, `Test` and `#test` both join `#test`. Anyone who knows the hashtag can read the messages.
For a private channel, enter the shared key as 32 hexadecimal digits. Press `^q` in either prompt to cancel.

### Meshtastic channels and direct messages

`MESH > s > Channels and keys` lists the primary channel and up to three secondary ones (name + base64 key).
Each channel has its own conversation; the frequency slot follows the primary channel name only.
Direct messages use PKI when the node's public key is known; otherwise they are encrypted with the channel the node
was heard on. Recent stock firmware refuses such channel-encrypted direct messages: the message then shows as failed.

### Phone apps over Bluetooth

Turn on `SETUP > Bluetooth > Bluetooth LE` and `Phone app link`. The official app of the selected network
(Meshtastic or MeshCore) can then connect to the device, listed under the name shown in *Visible as*.
When the phone pairs, the device shows a 6-digit code to type on the phone; a phone pairs once
(`Forget paired devices` removes them). The app sees the node, the channels and the node list (contacts), receives the
messages from the mesh and sends texts through the device; they also appear in the device's own chat.
Meshtastic: the app can change owner name, channels, LoRa region / preset / hop limit / power.
MeshCore: the app can manage contacts and channels, send adverts and rename the device; radio parameters are
changed on the device. Bluetooth also exposes the standard Battery and Device Information services.

**Not yet tried with the real apps or a real phone**: verified with unit tests, protocol decoders and the simulator only.

## USB drive: the SD card on a computer

Plug the device into a computer with an SD card inserted. `SETUP > Storage > When connected to a PC` chooses what
happens: `ask` (default), `share SD`, or `serial only`; `Share SD card over USB now` starts it by hand.
While shared, the USB DRIVE page is shown, the device itself has no `/sd`, and the mesh keeps running.
Eject the drive on the computer (the page closes by itself) or press a key to stop.
The single USB port cannot be serial console and drive at once: flashing works whenever the card is not shared.
Not available while a GPX track is recording; a wall charger is not seen as a computer. Full-speed USB, about
0.5-1 MB/s. **Not yet tried on real hardware.**

## Editor keys

| Key | |
|---|---|
| `^z` / `^y` | undo / redo (typing is undone a word at a time) |
| `^m` | start or end a selection; moving the cursor extends it; `^a` selects all |
| `^c` / `^x` / `^v` | copy / cut / paste; the clipboard (64 KB) is shared between files and notes until reboot |
| `^s` `^f` `^k` `^q` | save, find, delete line, quit; tap the microphone or click the trackball for the full menu |

## Map: offline, down to the streets

`MAP` works with no network and no mesh. It always has the world map built into the firmware; put **map packs**
in `/sd/maps` and it draws motorways, roads, streets with their names, paths, railways, rivers, lakes, towns,
peaks with their elevation, huts and stations. Where the packs end, the built-in map takes over.

| Key | |
|---|---|
| trackball | move the map |
| pinch / spread two fingers or press `+` `-` | zoom, from the whole world to about 2 m per pixel |
| `c` or click | your position; the map then follows the GPS and shows speed and heading |
| `g` | go to a city by name, or to `lat,lon` |
| `k` / `j` / `x` | mark this place / list of marks / delete the mark under the centre |
| `r` | record a GPX track to `tracks/` on the SD card; it keeps recording while you use other apps |
| `p` | which packs are loaded, GPS details |

All of Italy down to the streets is 245 MB in three packs; Europe with motorways, main roads, railways and
rivers is 575 KB. Packs are made on a PC from OpenStreetMap extracts and Natural Earth with `tools/mkmaps.py`; the format and
the commands are in [MAPS.md](MAPS.md). The firmware reads only the tiles on screen into a 4 MB
cache in PSRAM and draws them straight from the file bytes. `MESH` uses the same map with the nodes on top.

Verified in the simulator with real packs (Malta, Liechtenstein, Europe) and with damaged and truncated files
under ASan. **Not measured: reading speed from a real SD card.** There is no routing and no address search.

Map data © OpenStreetMap contributors (ODbL) and Natural Earth (public domain).

## Arcade controls

Press `p` to pause and `^q` to leave a game. In WALL, hold `a` or `d` to move and release to stop.
Older keyboards that only send characters move the bat one step per press. In MINES, use
`wasd` to move, Enter to dig and `f` to flag a cell.

## Chess: engine strength

Own engine (0x88, PVS with null move, LMR, quiescence, 1.5 MB transposition table in PSRAM),
no opening book. Ten levels; the Elo is **measured**, not claimed:

| Level | Limit | Approx. Elo | | Level | Limit | Approx. Elo |
|---|---|---|---|---|---|---|
| 1 | depth 1, inaccurate moves | 1000 | | 6 | depth 6, 1.5 s | 1900 |
| 2 | depth 2, inaccurate moves | 1350 | | 7 | depth 8, 2.5 s | 2000 |
| 3 | depth 3, a little noise | 1550 | | 8 | depth 10, 4 s | 2100 |
| 4 | depth 4, 0.3 s | 1700 | | 9 | 6 s | 2200 |
| 5 | depth 5, 0.7 s | 1800 | | 10 | 10 s | 2250 |

Method: in QEMU the engine executes about 1,850 instructions per node, hence about 70,000 nodes/s at 240 MHz
(estimate: between 45,000 and 100,000). `tools/chess/uci.c` makes the engine think on a PC with a virtual clock at
that speed, and `tools/chess/match.py` plays it against Stockfish 19 with `UCI_Elo`, 1 s per move.
Level 10: 43% against 2300, 24% against 2500, 5% against 2700. Realistic margin ±100 Elo; the odd
levels are interpolated. The scale is Stockfish's nominal one (close to CCRL), not FIDE Elo.

## QEMU (emulated ESP32-S3)

The desktop simulator tests the logic; Espressif's QEMU instead runs the **real Xtensa binary** with
ESP-IDF, FreeRTOS, heap, PSRAM, NVS and FAT on flash. Display, keyboard, SD, ADC and radio are not
emulated: the `qemu` variant only skips those transfers and receives keys from the serial port.

```bash
python3 ~/.platformio/packages/framework-espidf/tools/idf_tools.py install qemu-xtensa
```

```bash
pio run -e qemu
```

```bash
python3 tools/qemu/run.py tools/qemu/tests/e2e-1.txt --storage tools/qemu/storage
```

The script uses the same commands as the simulator plus `stat` (free stack and heap) and `fuzz N SEED`
(random keys); screenshots are read from the framebuffer via GDB. It fails on any panic, reboot,
stack overflow or corrupted heap (the `qemu` build has stack canaries and heap poisoning enabled).

## How it's built

```
src/core   gfx (framebuffer + diff against the panel), fonts, input, TUI widgets,
           filesystem, config, launcher, JPEG decoder, NMEA parser
src/apps   one folder per app: files, editor (and notes), media (viewers), chess,
           games, map, mesh, settings (and keys)
src/vm     compiler + virtual machine for .bda apps
src/mesh   mesh core, meshtastic/, meshcore/, crypto/, MQTT client
src/hal    hal.h  →  esp/ (T-Deck Plus)   sim/ (desktop)
```

Choices made to stay light and fast:

- **A single task**, apps as blocking functions on `in_get()`: no event queues, no callbacks.
- **Framebuffer + shadow copy**: on every flush it is compared with what the panel already shows and
  only the changed pixels are sent over SPI. Typing one character costs ~70 pixels of traffic.
- **Radios off until needed**: WiFi and NimBLE are initialized only when switched on from the
  menu entry and torn down completely when switched off; LoRa sleeps as long as the mesh is off.
- **Screen off = light sleep** in 150 ms intervals when no radio is active.
- Large buffers (framebuffer, files, VM, transposition table) in **PSRAM**; internal RAM stays
  free for WiFi/BLE.
- No dependencies other than ESP-IDF. [Spleen](https://github.com/fcambus/spleen) font (BSD-2).

## Known limitations

- Progressive JPEG, PNG and GIF are not supported.
- Videos have no audio; the microphone is not used.
- Bluetooth: one phone at a time, no external keyboards or audio.
- Mesh: one network at a time. Meshtastic: no remote administration, store and forward, waypoints or neighbor info;
  MQTT without TLS, JSON topics or map reports. MeshCore: no room servers and no login to repeaters. With the mesh on, light sleep with the screen off is disabled.
- No OTA updates: updating is done over USB.

## Test status

All the portable code is tested in the simulator (automated scripts, sanitizers, fuzzing of JPEG and VM,
perft for chess). The ESP32-S3 binary is tested in QEMU: boot, PSRAM, NVS, FAT on flash,
all the apps, persistence across abrupt reboots, screen power-off, 5,000 random keys with no panic
and no memory leaks (minimum free stack 18 KB out of 24). **The peripheral drivers in
`src/hal/esp` (display, keyboard, trackball, touch, SD, audio, battery, GPS, WiFi, Bluetooth, light
sleep) cannot be emulated and have not yet been tested on a real device.**
