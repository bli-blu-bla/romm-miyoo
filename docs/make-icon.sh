#!/bin/sh
# Makes the app icon of docs/icon.svg (rsvg-convert): 74 px, as Onion's
# icons. Writes pkg/App/RomM/icon.png and Onion's copy.
set -e
cd "$(dirname "$0")/.."
OUT=pkg/App/RomM/icon.png
rsvg-convert -w 74 -h 74 docs/icon.svg -o "$OUT"
cp "$OUT" pkg/Icons/Default/app/romm.png
