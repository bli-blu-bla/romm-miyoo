#!/bin/sh
# Builds the app for the host and checks the main flows against the mock.
set -u
cd /tmp
gcc -O1 -g -std=gnu11 -Wall -Wno-format-truncation -DPLATFORM_LINUX \
  -I/ws/src -I/ws/.onion/include -I/ws/.onion/third-party/redamp/third_party \
  /ws/src/*.c /ws/.onion/include/cjson/cJSON.c -o /tmp/romm-host \
  -lSDL -lSDL_ttf -lcurl -lpthread -lm || exit 1

FAILS=0
check() { # name, description, command
  if sh -c "$3"; then echo "PASS  $1: $2"; else echo "FAIL  $1: $2"; FAILS=$((FAILS+1)); fi
}
O=/out
RUN=/ws/tests/run.sh

# Browse a platform, details, download a single-file game
$RUN browse "DDDADXAM" token
check browse "game downloaded into Roms/GBA" "test -s '$O/browse/Roms/GBA/Fusion (USA).gba'"
check browse "box art saved to Imgs" "test -s '$O/browse/Roms/GBA/Imgs/Fusion (USA).png'"
check browse "covers fetched (path with ?ts= and a space)" "grep -q 'cover/big.png?ts=2026-12-05%2015' $O/browse/server.log"

# A game of several files: zipped by RomM, unpacked into a folder
$RUN multi "UUAXAM" token
check multi "multi-file game unpacked" "test -f '$O/multi/Roms/PS/Final Fantasy VII (Europe)/game.m3u'"

# Search
$RUN search "YDDRRRRRRAUULLLLASM" token
check search "search request sent" "grep -q 'search_term=me' $O/search/server.log"

# Pairing as a device, then games sent from RomM
$RUN device "DAwwwABBAwwM" pre 1
check device "pairing page address with user_code" "grep -q 'pairing: open http://127.0.0.1:8080/pair/device?user_code=' $O/device/app.log"
check device "offered for installs in RomM after pairing" "grep -q 'REPORT /api/devices/dev-42 {\"capabilities\": {\"remote_install\": true}}' $O/device/server.log"
check device "token and device id saved" "grep -q 'device_id=dev-42' $O/device/home/romm.cfg"
check device "sent game installed, reported done" "grep -q 'installs/r1 {\"status\": \"done\"' $O/device/server.log"
check device "game already there reported" "grep -q 'installs/r2 {\"status\": \"already_installed\"' $O/device/server.log"
check device "no folder chosen reported as failed" "grep -q 'installs/r3 {\"status\": \"failed\"' $O/device/server.log"

# User name and password: registers itself as a device
$RUN basic "BwM" user 1
check basic "registered with the install capability" "grep -q 'register .*\"capabilities\": {\"remote_install\": true}' $O/basic/server.log"
check basic "registered as a device" "grep -q 'device_id=dev-basic' $O/basic/home/romm.cfg"

# Errors are shown, not crashed on
$RUN bad "AwM" bad
check bad "login refused shown, clean exit" "! grep -q 'app exit' $O/bad/app.log"
$RUN down "AwM" down
check down "server down shown, clean exit" "! grep -q 'app exit' $O/down/app.log"

# Saves: synced when the app opens (a conflict: Y takes RomM's), then again by hand
$RUN saves "YAwDAAM" saves
S=$O/saves/Saves/CurrentProfile/saves
check saves "new save uploaded with its core and slot" "grep -q 'UPLOAD rom=2 emulator=gpSP slot=autosave name=Fusion (USA).srm overwrite=false session=1 data=fusion-local' $O/saves/server.log"
check saves "RomM's save downloaded into the console's core folder" "test \"\$(cat '$S/Snes9x/Super Metroid (Japan, USA).srm')\" = metroid-server"
check saves "resume point of that game put aside" "test ! -e '$O/saves/Saves/CurrentProfile/states/Snes9x/Super Metroid (Japan, USA).state.auto' && ls $O/saves/home/save-backup/Snes9x | grep -q 'state.auto'"
check saves "conflict: RomM's save taken, the Miyoo's kept aside" "test \"\$(cat '$S/gpSP/Minish Adventure (Europe).srm')\" = minish-server && cat $O/saves/home/save-backup/gpSP/Minish* | grep -q minish-local"
check saves "same save left alone" "! grep -q 'rom=3 ' $O/saves/server.log && test \"\$(cat '$S/gpSP/Advance Wars (USA).srm')\" = aw-same"
check saves "session completed" "grep -q 'COMPLETE /api/sync/sessions/1/complete {\"operations_completed\": 4, \"operations_failed\": 0}' $O/saves/server.log"
check saves "game named otherwise found by its MD5, its save uploaded" "grep -q 'UPLOAD rom=5 emulator=Snes9x .*name=chrono_trigger.srm .*data=chrono-local' $O/saves/server.log"
check saves "save of a game RomM lacks counted, not sent" "grep -q 'unmatched=1' $O/saves/app.log && ! grep -q 'UPLOAD.*Homebrew' $O/saves/server.log"
check saves "second sync: nothing left to do" "grep -q 'saves: ok=1 saves=5 up=0 down=0 removed=0 conflicts=0 skipped=0 failed=0' $O/saves/app.log"
check saves "games learnt for the next time" "grep -q '^2	GBA	Fusion (USA).gba' $O/saves/home/games.cfg"
check saves "ids of another server not used, the list noted for this one" "! grep -q 'rom=3 ' $O/saves/server.log && grep -q '^server	http://127.0.0.1:8080\$' $O/saves/home/games.cfg"

echo "$FAILS failed"
[ $FAILS -eq 0 ]
