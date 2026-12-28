# BlackDeck for M5Stack Tab5

[BlackDeck](../../README.md) · [Browser installer](https://gslf.it/blackdeck/?device=tab5) · [Manual](../../docs/MANUAL.md)

The 1280×720 interface opens in landscape with the keyboard below the screen. Choose 106×30 or 80×22 cells in **SETUP → Display**. Rotate 180° changes display and touch together.

![Tab5 launcher and Ctrl shortcuts](../../website/shots/tab5.png)

## Without the keyboard

Tap an app in Home or tap **ABC** to search and press Enter. The toolbar also works in full-screen games and installed `.bda` apps.

- **Esc** goes back. **GO** opens the app switcher. During capture or CW practice the same button becomes **Enter**. In scripts it becomes **Quit**.
- **Nav** shows arrows, Tab, OK, Backspace, Space and Enter. Hold an arrow or Backspace to repeat.
- **ABC** opens the full keyboard. Tap Ctrl or Shift, then a key. Caps stays active until toggled or the keyboard closes. **Move** switches between the top and bottom edges. **Hide** returns to the small toolbar.

In **SETUP → Keyboard & input → On-screen keys**, **Auto** shows the controls whenever the A164 is disconnected. **On** keeps them visible with a keyboard attached. **Off** hides them. To recover, hold two fingers along the top edge for 1.2 seconds.

| Touch keyboard | CW paddles and straight key |
| --- | --- |
| ![On-screen keys](../../website/shots/tab5-touch.png) | ![CW free keying](../../website/shots/tab5-cw-key.png) |

## From Home

Hold **Ctrl** and press the letter beside an app. Use Esc for back, Ctrl+Space for GO and Ctrl+P for a screenshot. The editor keeps its own commands, including Ctrl+F to find, Ctrl+V to paste and Ctrl+Enter for the menu.

| Shortcut | Action |
| --- | --- |
| Ctrl+W | [**CW**](../../docs/MANUAL.md#cw-morse-station) · Practise sending and receiving or decode microphone audio. Tap DIT or DAH, hold the centre key or squeeze both paddles. Open the Morse table with 7. |
| Ctrl+V | **CAMERA** · Enter takes a JPEG. V starts or stops a silent 720p Motion-JPEG AVI. Both go to `/sd/DCIM`. |
| Ctrl+R | **VOICE** · R records, Space stops, Enter plays the selected WAV and T tests the speaker. |
| Ctrl+F | **FILES** · Browse microSD and internal flash, view photos, play clips or listen to memos. |
| Ctrl+E / Ctrl+N | **EDIT / NOTES** · Write a document or an autosaving note. |
| Ctrl+O / Ctrl+C | **MAP / CHESS** · Explore offline maps or play against the engine. |
| Ctrl+S | **SETUP** · Open Storage to share the microSD over USB-C. |

| Editor | USB drive settings |
| --- | --- |
| ![Tab5 editor](../../website/shots/tab5-edit.png) | ![Tab5 storage settings](../../website/shots/tab5-storage.png) |
| **Camera • simulator test pattern** | **Offline map** |
| ![Simulated camera preview](../../website/shots/tab5-camera.png) | ![Tab5 map](../../website/shots/tab5-map.png) |

Use a USB-C data cable. Choose **SETUP → Storage → Share SD card over USB now**. While the computer owns the card, BlackDeck releases its local mount. Eject the drive on the computer before disconnecting. For more details see the [USB guide](../../docs/MANUAL.md#usb-drive-on-both-devices).

## Build and flash

This experimental build targets ESP32-P4 silicon revisions 0.x and 1.x, the onboard SC2356 camera, ES7210 microphone and [A164 keyboard](https://docs.m5stack.com/en/protocol/A164/I2C) on Ext.Port1. WiFi and BLE require compatible ESP-Hosted firmware on the C6. The installer updates only the P4. Hardware validation is pending.

Back up the device. Activate [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32p4/get-started/) with P4 tools (tested with 6.1.0). Run from the repository root.

```sh
idf.py -C flavours/tab5 build
idf.py -C flavours/tab5 flash
```

For [download mode](https://docs.m5stack.com/en/core/Tab5), connect USB-C, hold power until the green LED flashes and release. To build the web package run `tools/release.sh tab5`. For the SDL2 simulator install libjpeg development headers and run `make -C sim FLAVOUR=tab5 run`.
