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

## Versions, releases and updates

The version is the last git tag (`v1.2.0` gives `1.2.0`; commits after it
`1.2.0-3-gabc1234`; no tag yet `0.0.0-dev-<commit>`), see `make version`.

GitHub Actions (`.github/workflows/build.yml`) runs `./build.sh` (tests, ARM
build, package) on every push to `main` and every pull request and keeps
`RomM.zip` as the run's artifact. A pushed tag `v*` also publishes a release
with `RomM.zip` and `RomM.zip.md5`:

```sh
git tag -a v1.2.0 -m "RomM 1.2.0"
git push origin v1.2.0      # v1.2.0-rc1 and the like: a pre-release
```

On the console, Settings > Update app asks GitHub for the latest release
(`/repos/<UPDATE_REPO>/releases/latest`, pre-releases left out) and installs
it when it is newer: `RomM.zip` is downloaded into the app's folder, checked
(size, MD5), unpacked with `unzip` and its files moved over the old ones
(rename: the running program and `launch.sh` keep their old files), the
program last. The app then exits with code 3 and `launch.sh` starts the new
one. `UPDATE_REPO` is the GitHub repository built in Actions, otherwise the
`origin` remote, otherwise `bli-blu-bla/romm-miyoo`
(`make UPDATE_REPO=owner/name` for another). The RomM login is never sent
to GitHub.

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
.github/    build, test and release on GitHub Actions
docs/       RomM's API description (5.4.1), TODO
```

## Tests

`make test` builds the app for the PC in Docker, starts `tests/mock_server.py`
(the RomM endpoints the app uses) and plays button sequences
(`ROMM_KEYS`, see `scripted_key()` in `src/main.c`). Every step is saved as a
screenshot in `build/tests/<run>/shots/`, and `tests/run_all.sh` checks the
results: downloads, covers (the small one first, fetched ahead over one kept
connection), multi-file games, search, device pairing, games sent from
RomM, save sync (upload, download into the right core folder, conflicts,
off by default), uploading games RomM lacks (RomM's list of a platform kept,
only changes asked for again), the app's update from a mock
GitHub release (installed, up to date, damaged download), and error handling.
