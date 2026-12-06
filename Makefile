# RomM client for (Red)Onion on the Miyoo Mini Plus.
#
#   make            ARM build in the Miyoo toolchain (Docker), then the package
#   make miyoo      the ARM binary only (build/romm)
#   make package    dist/RomM/ to copy onto the SD card, and dist/RomM.zip
#   make test       host build and scripted UI runs against a mock RomM (Docker)
#   make onion      fetch the Onion files the build uses into .onion/
#   make clean
#   make version    the version and update repository a build gets
#
# The version comes from the last git tag (v1.2.0 -> 1.2.0, see `git describe`);
# the app updates itself from the releases of UPDATE_REPO on GitHub.
# A tag v* pushed to GitHub builds and publishes a release
# (.github/workflows/build.yml).
#
# Parts of Onion are used, not copied: fetched at a fixed commit
# (ONION_REF) as a shallow, sparse checkout of only the files below.
# ONION_DIR=../Onion builds against a local Onion checkout instead.

ONION_REPO ?= https://github.com/Amiga500/Onion.git
ONION_REF  ?= aa077a4365860ef4ebe10958e9e5ed857452119d
ONION_DIR  ?= .onion
TOOLCHAIN  ?= aemiii91/miyoomini-toolchain:latest

ONION_FILES := \
	/include/cjson/ \
	/include/png/ \
	/lib/libpng.so \
	/src/common/utils/IMG_Save.h \
	/src/common/utils/neon_pixel.h \
	/static/build/.tmp_update/lib/libcurl.so.4 \
	/third-party/redamp/third_party/stb_image.h \
	/static/packages/App/RedAmp/App/RedAmp/cacert.pem

# git describe: "1.2.0" on a tag, "1.2.0-3-gabc1234" after it; no tag yet: 0.0.0-dev-<commit>
VERSION ?= $(shell git describe --tags --match 'v[0-9]*' --dirty 2>/dev/null | sed 's/^v//' | grep . || \
	echo "0.0.0-dev-$$(git rev-parse --short HEAD 2>/dev/null || echo unknown)")
# owner/name: on GitHub Actions the repository built, else the origin remote
UPDATE_REPO ?= $(or $(GITHUB_REPOSITORY),$(shell git remote get-url origin 2>/dev/null | \
	sed -nE 's,.*github\.com[:/]([^/]+/[^/]+)$$,\1,p' | sed 's/\.git$$//'),bli-blu-bla/romm-miyoo)

BUILD ?= build
DIST  := dist/RomM
SRC   := $(wildcard src/*.c) $(ONION_DIR)/include/cjson/cJSON.c

CFLAGS_COMMON := -std=gnu11 -Wall -Wno-format-truncation \
	-Isrc -Iinclude -I$(ONION_DIR)/include -I$(ONION_DIR)/src/common \
	-I$(ONION_DIR)/third-party/redamp/third_party \
	-DROMM_VERSION='"$(VERSION)"' -DROMM_UPDATE_REPO='"$(UPDATE_REPO)"'

ARM_FLAGS := -marm -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -march=armv7ve
# libcurl 8 with OpenSSL 3, part of Onion (.tmp_update/lib): linked as the
# file; its own libraries (ssl, crypto, z) are found on the console.
ARM_LIBS := -lSDL -lSDL_ttf -lpthread -lm \
	$(ONION_DIR)/static/build/.tmp_update/lib/libcurl.so.4 \
	-L$(ONION_DIR)/lib -lpng -Wl,--unresolved-symbols=ignore-in-shared-libs

.PHONY: all miyoo arm package test onion version clean distclean FORCE

all: package

# --- Onion ---------------------------------------------------------------

onion: $(ONION_DIR)/include/cjson/cJSON.c

$(ONION_DIR)/include/cjson/cJSON.c:
ifeq ($(ONION_DIR),.onion)
	rm -rf .onion
	git init -q .onion
	git -C .onion remote add origin $(ONION_REPO)
	git -C .onion sparse-checkout set --no-cone $(ONION_FILES)
	git -C .onion fetch -q --depth 1 --filter=blob:none origin $(ONION_REF)
	git -C .onion checkout -q FETCH_HEAD
else
	@echo "No Onion files in $(ONION_DIR)" >&2; exit 1
endif

# --- ARM -----------------------------------------------------------------

# In the toolchain container, as the calling user
miyoo: onion
	docker run --rm -u $$(id -u):$$(id -g) -v "$(CURDIR)":/ws -w /ws $(TOOLCHAIN) \
		make arm ONION_DIR=$(ONION_DIR) BUILD=$(BUILD) VERSION='$(VERSION)' UPDATE_REPO='$(UPDATE_REPO)' \
		CC=/opt/miyoomini-toolchain/usr/bin/arm-linux-gnueabihf-gcc \
		STRIP=/opt/miyoomini-toolchain/usr/bin/arm-linux-gnueabihf-strip

arm: $(BUILD)/romm

# rebuilt when the version or the update repository changes
$(BUILD)/version.txt: FORCE
	@mkdir -p $(BUILD)
	@echo '$(VERSION) $(UPDATE_REPO)' | cmp -s - $@ || echo '$(VERSION) $(UPDATE_REPO)' > $@

$(BUILD)/romm: $(SRC) $(wildcard src/*.h) $(BUILD)/version.txt | onion
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_COMMON) $(ARM_FLAGS) -O2 -DPLATFORM_MIYOOMINI $(SRC) -o $@ $(ARM_LIBS)
	$(STRIP) $@

package: miyoo
	rm -rf dist
	mkdir -p $(DIST)
	cp -a pkg/. $(DIST)/
	cp $(BUILD)/romm $(DIST)/App/RomM/romm
	cp $(ONION_DIR)/static/packages/App/RedAmp/App/RedAmp/cacert.pem $(DIST)/App/RomM/
	cd dist && rm -f RomM.zip && cd RomM && zip -qr ../RomM.zip App Icons
	cd dist && md5sum RomM.zip > RomM.zip.md5
	@echo "dist/RomM: copy App/ and Icons/ onto the SD card (or unzip dist/RomM.zip there)"

# --- tests (host build in Docker, see tests/) ------------------------------

test: onion
	docker build -q -t romm-miyoo-test tests >/dev/null
	mkdir -p $(BUILD)/tests
	docker run --rm -u $$(id -u):$$(id -g) -v "$(CURDIR)":/ws:ro -v "$(CURDIR)/$(BUILD)/tests":/out \
		romm-miyoo-test /ws/tests/run_all.sh

version:
	@echo '$(VERSION) ($(UPDATE_REPO))'

clean:
	rm -rf $(BUILD) dist

distclean: clean
	rm -rf .onion
