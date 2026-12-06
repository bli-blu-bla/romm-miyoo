#ifndef ROMM_NET_H__
#define ROMM_NET_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *data; // NUL-terminated
    size_t len;
} Buf;

// Return: true and progress continues; false cancels the transfer.
typedef bool (*net_progress_cb)(void *ud, int64_t now, int64_t total);

void net_init(void);
void net_quit(void);
void buf_free(Buf *b);

// Escapes a query/path value; free() the result.
char *net_escape(const char *s);

// path: "/api/..." on the configured server, or a full http(s):// URL
// (then without the login, which a cover on another host must not get).
// Returns the HTTP status, or 0 on a network error (err says why).
long net_get(const char *path, Buf *out, char *err, size_t errlen);
long net_postJson(const char *path, const char *json, bool auth, Buf *out, char *err, size_t errlen);
// POST, PUT, ... with a JSON body ("" for none), with the login
long net_sendJson(const char *method, const char *path, const char *json, Buf *out, char *err, size_t errlen);
// The same with extra "Name: value" headers (NULL-terminated) and a time limit
long net_sendJsonH(const char *method, const char *path, const char *json, const char *const *headers,
                   long timeout, Buf *out, char *err, size_t errlen);
// PUT raw bytes; cb gets the bytes of this request sent so far (false cancels)
long net_putBytes(const char *path, const void *data, size_t len, const char *const *headers,
                  net_progress_cb cb, void *ud, Buf *out, char *err, size_t errlen);
// Streams to dest + ".part", renamed to dest when complete.
long net_download(const char *path, const char *dest, size_t max_bytes,
                  net_progress_cb cb, void *ud, char *err, size_t errlen);

// Many GETs to RomM at once: at most `parallel` in flight, over connections
// kept open between them and for the next call (one TCP and TLS setup per
// connection, not per request). Main thread only. cb (may be NULL) gets the
// requests done and their number after each one; false stops: the ones not
// done then have code 0.
typedef struct {
    char path[600]; // in: as for net_get
    Buf out;        // the answer: buf_free() it
    long code;      // the HTTP status, 0 on a network error (err says why)
    char err[256];
} NetGet;
void net_getMany(NetGet *reqs, int n, int parallel, net_progress_cb cb, void *ud);

// A connection kept for many requests (one thread at a time): the cover
// downloads reuse it instead of a new TCP and TLS setup each time.
typedef struct NetConn NetConn;
NetConn *net_connNew(void);
void net_connFree(NetConn *n);
long net_downloadOn(NetConn *conn, const char *path, const char *dest, size_t max_bytes,
                    net_progress_cb cb, void *ud, char *err, size_t errlen);

// POST multipart/form-data with one file under `field`, sent as `filename`
long net_upload(const char *path, const char *field, const char *file, const char *filename,
                Buf *out, char *err, size_t errlen);

#endif
