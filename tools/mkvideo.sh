#!/bin/sh
# Convert any video to the Motion-JPEG AVI that BlackDeck plays.
# usage: FLAVOUR=tab5 tools/mkvideo.sh input.mp4 output.avi [fps] [quality 2..31, lower = better]
set -e
[ $# -ge 2 ] || { echo "usage: $0 input output.avi [fps=12] [q=6]"; exit 1; }
case "${FLAVOUR:-tdeck}" in
  tdeck) size=320:240 ;;
  tab5) size=1280:720 ;;
  *) echo "Unknown flavour" >&2; exit 1 ;;
esac
ffmpeg -y -i "$1" -an -vf "fps=${3:-12},scale=$size:force_original_aspect_ratio=decrease:force_divisible_by=2" \
  -c:v mjpeg -pix_fmt yuvj420p -q:v "${4:-6}" "$2"
