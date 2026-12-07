#!/bin/sh
# Builds the app for the host and checks the main flows against the mock.
set -u
cd /tmp
gcc -O1 -g -std=gnu11 -Wall -Wno-format-truncation -DPLATFORM_LINUX -DROMM_VERSION='"1.0.0"' \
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
check browse "small covers fetched (path with ?ts= and a space)" "grep -q 'cover/small.png?ts=2026-12-05%2015' $O/browse/server.log"
check browse "only RomM's small cover asked for, nothing else when it fails" "grep -q 'COVER /assets/romm/resources/roms/1/cover/small.png' $O/browse/server.log && ! grep -q 'cover/big' $O/browse/server.log"
check browse "covers of the next games fetched ahead" "grep -q 'COVER /assets/romm/resources/roms/1/' $O/browse/server.log"
check browse "one connection kept for the covers" "test \$(grep -c '^mock: COVER' $O/browse/server.log) -ge 3 && test \$(grep '^mock: COVER' $O/browse/server.log | sed 's/.*port=//' | sort -u | wc -l) -eq 1"

# Scrolled on while a cover is slow to come: the next one fetched at once,
# not after it
MOCK_SLOW_COVER=1 $RUN slowcover "DDDADwwwM" token
L=$O/slowcover/server.log
check slowcover "slow cover given way when scrolled past" "grep -q 'cover 1: given way' $O/slowcover/app.log"
check slowcover "next cover fetched before the slow one is done" "grep -n -e 'COVER /assets/romm/resources/roms/2/' -e 'COVER-DONE 1' $L | head -1 | grep -q 'roms/2/'"

# A game of several files: zipped by RomM, unpacked into a folder
$RUN multi "UUAXAM" token
check multi "multi-file game unpacked" "test -f '$O/multi/Roms/PS/Final Fantasy VII (Europe)/game.m3u'"

# Search
$RUN search "YDDRRRRRRAUULLLLASM" token
check search "search request sent" "grep -q 'search_term=me' $O/search/server.log"

# Pairing as a device, then games sent from RomM
$RUN device "DAwwwABBAwwM" pre 1
check device "pairing page address with user_code" "grep -q 'pairing: open http://127.0.0.1:8080/pair/device?user_code=' $O/device/app.log"
check device "pairing asks for the right to create platforms" "grep 'mock: init' $O/device/server.log | grep -q platforms.write"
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
check saves "game lookups together, over at most 4 kept connections" "test \$(grep -c '^mock: LOOKUP' $O/saves/server.log) -ge 6 && test \$(grep '^mock: LOOKUP' $O/saves/server.log | sed 's/.*port=//' | sort -u | wc -l) -le 4"
check saves "games learnt for the next time" "grep -q '^2	GBA	Fusion (USA).gba' $O/saves/home/games.cfg"
check saves "ids of another server not used, the list noted for this one" "! grep -q 'rom=3 ' $O/saves/server.log && grep -q '^server	http://127.0.0.1:8080\$' $O/saves/home/games.cfg"

# Save sync off by default (no save_sync in romm.cfg): not on start, nor by hand
SAVE_SYNC= $RUN nosync "DAwM" saves
check nosync "save sync off by default: RomM not asked" "! grep -q 'NEGOTIATE' $O/nosync/server.log && ! grep -q 'GET /api/saves' $O/nosync/server.log"
check nosync "saves left alone" "test \"\$(cat '$O/nosync/Saves/CurrentProfile/saves/gpSP/Fusion (USA).srm')\" = fusion-local"

# Save sync by hand only: not when the app opens, with "Sync saves" in the list
SAVE_SYNC=2 $RUN manualstart "wM" saves
check manualstart "manual save sync: RomM not asked on start" "! grep -q 'negotiate' $O/manualstart/server.log && ! grep -q 'GET /api/saves' $O/manualstart/server.log"
SAVE_SYNC=2 $RUN manual "DAYwAM" saves
check manual "manual save sync: synced with A on \"Sync saves\"" "grep -q 'UPLOAD rom=2 emulator=gpSP' $O/manual/server.log && grep -q 'saves: ok=1' $O/manual/app.log"

