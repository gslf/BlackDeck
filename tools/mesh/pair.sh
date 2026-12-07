#!/bin/sh
# Two simulator instances talk through the fake radio: everything device A transmits
# is replayed into device B, which must then show A as a node and A's message in the chat.
# usage: tools/mesh/pair.sh mt|mc [SIM_BUILD_DIR]     (screenshots in sim/out/pair-*.png)
set -e
cd "$(dirname "$0")/../.."
MODE=${1:-mt}; B=${2:-build}; N=1; [ "$MODE" = mc ] && N=2
T=$(mktemp -d)
mkdir -p "$T/a/sd" "$T/a/int" "$T/b/sd" "$T/b/int" sim/out
SETUP="wait 300
type mesh
key enter
type s
key right $N
key down
key right
key bksp
wait 500"
printf '%s\ntype a\nwait 20000\nkey enter\ntype Hello from the first radio\nkey enter\nwait 15000\nend\n' "$SETUP" > "$T/a.txt"
BD_RADIO_LOG=1 BD_SIM_ID=1 SDL_VIDEODRIVER=dummy timeout 120 sim/$B/blackdeck-sim --root "$T/a" --script "$T/a.txt" 2> "$T/a.log" >/dev/null
grep -c '^tx ' "$T/a.log" | sed 's/^/packets sent by A: /'
{ printf '%s\n' "$SETUP"; grep '^tx ' "$T/a.log" | sed 's/^tx [0-9]*:/radio /' | awk '{print; print "wait 400"}'
  printf 'wait 500\nshot sim/out/pair-%s-home.bmp\nkey enter\nshot sim/out/pair-%s-chat.bmp\nkey esc\ntype n\nshot sim/out/pair-%s-nodes.bmp\nend\n' "$MODE" "$MODE" "$MODE"; } > "$T/b.txt"
BD_SIM_ID=2 SDL_VIDEODRIVER=dummy timeout 120 sim/$B/blackdeck-sim --root "$T/b" --script "$T/b.txt" >/dev/null 2>"$T/b.log" || { cat "$T/b.log"; exit 1; }
for v in home chat nodes; do ffmpeg -loglevel error -y -i sim/out/pair-$MODE-$v.bmp -vf scale=640:480:flags=neighbor sim/out/pair-$MODE-$v.png && rm -f sim/out/pair-$MODE-$v.bmp; done
strings "$T/b/int/mesh/$MODE.log" 2>/dev/null | grep -q "Hello from the first radio" && echo "PASS: B received A's message ($MODE)" || { echo "FAIL: message not received ($MODE)"; exit 1; }
