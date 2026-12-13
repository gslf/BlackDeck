#!/bin/sh
# Build the firmware and refresh the web installer (firmware, manifest and SD apps).
set -e
cd "$(dirname "$0")/.."
PIO=${PIO:-pio}
command -v "$PIO" >/dev/null 2>&1 || PIO="$HOME/.local/bin/pio"
"$PIO" run -e tdeck
B=.pio/build/tdeck
V=$(sed -n 's/^#define BD_VERSION "\(.*\)"/\1/p' src/core/bd.h)
mkdir -p web/firmware
cp "$B/bootloader.bin" "$B/partitions.bin" "$B/firmware.bin" web/firmware/
(cd sdcard && zip -q - apps/*.bda) > web/apps.zip
KB=$(( ($(wc -c < "$B/firmware.bin") + 1023) / 1024 ))
cat > web/manifest.json <<JSON
{
  "name": "BlackDeck",
  "version": "$V",
  "size_kb": $KB,
  "new_install_prompt_erase": true,
  "builds": [
    {
      "chipFamily": "ESP32-S3",
      "parts": [
        { "path": "firmware/bootloader.bin", "offset": 0 },
        { "path": "firmware/partitions.bin", "offset": 32768 },
        { "path": "firmware/firmware.bin", "offset": 65536 }
      ]
    }
  ]
}
JSON
echo "release $V ready in web/ ($KB KB)"
