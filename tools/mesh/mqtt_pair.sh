#!/bin/sh
# Two simulator instances with no radio link, joined only by an MQTT broker on localhost:
# A uplinks its message, B must receive it from the broker.   usage: tools/mesh/mqtt_pair.sh [SIM_BUILD_DIR]
set -e
cd "$(dirname "$0")/../.."
B=${1:-build}; PORT=18831; T=$(mktemp -d)
mkdir -p "$T/a/sd" "$T/a/int" "$T/b/sd" "$T/b/int"
python3 tools/mesh/mqtt_broker.py $PORT "$T/broker.log" --replay & BR=$!
trap 'kill $BR 2>/dev/null' EXIT
sleep 0.5
SETUP="wait 300
type mesh
key enter
type s
key right
key down
key right
key down 11
key right
key down 2
key enter
key bksp 30
type 127.0.0.1:$PORT
key enter
key enter
key enter
key enter
key bksp
wait 3000"
printf '%s\nkey enter\ntype Hello over the broker\nkey enter\nwait 8000\nend\n' "$SETUP" > "$T/a.txt"
printf '%s\nwait 8000\nend\n' "$SETUP" > "$T/b.txt"
BD_NET=1 BD_SIM_ID=1 SDL_VIDEODRIVER=dummy timeout 120 sim/$B/blackdeck-sim --root "$T/a" --script "$T/a.txt" >/dev/null 2>"$T/a.log" || { cat "$T/a.log"; exit 1; }
echo "publishes seen by the broker: $(wc -l < "$T/broker.log")"; cut -d' ' -f1 "$T/broker.log" | sort | uniq -c
BD_NET=1 BD_SIM_ID=2 SDL_VIDEODRIVER=dummy timeout 120 sim/$B/blackdeck-sim --root "$T/b" --script "$T/b.txt" >/dev/null 2>"$T/b.log" || { cat "$T/b.log"; exit 1; }
strings "$T/b/int/mesh/mt.log" 2>/dev/null | grep -q "Hello over the broker" && echo "PASS: B received A's message through MQTT" || { echo "FAIL: nothing arrived through MQTT"; exit 1; }
