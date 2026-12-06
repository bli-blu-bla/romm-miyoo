#ifndef ROMM_SRVLIST_H__
#define ROMM_SRVLIST_H__

#include <stdbool.h>
#include <stddef.h>

// The games RomM has for a platform (id and file name), kept on the SD card
// (cache/names-<platform>.txt) so that opening the "only on the Miyoo" list
// does not load the whole library each time: only what changed since
// (RomM's updated_after), plus a count of the platform's games that tells
// when games were removed (then everything is loaded again).

typedef struct {
    int id;
    char *fs_name;        // file or folder name in RomM
    char *fs_name_no_ext;
} SrvRom;

typedef struct {
    SrvRom *r;
    int n, cap;
    char since[64]; // the newest updated_at seen
} SrvList;

// Called after each page: games loaded so far, of how many (0: not known yet)
typedef void (*srvlist_progress)(void *ud, int done, int total, bool full);

// false: RomM could not be asked (err says why, code the HTTP status)
bool srvlist_load(int platform_id, SrvList *out, srvlist_progress cb, void *ud, long *code, char *err,
                  size_t errlen);
bool srvlist_hasId(const SrvList *l, int id);
void srvlist_free(SrvList *l);

#endif
