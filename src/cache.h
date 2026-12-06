#ifndef ROMM_CACHE_H__
#define ROMM_CACHE_H__

#include <stdbool.h>

// Answers of RomM kept between starts in cache.json in the app's folder, so
// that not every start asks the server again. Bound to the server address
// and the user: for another one the cache is empty.

#define CACHE_DAY (24 * 60 * 60)
#define CACHE_FOREVER (-1)

// The text kept under `key`, if not older than max_age seconds
// (CACHE_FOREVER: any age); free() it. NULL: none, or too old.
char *cache_get(const char *key, int max_age);
// Keeps `value` under `key`, written to the file at once
void cache_put(const char *key, const char *value);
// Forgets one, or all (key NULL)
void cache_drop(const char *key);

#endif