# Kept answers: platforms, \"install on device\" and the capabilities not asked again
$RUN cached "DDDADXAM" cached
L=$O/cached/server.log
check cached "platforms from the cache" "! grep -q 'GET /api/platforms' $L && test -s '$O/cached/Roms/GBA/Fusion (USA).gba'"
check cached "heartbeat from the cache, games sent still asked for" "! grep -q '/api/heartbeat' $L && grep -q 'installs/claim' $L"
check cached "capabilities not declared again" "! grep -q 'REPORT /api/devices/dev-42 ' $L"
check device "answers kept in cache.json" "grep -q '\"platforms_all\"' $O/device/home/cache.json && grep -q '\"capabilities\":{\"time\":[0-9]*,\"value\":\"dev-42\"}' $O/device/home/cache.json"

# Games only on the Miyoo: SELECT on Game Boy Advance, X uploads them all
$RUN upload "DDDEXAAM" upload
L=$O/upload/server.log
check upload "game RomM has by name not offered" "! grep -q 'UPLOAD-START.*Fusion' $L"
check upload "game RomM has by its MD5 not uploaded" "grep -q 'by-hash?md5_hash=$(printf minish | md5sum | cut -c1-32)' $L && ! grep -q 'UPLOAD-START.*minish' $L"
check upload "big game in two chunks, put together whole" "grep -q 'name=My Hack.gba size=5000000 chunks=2' $L && grep -q \"UPLOAD-DONE platform=1 name=My Hack.gba size=5000000 md5=\$(md5sum < '$O/upload/Roms/GBA/My Hack.gba' | cut -c1-32)\" $L"
check upload "name outside Latin-1 in the body, not the header" "grep -q 'name=Pokémon Hack.gba size=4 chunks=1 header-name=Pok_' $L"
check upload "folder game not uploaded" "! grep -q 'UPLOAD-START.*Multi' $L"
check upload "platform scanned afterwards" "grep -q 'SCAN {\"type\": \"quick\", \"platforms\": \[1\]}' $L"
check upload "RomM's games of the platform kept" "grep -q '^since	2026-12-01T10:00:00' $O/upload/home/cache/names-1.txt && grep -q '^2	Fusion (USA).gba	Fusion (USA)' $O/upload/home/cache/names-1.txt"
check upload "progress of upload all shown" "grep -q 'upload: 1 found in RomM under another name' $O/upload/app.log"

# A platform without games in RomM, with games on the Miyoo: listed, A opens them to upload
$RUN n64 "UUUAXAAM" n64
check n64 "platform with games only here listed" "grep -q 'platforms: 25 shown (1 none in RomM, 0 not in RomM), 0 without games here hidden' $O/n64/app.log"
check n64 "console icon of Onion's menu found" "grep -q 'icons: 2 consoles' $O/n64/app.log && grep -q 'icon N64 loaded' $O/n64/app.log"
check n64 "icon of a console not active in Onion (Package Manager)" "grep -q 'icon PS loaded' $O/n64/app.log"
# A folder with games RomM has no platform of: created in RomM, then uploaded to
$RUN newplat "DDAAXAABAM" newplat
check newplat "folder RomM lacks listed" "grep -q 'platforms: 1 shown (0 none in RomM, 1 not in RomM), 25 without games here hidden' $O/newplat/app.log"
check newplat "platform created in RomM" "grep -q 'ADD-PLATFORM {\"fs_slug\": \"atari2600\"}' $O/newplat/server.log && grep -q 'create platform atari2600: 200, id 200' $O/newplat/app.log"
check newplat "its games uploaded to it" "grep -q 'UPLOAD-DONE platform=200 name=Pitfall Homebrew.a26' $O/newplat/server.log"
check newplat "back: RomM's platforms asked again, A opens its games in RomM" "grep -q 'platforms: 1 shown (0 none in RomM, 0 not in RomM)' $O/newplat/app.log && grep -q 'GET /api/roms?.*platform_ids=200' $O/newplat/server.log"

