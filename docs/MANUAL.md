# BlackDeck manual

Ultralight, *type-first*, terminal-style firmware for the **LilyGO T-Deck / Plus** (ESP32-S3) and **M5Stack Tab5** (ESP32-P4).
Built in C on ESP-IDF with a native framebuffer and shared libraries.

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

Each flavour has its own app list. T-Deck has LoRa and optional GPS. Both devices can record voice memos and share a microSD card over USB. Tab5 provides a native 1280×720 interface, built-in camera, offline maps, editing, local storage, media, games and scripts. Its wireless features use the onboard C6 and require compatible ESP-Hosted firmware. The current Tab5 image targets pre-rev. 3 P4 silicon and remains untested on hardware.


| App | |
|---|---|
| [**CW**](#cw-morse-station) | Morse training, local keying and live microphone decoding on both devices |
| **VOICE** | record and play WAV memos on either device |
| **CAMERA** | live preview, JPEG photos and silent MJPEG video on Tab5 |
| **MESH** (T-Deck) | **Meshtastic** or **MeshCore** LoRa network: channels, direct messages, nodes, vector map — see below |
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

**Tab5 without a keyboard**. The default **Auto** setting shows an on-screen toolbar when the A164 is absent. Tap **Esc** to go back, **GO** for the quick menu, **Nav** for movement and selection, or **ABC** to type. Tap Ctrl and then a letter for a shortcut, Shift and then a key for a capital or symbol, or Caps for a run of capitals. Ctrl then Enter sends OK. Holding an arrow or Backspace repeats it. Tap **Move** to reveal the other edge of the screen and **Hide** to collapse the keyboard. Touches on controls stay separate from the app beneath them. Tap once to wake the display.

During audio, camera and CW streaming the GO button becomes Enter. Inside a running script it becomes Quit, while Esc remains available to the script. Use **SETUP → Keyboard & input → On-screen keys** to choose Auto, On or Off. Hold two fingers within the top 56 pixels for 1.2 seconds to restore On. The separate Touch screen switch requires a connected keyboard to stay off. On settings pages, tap the left or right half of a choice or slider to decrease or increase it.

**Tab5 with the optional [A164 keyboard](https://docs.m5stack.com/en/protocol/A164/I2C) on Ext.Port1**. Use the arrow keys to move and Enter to open. Use Ctrl wherever the manual says `^`, Esc to return and Ctrl+Enter for the editor menu. From Home press Ctrl and the letter beside an app, including Ctrl+F for FILES, Ctrl+V for CAMERA and Ctrl+R for VOICE. Ctrl+P takes a screenshot. Ctrl+Space opens GO. In the editor, Ctrl+F searches and Ctrl+V pastes.

**T-Deck**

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
| `^` + `Shift` + letter | direct jump (F, E, N, C, G, A, S, K, M mesh, O map, R voice, W CW; L turns the screen off, P screenshot, U/D brightness) |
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

Back up your internal storage before flashing. The [T-Deck guide](../flavours/tdeck/README.md) and [Tab5 guide](../flavours/tab5/README.md) describe their toolchains and download modes.

To build the website locally, install both toolchains and activate ESP-IDF. Run the following from the repository root. You can also build just one device with `tools/release.sh tdeck` or `tools/release.sh tab5`.

```bash
tools/release.sh
python3 -m http.server 8000 --bind 127.0.0.1 --directory website
```

In desktop Chrome or Edge, open [localhost:8000](http://localhost:8000), select the board and use Install. Extract the matching SD apps archive to the root of a FAT32 card. Built-in apps work independently of the archive.

The packager checks both image headers and reads offsets from the build. Deploy the entire generated `website/` tree over HTTPS, including the ignored binaries, licenses and SD archives. The installer loads ESP Web Tools from unpkg. Use `?device=tdeck` or `?device=tab5` to preselect a device.

## Simulator

Install GCC, Make and SDL2 development headers. Tab5 also uses libjpeg to encode simulated camera frames.

```bash
make -C sim run
make -C sim FLAVOUR=tab5 run
BD_NO_KEYBOARD=1 make -C sim FLAVOUR=tab5 run
```

On T-Deck, arrows = trackball, `Ctrl` = trackball button (tap = click, held = back, `Ctrl`+key = shortcut),
`Esc` = back, `F12` = screenshot, mouse = touch. The simulator keeps the `sd` and `int` folders under `sim/root` for T-Deck and `sim/root-tab5` for Tab5.

Automated tests without a window: a key script produces PNG screenshots.

```bash
tools/shot.sh sim/tests/t1.txt
```

`make -C sim SAN=1` builds with AddressSanitizer + UBSan.

## T-Deck mesh with Meshtastic and MeshCore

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
arrives from the broker — on the public server only once, with no further hops. The client (`commons/mesh/mqtt.c`) is
MQTT 3.1.1 over plain TCP, QoS 0, no TLS.
The map is vector-based and lives entirely in the firmware (162 KB, [Natural Earth](https://www.naturalearthdata.com) data,
public domain): coastlines at two levels of detail (about 1 km at the finest), dashed borders, large lakes,
1,153 cities that appear as you zoom, a graticule, distance rings around your GPS position, a line and bearing to the selected node (pinch or `+`/`-` to zoom, `n` next node, `c` center on you,
`w` world).

The data is regenerated with `tools/mkmap.py FOLDER` from the Natural Earth GeoJSON files listed in the script.

The core (`commons/mesh/mesh*.c`) keeps nodes and messages in `/int/mesh`, listens to the channel before transmitting and
honors the region's duty cycle (10% in the EU). The cryptography (`commons/mesh/crypto/`: AES, SHA-2, X25519,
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

## CW Morse station

Open **CW** from Home with Ctrl+W on Tab5 or Mic+Shift+W on T-Deck. You can also tap its launcher entry. This offline app uses the keyer, training and signal processing modules from [CWtty 1.2.0](https://github.com/gslf/CWtty/tree/5f36762c173455f8cbe7681694d5b664dfb0f0d1) under the [MIT license](../commons/modules/cw/cwtty/LICENSE). Sending generates a local tone through the speaker. The app does not transmit over radio or connect to network rooms.

| Choice | How to use it |
| --- | --- |
| 1 · Receive trainer | Listen and type what you hear. Backspace corrects the answer, Space replays the prompt and Enter checks it or advances. Levels 1 through 4 allow four down to one listen. |
| 2 · Send trainer | Send the target with the paddles or straight key. H toggles a hint, hidden by default. Backspace retries and Enter advances. |
| 3 · Microphone decoder | Play a clear CW tone near the microphone. Tap the waterfall or use left/right to tune and up/down to adjust sensitivity. A toggles automatic tuning, F finds the peak, B changes bandwidth and L locks speed. Use + or − to adjust WPM. |
| 4 · Free keying | Send freely and read the decoded text and timing estimates. |
| 5 · TX / RX monitor | Use T or Tab to alternate between the microphone and the local keyer. Only one audio direction is active at a time. |
| 6 · Text to Morse | Enter up to 48 characters and listen. Space replays the message. |
| 7 · Morse table | Open the reference on demand. Type a symbol or move with the arrows and press Enter to hear it. Tapping an entry also plays it. |
| 8 · Statistics | Review accuracy, weak characters, streaks and activity. E exports to `/sd/cw`. X asks for confirmation before resetting. |
| 9 · CW settings | Choose letters, Koch lessons, words or Q codes. Set the group length, speed, Farnsworth spacing, tone, timing rules, keyer mode and receiver defaults. |

Tap or hold **DIT** and **DAH** on the two outer pads, including both together for iambic keying. Hold the centre pad for the duration of a straight-key mark. J, K and Space are the corresponding keyboard controls. The keyer offers Iambic A and B, Ultimatic, Bug and Straight modes. Use touch for sustained presses on T-Deck keyboards that only report characters.

The decoder, free keying and monitor share the last 4095 bytes of text for the current CW session. C clears the transcript. S saves it as a text file in `/sd/cw` or `/int/cw` before you leave CW. The decoder does not save microphone audio. Preferences and scores live in `/int/cw`. Leave the lesson to save your latest scores before switching off.

## Voice memos

VOICE is built into both flavours. Press R to record, then Space, Enter or the screen to stop and save. Use the arrows or trackball to select a memo, Enter to listen, and D to delete with confirmation. Playback follows the volume in SETUP → Sound.

If you hear system beeps but a memo is silent, press **T** in the VOICE list. A short 500 Hz tone tests the same PCM output and volume control used by Play, independently of the microphone. Record a fresh memo and watch the dBFS meter as you speak. **NO SIGNAL** means the samples are flat or nearly flat. The WAV stays on disk for inspection. You can play it on a computer to check the recording independently.

On T-Deck the ES7210 sends four slots per frame. BlackDeck uses the [two wired microphones](https://github.com/Xinyuan-LilyGO/LilyGoLib/blob/master/docs/hardware/lilygo-t-deck.md) in the [LilyGO slot order](https://github.com/Xinyuan-LilyGO/LilyGoLib/blob/master/examples/factory/hal_es7210_microphone.cpp). It switches inputs if one signal is more than four times stronger. VOICE and CW use the same microphone driver.

Memos use 16-bit mono PCM WAV at 16 kHz (about 1.9 MB per minute). VOICE lists `/sd/voice` when a card is mounted and `/int/voice` otherwise. FILES can open recordings from either location. Stop recording before removing the card.

## Tab5 camera

Open CAMERA with Ctrl+V from Home. Insert a writable microSD before opening the app. Enter or Space saves a full 1280×720 JPEG. V starts a silent Motion-JPEG AVI and V again finishes it. Esc finalizes any open clip before leaving. The bottom row also accepts taps. The encoder targets up to ten frames per second and writes the actual average frame interval into the AVI header. Use FILES → sd → DCIM to view the result. VOICE records separate audio files.

## USB drive on both devices

Connect a USB-C data cable with a card inserted. On Tab5 use USB-C for the computer and leave the USB-A host port free. `SETUP > Storage > When connected to a PC` chooses what
happens: `ask` (default), `share SD`, or `serial only`; `Share SD card over USB now` starts it by hand.
While shared, the USB DRIVE page is shown, the device itself has no `/sd`, and the T-Deck mesh keeps running.
Eject the drive on the computer (the page closes by itself) or press a key to stop.
The single USB port cannot be serial console and drive at once: flashing works whenever the card is not shared.
Stop any recording before sharing. A charge-only cable cannot carry data. This uses full-speed USB. **Physical transfer and ejection still need testing.**

## Editor keys

| Key | |
|---|---|
| `^z` / `^y` | undo / redo (typing is undone a word at a time) |
| `^m` | start or end a selection; moving the cursor extends it; `^a` selects all |
| `^c` / `^x` / `^v` | copy / cut / paste; the clipboard (64 KB) is shared between files and notes until reboot |
| `^s` `^f` `^k` `^q` | save, find, delete line, quit. For the menu use Ctrl+Enter on Tab5 or tap the microphone or trackball on T-Deck |

## Map: offline, down to the streets

`MAP` works with no network and no mesh. It always has the world map built into the firmware; put **map packs**
in `/sd/maps` and it draws motorways, roads, streets with their names, paths, railways, rivers, lakes, towns,
peaks with their elevation, huts and stations. Where the packs end, the built-in map takes over.

| Key | |
|---|---|
| arrows or trackball | move the map |
| pinch / spread two fingers or press `+` `-` | zoom, from the whole world to about 2 m per pixel |
| `c` or click (GPS models) | your position; the map then follows the GPS and shows speed and heading |
| `g` | go to a city by name, or to `lat,lon` |
| `k` / `j` / `x` | mark this place / list of marks / delete the mark under the centre |
| `r` (GPS models) | record a GPX track to `tracks/` on the SD card; it keeps recording while you use other apps |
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

## Source layout

```
flavours/tdeck/       T-Deck board drivers and PlatformIO component
flavours/tab5/        ESP-IDF project and board drivers in main/
flavours/<name>/app/  independent registry, launcher layout, fonts and one directory per app
commons/core/         framebuffer, input, TUI widgets, storage, config and launcher logic
commons/modules/      reusable C controllers, game engines, maps and media decoders
commons/hal/          shared ESP-IDF services and desktop hardware simulation
commons/mesh/         LoRa protocols, cryptography and MQTT
commons/vm/           compiler and virtual machine for .bda apps
sim/                  simulator and regression tests
tools/                generators, tests, QEMU runner and release script
website/              browser installer and per-board release files
```

To add a built-in app, put its C code in `flavours/<name>/app/<app>/` and register its entry point in that flavour's `app/registry.c`. Include `core/bd.h` for the TUI and `hal/hal.h` for device services. App functions draw and wait on `in_get()` until they return. New C files may require a CMake reconfigure. Keep reusable logic in `commons/`. A script only needs `app/<app>/<app>.bda` in the desired flavour, then rebuild the package.

## How it is built

The [source layout](../README.md#source-layout) separates board drivers, app views and reusable C code. The active flavour supplies its registry and its own UI, including the native fonts. Only its app directory is compiled with the shared code.

- Apps run in one foreground task and wait for input with `in_get()`.
- An RGB565 framebuffer and a shadow copy track changes. The T-Deck sends updates over SPI. The Tab5 transposes the changed pixels directly into the portrait MIPI-DSI buffer, with one physical pixel per application pixel. Touch uses the inverse transform.
- T-Deck uses light sleep in 150 ms intervals when the screen and radios are off. Tab5 idles with the display off and a fixed CPU clock.
- Large buffers use PSRAM. Tab5 uses the [Espressif board support package](https://components.espressif.com/components/espressif/m5stack_tab5_noglib) without LVGL.

## Known limitations

- Progressive JPEG, PNG and GIF are not supported.
- Video recording and playback are silent. Use VOICE for audio.
- Bluetooth: one phone at a time, no external keyboards or audio.
- Mesh: one network at a time. Meshtastic: no remote administration, store and forward, waypoints or neighbor info;
  MQTT without TLS, JSON topics or map reports. MeshCore: no room servers and no login to repeaters. With the mesh on, light sleep with the screen off is disabled.
- No OTA updates: updating is done over USB.

## Test status

After building both desktop simulators, run

```bash
python3 sim/tests/v04.py
python3 sim/tests/tab5.py
python3 sim/tests/media.py
python3 sim/tests/cw.py
python3 sim/tests/touch.py
```

See the [performance study](PERFORMANCE.md) for the UI benchmark, audio checks and physical test plan.

The CW tests feed generated signals and noise through the decoder at 12 to 30 WPM, then check the training screens, scores and saved transcripts on both flavours. The Tab5 touch tests send panel coordinates with the keyboard disconnected. They cover built-in apps, five arcade games, the bundled SD scripts, two-finger CW keying, wake, USB and recovery of hidden controls.

The media tests check microphone routing with a stub codec, compare every WAV playback sample to the saved PCM at the selected volume, and exercise the speaker test, JPEG and AVI capture, plus a simulated USB drive session with ejection. They use generated PCM and a moving test pattern. The interactive desktop recorder uses SDL audio devices.

`sim/tests/v04.py` checks T-Deck input, mesh and SD scripts. `sim/tests/tab5.py` checks HID codes, both panel orientations, native screenshots, app navigation, notes, map zoom, fonts and SD scripts. QEMU covers the S3 boot path. Neither simulator verifies physical display, touch, keyboard, storage, power, audio, wireless or USB behaviour on a real device.
