#ifndef ROMM_SAVES_H__
#define ROMM_SAVES_H__

#include <stdbool.h>

// Save sync with RomM (POST /api/sync/negotiate): RetroArch's in-game
// saves (.srm in Saves/CurrentProfile/saves/<core>/) of the games on the
// SD card, in RomM's "autosave" slot.

typedef struct {
    int id;           // RomM platform
    const char *folder; // its Roms folder ("" none)
} SyncPlatform;

typedef enum { CONFLICT_SKIP, CONFLICT_DEVICE, CONFLICT_SERVER } ConflictChoice;

typedef struct {
    void (*status)(void *ud, const char *text);
    // Both sides changed: which one wins
    ConflictChoice (*conflict)(void *ud, const char *game, const char *detail);
    void *ud;
} SyncUi;

typedef struct {
    bool ok;          // the server was asked
    int saves;        // saves of known games on the device
    int unmatched;    // saves whose game RomM does not have
    int uploaded, downloaded, removed, conflicts, skipped, failed;
    char error[300];  // why !ok, or the first failure
    char backup[300]; // where replaced saves were kept
} SyncResult;

// A game put on the SD card by the app: Roms/<folder>/<entry> is RomM's
// rom_id (games.cfg in the app's folder).
void saves_remember(int rom_id, const char *folder, const char *entry);
// The rom_id remembered for Roms/<folder>/<entry> (this server's), 0 none
int saves_knownId(const char *folder, const char *entry);

// Not a game in a Roms folder: lists, pictures, Onion's caches, ...
bool saves_notGame(const char *name);

// The largest game file matched by its MD5
#define SAVES_MAX_HASH (64LL * 1024 * 1024)
// RomM's rom with the MD5 of this file on that platform, 0 none
int saves_findByHash(int platform_id, const char *path);

void saves_sync(const SyncPlatform *plats, int n, const SyncUi *ui, SyncResult *r);

#endif
