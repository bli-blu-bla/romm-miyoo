#ifndef ROMM_MD5_H__
#define ROMM_MD5_H__

#include <stdbool.h>

// The MD5 of a file as 32 hex digits (RomM's content_hash of a save)
bool md5_file(const char *path, char out[33]);

#endif
