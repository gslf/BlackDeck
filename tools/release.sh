#!/bin/sh
# Build just one flavour, or both for a complete installation site.
set -eu
cd "$(dirname "$0")/.."
if [ "$#" -eq 0 ]; then set -- tdeck tab5; fi
for flavour do
    case "$flavour" in
        tdeck) "${PIO:-pio}" run -e tdeck ;;
        tab5)  "${IDF_PY:-idf.py}" -C flavours/tab5 build ;;
        *) echo "Usage: $0 [tdeck|tab5 ...]" >&2; exit 2 ;;
    esac
    python3 tools/package_firmware.py "$flavour"
done
