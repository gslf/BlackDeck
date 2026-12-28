# BlackDeck 0.6.2 performance study

## Tab5 simulator results

These are medians from nine runs of each scene at 1280 × 720, with a fresh storage directory for every run. The baseline was the 0.6.1 simulator with the same counters added before changing the rendering and audio paths. Each pair reads from 0.6.1 to 0.6.2. Counts and CPU time cover the **whole scene**.

| Scene | Pixels in dirty spans | Pixels sent to display | Host CPU, ms |
| --- | ---: | ---: | ---: |
| Home, 30 moves | 11,430,720 → 2,764,800 | 2,764,800 → 2,764,800 | 21.709 → 2.127 |
| Setup, 30 moves | 5,235,840 → 2,764,800 | 2,764,800 → 2,764,800 | 19.515 → 2.067 |
| Notes, 30 keyboard characters | 143,424 → 18,144 | 17,685 → 17,685 | 6.486 → 0.249 |
| Notes, 30 on-screen keys | 31,536,816 → 323,904 | 271,755 → 271,755 | 34.884 → 0.317 |
| CW Free, 16 paddle taps | 1,554,912 → 83,248 | 1,010,142 → 59,182 | 4.334 → 0.821 |
| CW Send, 12 J/K presses | 5,486,455 → 378,012 | 4,668,070 → 55,366 | 8.877 → 1.800 |
| CW Send, 12 paddle taps | 5,486,455 → 378,012 | 4,668,070 → 55,366 | 8.927 → 1.387 |
| CW Free, 5 s idle | 0 → 0 | 0 → 0 | 2.880 → 0.290 |

Dirty spans count the pixels considered for comparison before skipping identical content. Display output counts the rectangles submitted after merging rows. On Home and Notes the same visible result now takes less work. Send also avoids displaying a cleared keypad between successive events. The generated lessons and clock changes can vary. A separate comparison of 46 captures covering Home, Setup, Files, Apps and Notes found identical image data below the status bar.

Host process CPU time excludes time spent waiting and depends on the computer. The simulator advances a virtual clock. It cannot measure touch latency, PSRAM bandwidth, PPA throughput, display scan-out or speaker quality on a device.

## What changed

- The shared renderer skips clean regions and batches text padding. Home, pop-ups, Files, Notes, Apps and the main Setup list refresh the previous and current selections when the viewport stays put. The editor retains two bytes per visible character and falls back to a full redraw if allocation fails.
- The Tab5 keyboard lives in a separate layer. A key press normally changes just the affected keys. The input loop sleeps up to 4 ms between idle polls, down from 10 ms. The minimum gap between ordinary taps fell from 120 to 32 ms. CW paddles read contacts directly.
- Large Tab5 display updates use the ESP32-P4 pixel processing accelerator to rotate RGB565 bands of at least 32,768 pixels and 32 rows. Smaller updates, inversion and accelerator errors use the CPU. Rotation takes place at native resolution. The cutoff is an initial engineering choice pending device profiling.
- CW keeps the pad faces on screen and updates a narrow indicator. Only new transcript characters are drawn until scrolling is necessary. A lesson saves scores on exit to avoid flash writes during keying. A reset during a lesson can lose its latest results.
- On both ESP targets a priority 8 task on core 1 generates signed 16-bit mono audio. The UI runs on core 0. I2S writes pace the producer outside the lock. The 16 kHz stream uses 80 frames per block (5 ms), with four transmit DMA descriptors (20 ms nominal capacity). The former Tab5 BSP defaults of six 240-frame descriptors amount to 90 ms at this rate. Queue capacity alone does not determine key-to-sound latency.
- The tone generator uses continuous phase, an interpolated sine table, a precomputed raised-cosine envelope and peak headroom. It skips synthesis while silent. The microphone mixer advances its oscillator by complex multiplication and normalizes every 256 samples.

## Repeat the checks

Run from the repository root with the desktop simulator dependencies installed.

```sh
make -C sim
make -C sim FLAVOUR=tab5
python3 sim/tests/perf.py --runs 9 --check
python3 sim/tests/cw.py
python3 sim/tests/touch.py
python3 sim/tests/tab5.py
python3 sim/tests/media.py
python3 sim/tests/v04.py
```

The benchmark accepts `--bin PATH` for another instrumented Tab5 simulator. The regression checks use pixel budgets so they can run on different hosts. The fill counter reports the clipped area requested, including pixels that already had the right colour.

The audio test checks every sample of both paddle marks at 20 WPM and 600 Hz against a double-precision reference, including the 5 ms ramps. Both durations matched 60 and 180 ms, with a peak of 22,937 at maximum volume and less than four PCM counts of error. The decoder also recovered four messages with added noise at 12–30 WPM. The two simulators produced identical PCM for SOS at default settings.

## Device verification still needed

1. On Tab5, use CW Send and Free with the A164 and with the keyboard detached. Hold each paddle, alternate, squeeze both, toggle the hint and advance a lesson. Check for blank frames, stale highlights and missed releases.
2. On each board, compare the same 600 Hz signal at medium volume and at maximum. Check for clicks, dropouts, clipped peaks and repeated samples during rapid input. Repeat after switching between microphone and speaker. Verify VOICE recording and playback on the same bus.
3. For latency, record key activation and the first audible or visible response together over at least 100 presses. Report the median, 95th percentile and maximum separately for touch and keyboard. Monitor DMA underruns under load.
4. Test both Tab5 rotations with normal, inverted and BGR settings. Check partial updates against full redraws in the editor, keyboard, maps and camera. Profile with and without hardware rotation before tuning the cutoff. Check power consumption during idle input polling.
