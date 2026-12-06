#!/bin/sh
# One scripted run of the host build against the mock RomM.
#   run.sh <name> <keys> <setup> [1: the mock has games sent to the device]
# keys: see scripted_key() in src/main.c. setup: the romm.cfg to start with.
# Output in /out/<name>: shots/ (PNG per step), app.log, server.log, Roms/, home/
set -e
NAME=$1 KEYS=$2 SETUP=$3 QUEUE=${4:-0}
OUT=/out/$NAME
rm -rf "$OUT"; mkdir -p "$OUT/shots" "$OUT/home"
for d in GBA SFC PS GB FC; do mkdir -p "$OUT/Roms/$d"; done
SAVES=0; [ "$SETUP" = saves ] && SAVES=1
MOCK_SAVES=$SAVES MOCK_QUEUE=$QUEUE python3 -I /ws/tests/mock_server.py 2>"$OUT/server.log" &
MOCK=$!
sleep 1
U=http://127.0.0.1:8080
case "$SETUP" in
  none)  printf 'roms_root=%s\n' "$OUT/Roms" ;;
  url)   printf 'url=%s\nroms_root=%s\n' $U "$OUT/Roms" ;;
  token) printf 'url=%s\ntoken=tok-123\nroms_root=%s\n' $U "$OUT/Roms" ;;
  user)  printf 'url=127.0.0.1:8080/\nuser=senku\npass=secret\nroms_root=%s\n' "$OUT/Roms" ;;
  bad)   printf 'url=%s\ntoken=wrong\nroms_root=%s\n' $U "$OUT/Roms" ;;
  down)  printf 'url=http://127.0.0.1:9\ntoken=x\nroms_root=%s\n' "$OUT/Roms" ;;
  saves) # games with saves, as Onion keeps them; RomM has some too
         G="$OUT/Roms/GBA" S="$OUT/Saves/CurrentProfile/saves/gpSP"
         mkdir -p "$S" "$OUT/Saves/CurrentProfile/states/Snes9x" "$OUT/Emu/SFC" "$OUT/RetroArch/.retroarch/cores"
         for g in "Fusion (USA)" "Minish Adventure (Europe)" "Advance Wars (USA)" "Homebrew"; do echo rom > "$G/$g.gba"; done
         echo rom > "$OUT/Roms/SFC/Super Metroid (Japan, USA).sfc"
         printf fusion-local > "$S/Fusion (USA).srm"
         printf minish-local > "$S/Minish Adventure (Europe).srm"
         printf aw-same > "$S/Advance Wars (USA).srm"
         printf hb > "$S/Homebrew.srm"
         # named otherwise than in RomM: found by its MD5
         mkdir -p "$OUT/Saves/CurrentProfile/saves/Snes9x"
         printf chrono > "$OUT/Roms/SFC/chrono_trigger.sfc"
         printf chrono-local > "$OUT/Saves/CurrentProfile/saves/Snes9x/chrono_trigger.srm"
         echo state > "$OUT/Saves/CurrentProfile/states/Snes9x/Super Metroid (Japan, USA).state.auto"
         printf 'cd /mnt/SDCARD/RetroArch\n./retroarch -v -L .retroarch/cores/snes9x_libretro.so "$1"\n' > "$OUT/Emu/SFC/launch.sh"
         printf 'display_name = "SNES"\ncorename = "Snes9x"\n' > "$OUT/RetroArch/.retroarch/cores/snes9x_libretro.info"
         # left from another server: its ids are other games here
         printf 'server\thttp://old.example\n3\tGBA\tFusion (USA).gba\n' > "$OUT/home/games.cfg"
         printf 'url=%s\ntoken=tok-123\ndevice_id=dev-42\nroms_root=%s\n' $U "$OUT/Roms"
         [ -n "${SAVE_SYNC-1}" ] && echo "save_sync=${SAVE_SYNC-1}" ;; # SAVE_SYNC="": the default
  upload) # games RomM lacks, one it has, one it has under another name, a folder
         G="$OUT/Roms/GBA"
         echo rom > "$G/Fusion (USA).gba"
         printf minish > "$G/minish_renamed.gba"
         head -c 5000000 /dev/urandom > "$G/My Hack.gba"
         printf poke > "$G/$(printf 'Pok\303\251mon') Hack.gba"
         mkdir -p "$G/Multi Game" "$G/Imgs" && echo x > "$G/Multi Game/a.bin"
         printf 'url=%s\ntoken=tok-123\nroms_root=%s\n' $U "$OUT/Roms" ;;
  n64)   # games in a folder of a platform RomM has no games of
         mkdir -p "$OUT/Roms/N64" && printf n64game > "$OUT/Roms/N64/Mario Homebrew.z64"
         # its console icon, as Onion's menu has it
         mkdir -p "$OUT/Emu/N64" "$OUT/Icons/Default" && convert -size 120x130 xc:none -fill '#ff8800' -draw 'circle 60,65 60,10' "$OUT/Icons/Default/n64.png"
         printf '{"label":"N64","icon":"../../Icons/Default/n64.png","rompath":"../../Roms/N64"}' > "$OUT/Emu/N64/config.json"
         # a console not active in Onion: its config only in the Package Manager
         P="$OUT/App/PackageManager/data/Emu/Sony - PlayStation (PCSX ReARMed)/Emu/PS"
         mkdir -p "$P" && convert -size 120x130 xc:none -fill '#3388ff' -draw 'rectangle 20,20 100,110' "$OUT/Icons/Default/ps.png"
         printf '{"label":"PS1","icon":"../../Icons/Default/ps.png","rompath":"../../Roms/PS"}' > "$P/config.json"
         printf 'url=%s\ntoken=tok-123\nroms_root=%s\n' $U "$OUT/Roms" ;;
  newplat) # games in a folder RomM has no platform for: created there, then uploaded
         mkdir -p "$OUT/Roms/ATARI" "$OUT/Emu/ATARI" && printf pitfall > "$OUT/Roms/ATARI/Pitfall Homebrew.a26"
         printf '{"label":"Atari 2600","icon":"../../Icons/Default/atari.png","rompath":"../../Roms/ATARI"}' > "$OUT/Emu/ATARI/config.json"
         printf 'url=%s\ntoken=tok-123\nroms_root=%s\nhide_platforms=1\n' $U "$OUT/Roms" ;;
  hide)  # platforms without games on the Miyoo left out
         echo rom > "$OUT/Roms/GBA/Fusion (USA).gba"
         printf 'url=%s\ntoken=tok-123\nroms_root=%s\nhide_platforms=1\n' $U "$OUT/Roms" ;;
  upkept) # RomM's games of the platform kept by the upload run: only changes asked for
         cp -r /out/upload/Roms/GBA "$OUT/Roms/" && mkdir -p "$OUT/home/cache"
         cp /out/upload/home/cache/names-1.txt "$OUT/home/cache/"
         printf 'url=%s\ntoken=tok-123\nroms_root=%s\n' $U "$OUT/Roms" ;;
  cached) # the answers kept by the device run: RomM not asked again
         cp /out/device/home/cache.json "$OUT/home/"
         sed "s#^roms_root=.*#roms_root=$OUT/Roms#" /out/device/home/romm.cfg ;;
  pre)   touch "$OUT/Roms/SFC/Super Metroid (Japan, USA).sfc"
         printf 'url=%s\nroms_root=%s\n' $U "$OUT/Roms" ;;
esac > "$OUT/home/romm.cfg"
SDL_VIDEODRIVER=dummy ROMM_HOME="$OUT/home" ROMM_KEYS="$KEYS" ROMM_SHOTS="$OUT/shots" \
  timeout 300 /tmp/romm-host > "$OUT/app.log" 2>&1 || echo "app exit $?" >> "$OUT/app.log"
kill $MOCK 2>/dev/null || true
for f in "$OUT"/shots/*.bmp; do [ -e "$f" ] && convert "$f" "${f%.bmp}.png" && rm "$f"; done
true
