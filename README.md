# BlackDeck

Terminal-style firmware for two handhelds. Each flavour has its own apps and native display layout, built on shared C libraries.

| [LilyGO T-Deck / Plus](flavours/tdeck/README.md) | [M5Stack Tab5](flavours/tab5/README.md) |
| --- | --- |
| ![T-Deck mesh chat](website/shots/chat.png) | ![Tab5 chess](website/shots/tab5-chess.png) |
| 320 × 240 · Trackball, LoRa mesh and optional GPS | 1280 × 720 · Touch, optional keyboard, photos and video |
| [T-Deck guide](flavours/tdeck/README.md) | [Tab5 guide](flavours/tab5/README.md) |

Both include a file manager, notes, a text editor, offline maps, a voice recorder, a [Morse trainer and microphone decoder](docs/MANUAL.md#cw-morse-station), USB drive mode, chess, arcade games and a scripting language.

## Install

Choose your device in the [browser installer](https://gslf.it/blackdeck/) or follow its guide above to build locally. Back up internal storage before flashing. The new hardware drivers still need testing on physical devices.

## Explore

[User manual](docs/MANUAL.md) · [Build the installer](docs/MANUAL.md#installation) · [Source layout](docs/MANUAL.md#source-layout) · [Write an app](docs/APPS.md) · [Build maps](docs/MAPS.md)

[MIT](LICENSE) · [Spleen font](tools/fonts/LICENSE-spleen) · Map data © OpenStreetMap contributors (ODbL) and Natural Earth (public domain).
