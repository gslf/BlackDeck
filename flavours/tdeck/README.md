# BlackDeck for LilyGO T-Deck and T-Deck Plus

[BlackDeck](../../README.md) · [Browser installer](https://gslf.it/blackdeck/?device=tdeck) · [Manual](../../docs/MANUAL.md)

A 320×240 interface with 53×20 or 40×15 text cells, trackball navigation and LoRa messaging. Type the first letters of an app and press Enter to launch it.

| Launcher | Mesh chat |
| --- | --- |
| ![T-Deck launcher](../../website/shots/launcher.png) | ![LoRa channel](../../website/shots/chat.png) |
| **Street map** | **Voice recorder** |
| ![Offline map](../../website/shots/mapstreets.png) | ![Recording a memo](../../website/shots/voice.png) |
| **CW practice** | **Microphone decoder · simulated signal** |
| ![CW station](../../website/shots/cw.png) | ![CW decoder](../../website/shots/cw-rx.png) |

## Controls

Roll the trackball to move, click to select and hold for back. Hold the microphone key as a modifier. On keyboards without raw mode, hold the trackball instead.

- **Mic + Space** opens GO. **Mic + Q** goes back. Use **Mic + Shift + letter** for a direct jump.
- **Mic + Shift + W** opens [CW](../../docs/MANUAL.md#cw-morse-station). Practise copying and sending, or decode a tone through the microphone. Use J/K or the touch paddles. For a sustained straight key use the centre pad or hold Space on a keyboard with release events. Press 7 in CW to open the Morse table.
- **Mic + Shift + R** opens VOICE. R starts recording, Space stops, Enter plays the selected memo and D deletes after confirmation. Press T in the list to [test the speaker](../../docs/MANUAL.md#voice-memos). The built-in microphone records WAV files under `/sd/voice` or `/int/voice` without a card.
- **Mic + Shift + M** opens MESH. Press S to select Meshtastic or MeshCore and set the radio region. See the [mesh guide](../../docs/MANUAL.md#t-deck-mesh-with-meshtastic-and-meshcore).
- **Mic + Shift + O** opens MAP. Install [map packs](../../docs/MAPS.md) for street detail. GPS tracking requires a receiver.
- **SETUP → Storage → Share SD card over USB now** mounts the card on a computer. Eject it from the computer before disconnecting USB-C.

## Build and flash

Back up internal storage. Install [PlatformIO](https://platformio.org/install/cli) and run from the repository root.

```sh
pio run -e tdeck
pio run -e tdeck -t upload
```

If the port is missing, hold the trackball down while powering on. Run `tools/release.sh tdeck` for the web package, or `make -C sim run` with SDL2 for the desktop simulator. The S3 boot path can also run in [QEMU](../../docs/MANUAL.md#qemu-emulated-esp32-s3). The audio and USB drivers still need physical testing.
