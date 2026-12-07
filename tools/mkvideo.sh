#!/bin/sh
# Convert any video to the Motion-JPEG AVI that BlackDeck plays.
# usage: tools/mkvideo.sh input.mp4 output.avi [fps] [quality 2..31, lower = better]
set -e
[ $# -ge 2 ] || { echo "usage: $0 input output.avi [fps=12] [q=6]"; exit 1; }
ffmpeg -y -i "$1" -an -vf "fps=${3:-12},scale=320:240:force_original_aspect_ratio=decrease:force_divisible_by=2" \
  -c:v mjpeg -pix_fmt yuvj420p -q:v "${4:-6}" "$2"
