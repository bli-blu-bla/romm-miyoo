#!/bin/sh
# RomM client: browse a RomM server and download games into Roms/.
progdir=$(cd -- "$(dirname "$0")" >/dev/null 2>&1; pwd -P)
cd "$progdir" || exit 1
[ -f log.txt ] && mv -f log.txt log.prev.txt
# libcurl, OpenSSL and zlib of RedOnion
export LD_LIBRARY_PATH="/mnt/SDCARD/.tmp_update/lib:$LD_LIBRARY_PATH"
export ROMM_HOME="$progdir"
echo "===== RomM $(date)" > log.txt
./romm >> log.txt 2>&1
# 3: the app updated itself; the new launch.sh starts the new version
[ $? -eq 3 ] && exec sh "$progdir/launch.sh"
