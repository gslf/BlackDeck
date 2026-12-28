Portable modules from [CWtty 1.2.0](https://github.com/gslf/CWtty/tree/5f36762c173455f8cbe7681694d5b664dfb0f0d1/src), under the included MIT license.

BlackDeck supplies the audio and UI adapters in the parent directory. Local changes trim settings.h to the offline fields, reduce the DSP history and event buffers for 20 ms microphone blocks, and replace per-sample trigonometry with an interpolated fixed-point oscillator for the sidetone and a quadrature oscillator for reception. The parent directory feeds the keyer in 5 ms blocks and runs the ESP audio producer on core 1.
