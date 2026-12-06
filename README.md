# RomM for Miyoo

A [RomM](https://github.com/rommapp/romm) client for the Miyoo Mini Plus
running (Red)Onion: browse and search your RomM library with covers,
download games into `Roms/`, receive games sent from RomM's web page, and
sync the in-game saves with RomM (`/api/sync/negotiate`).

User guide: [pkg/App/RomM/README.md](pkg/App/RomM/README.md).
Later ideas: [docs/TODO.md](docs/TODO.md).

## Build

Needs Docker, git, make and zip.

```sh
make            # ARM build in the Miyoo toolchain, then dist/RomM and dist/RomM.zip
make test       # host build, scripted UI runs against a mock RomM
./build.sh      # all of it with checks: tools, tests, ARM build, package
```

`build.sh` stops at the first failing step and says why (exit codes: 1 tools
or use, 2 Onion files, 3 tests, 4 ARM build/package, 5 incomplete result).
`--skip-tests` leaves out the tests, `--clean` starts from scratch,
`BUILD=<folder>` builds elsewhere.

Copy `dist/RomM/App` and `dist/RomM/Icons` onto the SD card (or unzip
`dist/RomM.zip` there). The app shows up in Apps as RomM.

## Onion

The app runs on Onion and uses parts of it. They are not copied into this
repo: `make` fetches them from the Onion repository at a fixed commit, as a
shallow sparse checkout of only these files (about 3 MB, into `.onion/`):

| From Onion | For |
|---|---|
| `include/cjson/` | JSON parser |
| `src/common/utils/IMG_Save.h`, `neon_pixel.h`, `include/png/`, `lib/libpng.so` | box art saved as PNG |
| `static/build/.tmp_update/lib/libcurl.so.4` | linking (curl 8 with OpenSSL 3) |
| `third-party/redamp/third_party/stb_image.h` | cover decoding |
| `static/packages/App/RedAmp/App/RedAmp/cacert.pem` | HTTPS certificates, shipped in the package |

```sh
make ONION_REF=<commit>        # another Onion commit
make ONION_DIR=../Onion        # a local Onion checkout instead of fetching
make ONION_REPO=<url>          # another Onion repository
```

On the console the app uses Onion's libcurl, OpenSSL and libpng
(`/mnt/SDCARD/.tmp_update/lib`), the firmware's SDL, the fonts in
`/mnt/SDCARD/miyoo/app/` and `unzip`.

`include/curl/` holds the headers of curl 8.1.0 (Onion ships the library,
not its headers), under curl's license (`include/curl/COPYING`).

## Layout

```
src/        the app (C, SDL 1.2)
include/    curl headers
pkg/        the package: App/RomM (launcher, config, icon, guide), Icons/
tests/      mock RomM server, scripted runs, checks (make test)
docs/       RomM's API description (5.4.1), TODO
```

## Tests

`make test` builds the app for the PC in Docker, starts `tests/mock_server.py`
(the RomM endpoints the app uses) and plays button sequences
(`ROMM_KEYS`, see `scripted_key()` in `src/main.c`). Every step is saved as a
screenshot in `build/tests/<run>/shots/`, and `tests/run_all.sh` checks the
results: downloads, multi-file games, search, device pairing, games sent from
RomM, save sync (upload, download into the right core folder, conflicts,
off by default), uploading games RomM lacks,
and error handling.