$RUN pmgr "UUM" n64
check pmgr "console not active in Onion: noted in the side panel" "grep -q 'console PS only in the Package Manager' $O/pmgr/app.log && ! grep -q 'console N64 only' $O/pmgr/app.log"
check n64 "its games uploaded to it" "grep -q 'UPLOAD-START .* platform=5 name=Mario Homebrew.z64' $O/n64/server.log"
# Setting: platforms without games on the Miyoo hidden
$RUN hide "SDDDDDDABM" hide
check hide "only platforms with games here shown" "grep -q 'platforms: 1 shown (0 none in RomM, 0 not in RomM), 24 without games here hidden' $O/hide/app.log"
check hide "shown again by the setting, saved" "grep -q 'platforms: 25 shown (1 none in RomM, 0 not in RomM), 0 without games here hidden' $O/hide/app.log && grep -q '^hide_platforms=0' $O/hide/home/romm.cfg"

# Opened again: only what changed in RomM asked for (a game renamed, one added)
MOCK_CHANGED=1 $RUN upkept "DDDEM" upkept
L=$O/upkept/server.log
check upkept "only the changes asked for" "grep -q 'platform_ids=1&limit=250&offset=0&order_by=id&updated_after=2026-12-01T10%3A00%3A00.000000%2B00%3A00' $L && ! grep -q 'platform_ids=1&limit=250&offset=0&order_by=id&with' $L"
check upkept "changes merged into the kept list" "grep -q '^2	Fusion (USA) (Rev 1).gba' $O/upkept/home/cache/names-1.txt && grep -q '^8	My Hack.gba' $O/upkept/home/cache/names-1.txt && grep -q '^since	2026-12-06T09:30' $O/upkept/home/cache/names-1.txt"
check upkept "kept list counted against RomM's" "grep -q 'srvlist 1: 4 games kept, up to date' $O/upkept/app.log"
# A game removed in RomM: the count differs, everything loaded again
MOCK_DROP=1 $RUN updrop "DDDEM" upkept
check updrop "removal noticed, loaded again" "grep -q 'srvlist 1: 3 kept, RomM has 2: loaded again' $O/updrop/app.log && grep -q 'platform_ids=1&limit=250&offset=0&order_by=id&with' $O/updrop/server.log && ! grep -q '^3	' $O/updrop/home/cache/names-1.txt"

check upload "pairing asks for upload and scan rights" "grep -q 'roms.write.*tasks.run' $O/device/server.log"

# Update of the app from GitHub: START, up to "Update app" (the last row), A, A to install
G=http://127.0.0.1:8080/gh
ROMM_UPDATE_URL=$G/new/releases/latest $RUN update "SUAAAw" token
check update "newer release found, files installed" "grep -q new-version '$O/update/home/romm' && grep -q 'new launcher' '$O/update/home/launch.sh'"
check update "program executable, download cleaned up" "test -x '$O/update/home/romm' && ! test -e '$O/update/home/update.zip' && ! test -e '$O/update/home/update.new'"
check update "exits with 3 for launch.sh to start it again" "grep -q 'update: installed 1.1.0 over 1.0.0' $O/update/app.log && grep -q 'app exit 3' $O/update/app.log"
check update "settings kept, no RomM login sent to GitHub" "grep -q token=tok-123 $O/update/home/romm.cfg && grep -q 'GITHUB.*ua=RedOnion-RomM/1.0.0 auth=None' $O/update/server.log && ! grep -q 'GITHUB.*auth=Bearer' $O/update/server.log"
ROMM_UPDATE_URL=$G/same/releases/latest $RUN uptodate "SUAAM" token
check uptodate "same version: nothing downloaded" "! grep -q 'GITHUB.*RomM.zip' $O/uptodate/server.log && ! test -e '$O/uptodate/home/romm' && ! grep -q 'app exit' $O/uptodate/app.log"
ROMM_UPDATE_URL=$G/bad/releases/latest $RUN badupdate "SUAAAM" token
check badupdate "damaged download (MD5) not installed" "grep -q 'GITHUB /gh/bad/download/RomM.zip.md5' $O/badupdate/server.log && ! test -e '$O/badupdate/home/romm' && ! test -e '$O/badupdate/home/update.zip' && ! grep -q 'app exit' $O/badupdate/app.log"

echo "$FAILS failed"
[ $FAILS -eq 0 ]
