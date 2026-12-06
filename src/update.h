#ifndef ROMM_UPDATE_H__
#define ROMM_UPDATE_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net.h"

// The app updates itself from the latest release on GitHub: its asset
// RomM.zip (the same as dist/RomM.zip) is downloaded, checked against
// RomM.zip.md5, unpacked and moved over the app's files. romm.cfg and
// the other files the app writes are not in the package and stay.

typedef struct {
    char version[64];   // "1.2.0" (the tag without "v")
    char zip_url[1024]; // RomM.zip
    char md5_url[1024]; // RomM.zip.md5, "" when the release has none
    int64_t size;
    bool newer;         // newer than the running ROMM_VERSION
} UpdateInfo;

// Asks GitHub for the latest release. false: err says why.
bool update_check(UpdateInfo *u, char *err, size_t errlen);
// Downloads and checks RomM.zip into the app's folder
bool update_download(const UpdateInfo *u, net_progress_cb cb, void *ud, char *err, size_t errlen);
// Unpacks it and puts the files in place; the app is to be started again
bool update_install(char *err, size_t errlen);

// <0, 0, >0 as version a is older, the same, newer than b ("v1.2.3-4-gabc")
int update_cmpVersion(const char *a, const char *b);

#endif
