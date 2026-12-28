#!/bin/sh
# Run a simulator script headless and convert the BMP shots it writes to PNG at native resolution on Tab5 and 2x on T-Deck.
# usage: tools/shot.sh SCRIPT [BUILD_DIR]   (shots land where the script says)
set -e
cd "$(dirname "$0")/.."
B=${2:-build}
SDL_VIDEODRIVER=dummy timeout 120 sim/$B/blackdeck-sim --root "${SIM_ROOT:-sim/root}" --script "$1"
for f in $(awk '$1=="shot"{print $2}' "$1"); do
  ffmpeg -loglevel error -y -i "$f" -vf 'scale=max(640\,iw):-1:flags=neighbor' "${f%.bmp}.png" && rm -f "$f"
done
