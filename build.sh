#!/usr/bin/env bash
# Builds the RomM app for the Miyoo: checks the tools, fetches the Onion
# files, runs the tests, builds the ARM binary and the package, and checks
# what came out. Stops at the first step that fails.
#
#   ./build.sh                 everything
#   ./build.sh --skip-tests    without the tests
#   ./build.sh --clean         build and dist removed first
#   BUILD=build-arm ./build.sh another build folder (default: build)
#
# Exit codes: 0 done, 1 wrong use or tools missing, 2 Onion files,
# 3 tests, 4 ARM build or package, 5 the result is not complete.

set -uo pipefail

cd "$(dirname "$0")" || exit 1

BUILD=${BUILD:-build}
RUN_TESTS=1
CLEAN=0

for arg in "$@"; do
  case "$arg" in
    --skip-tests) RUN_TESTS=0 ;;
    --clean) CLEAN=1 ;;
    -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "Unknown option: $arg (see --help)" >&2; exit 1 ;;
  esac
done

if [ -t 1 ]; then RED=$'\e[31m' GREEN=$'\e[32m' BOLD=$'\e[1m' OFF=$'\e[0m'; else RED= GREEN= BOLD= OFF=; fi
LOG_DIR=$(mktemp -d "${TMPDIR:-/tmp}/romm-build.XXXXXX")
trap 'rm -rf "$LOG_DIR"' EXIT

step() { echo; echo "${BOLD}==> $*${OFF}"; }
fail() { # exit code, message
  echo "${RED}FAILED: $2${OFF}" >&2
  exit "$1"
}

# Runs a command, its output shown and kept; on failure the last lines
# again and the given exit code
run() { # exit code, name, command...
  local code=$1 name=$2 log="$LOG_DIR/$2.log"
  shift 2
  "$@" 2>&1 | tee "$log"
  local rc=${PIPESTATUS[0]}
  if [ "$rc" -ne 0 ]; then
    echo >&2
    echo "${RED}--- last lines of '$name' ---${OFF}" >&2
    tail -n 25 "$log" >&2
    fail "$code" "$name (exit code $rc)"
  fi
}

# --- 1. tools ------------------------------------------------------------
step "Checking the tools"
missing=()
for tool in docker git make zip unzip; do
  command -v "$tool" >/dev/null 2>&1 || missing+=("$tool")
done
[ ${#missing[@]} -eq 0 ] || fail 1 "missing: ${missing[*]}"
docker info >/dev/null 2>&1 || fail 1 "Docker is not running, or this user may not use it (docker group?)"

# folders written by the build: an old Docker run may have left them to root
for d in "$BUILD" dist; do
  if [ -e "$d" ] && { [ ! -w "$d" ] || [ -n "$(find "$d" ! -user "$(id -u)" -print -quit 2>/dev/null)" ]; }; then
    fail 1 "'$d' belongs to another user (an old Docker run as root?). Remove it with: sudo rm -rf $d   (or use BUILD=<other folder>)"
  fi
done
echo "ok (build folder: $BUILD)"

if [ "$CLEAN" -eq 1 ]; then
  step "Removing $BUILD and dist"
  run 1 clean make clean BUILD="$BUILD"
fi

# --- 2. Onion files --------------------------------------------------------
step "Onion files"
run 2 onion make onion
[ -f .onion/include/cjson/cJSON.c ] || [ -n "${ONION_DIR:-}" ] || fail 2 "Onion files not there after fetching"

# --- 3. tests --------------------------------------------------------------
if [ "$RUN_TESTS" -eq 1 ]; then
  step "Tests (host build against the mock RomM)"
  run 3 test make test BUILD="$BUILD"
  grep -q '^0 failed$' "$LOG_DIR/test.log" || fail 3 "the tests did not report '0 failed'"
  grep '^FAIL' "$LOG_DIR/test.log" >/dev/null && fail 3 "some tests failed"
else
  step "Tests skipped (--skip-tests)"
fi

# --- 4. ARM build and package ----------------------------------------------
step "ARM build and package"
rm -f "$BUILD/romm" # built again, not an old one taken
run 4 package make package BUILD="$BUILD"

# --- 5. the result ---------------------------------------------------------
step "Checking the result"
for f in "$BUILD/romm" dist/RomM/App/RomM/romm dist/RomM/App/RomM/launch.sh \
         dist/RomM/App/RomM/config.json dist/RomM/App/RomM/cacert.pem dist/RomM.zip dist/RomM.zip.md5; do
  [ -s "$f" ] || fail 5 "$f is missing or empty"
done
if command -v file >/dev/null 2>&1; then
  file -b dist/RomM/App/RomM/romm | grep -q 'ELF 32-bit.*ARM' ||
    fail 5 "dist/RomM/App/RomM/romm is not an ARM binary: $(file -b dist/RomM/App/RomM/romm)"
fi
unzip -tq dist/RomM.zip >/dev/null || fail 5 "dist/RomM.zip is damaged"
unzip -l dist/RomM.zip | grep -q 'App/RomM/romm$' || fail 5 "dist/RomM.zip lacks App/RomM/romm"
(cd dist && md5sum -c --quiet RomM.zip.md5) || fail 5 "dist/RomM.zip.md5 does not match"
version=$(make -s version)

size=$(du -h dist/RomM.zip | cut -f1)
echo
echo "${GREEN}${BOLD}Done.${OFF} RomM $version, dist/RomM.zip ($size): unzip it onto the SD card, or copy dist/RomM/App and dist/RomM/Icons there."
