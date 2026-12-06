#ifndef ROMM_CFG_H__
#define ROMM_CFG_H__

#include <stdbool.h>

#define CFG_STR 512

// When the saves are synced with RomM (romm.cfg: save_sync=0/1/2; 1 was "on")
enum { SYNC_OFF = 0, SYNC_START = 1, SYNC_MANUAL = 2 };

// romm.cfg in the app's folder: key=value lines, written back on change.
typedef struct {
    char url[CFG_STR];       // https://romm.example.lan (no trailing slash)
    char token[CFG_STR];     // client API token (pairing code exchanged)
    char user[CFG_STR];      // or username + password (HTTP Basic)
    char pass[CFG_STR];
    char roms_root[CFG_STR]; // /mnt/SDCARD/Roms
    bool insecure;           // skip TLS certificate check (self-signed)
    bool save_covers;        // copy the cover to Roms/<SYS>/Imgs
    bool rotate180;          // turn the picture in software
    bool hide_platforms;     // platforms without games on the Miyoo left out of the list
    int sync_saves;          // SYNC_OFF (default), SYNC_START: when the app opens and by hand, SYNC_MANUAL: by hand only
    char device_id[128];     // this console in RomM's devices
    char device_ident[64];   // our own id of the console, sent at pairing
} Config;

extern Config g_cfg;
extern char g_home[CFG_STR]; // app folder: config, cache, CA bundle

void cfg_load(void);
bool cfg_save(void);
bool cfg_hasLogin(void);
void cfg_normalizeUrl(char *url);

// platforms.cfg: "<romm platform slug>=<Roms folder>" chosen by the user
const char *cfg_mapGet(const char *slug);
void cfg_mapSet(const char *slug, const char *folder);

#endif
