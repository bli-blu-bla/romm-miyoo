#include "net.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "version.h"

#define USER_AGENT "RedOnion-RomM/" ROMM_VERSION
// 2026-01-01: a device clock before it is certainly wrong
#define CLOCK_SANE ((time_t)1767225600)
#define MAX_JSON (16 * 1024 * 1024)

void net_init(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }
// net_getMany's: its connections stay open from one call to the next
static CURLM *g_multi = NULL;

void net_quit(void)
{
    if (g_multi)
        curl_multi_cleanup(g_multi);
    g_multi = NULL;
    curl_global_cleanup();
}

void buf_free(Buf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
}

char *net_escape(const char *s)
{
    char *e = curl_easy_escape(NULL, s, 0);
    char *out = strdup(e ? e : "");
    curl_free(e);
    return out;
}

static size_t to_buf(char *ptr, size_t sz, size_t n, void *ud)
{
    Buf *b = ud;
    size_t add = sz * n;
    if (b->len + add > MAX_JSON)
        return 0;
    char *p = realloc(b->data, b->len + add + 1);
    if (!p)
        return 0;
    memcpy(p + b->len, ptr, add);
    b->data = p;
    b->len += add;
    b->data[b->len] = '\0';
    return add;
}

static bool is_full_url(const char *path)
{
    return !strncmp(path, "http://", 7) || !strncmp(path, "https://", 8);
}

// Characters curl refuses in a URL, percent-encoded: RomM's cover paths
// end in ?ts=<updated_at>, a date with a space ("2026-12-05 15:51:00").
// curl fails on it ("URL using bad/illegal format"), a browser encodes it.
static void encode_url(char *url, size_t size)
{
    char out[2048];
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)url; *p && o + 4 < sizeof(out); p++) {
        if (*p <= 0x20 || *p >= 0x7f || *p == '"' || *p == '<' || *p == '>' || *p == '\\' ||
            *p == '^' || *p == '`' || *p == '{' || *p == '|' || *p == '}') {
            snprintf(out + o, sizeof(out) - o, "%%%02X", *p);
            o += 3;
        }
        else
            out[o++] = (char)*p;
    }
    out[o] = '\0';
    snprintf(url, size, "%s", out);
}

// reuse: a handle kept between requests (its connections stay open, the
// TLS session and the CA bundle are not set up again), NULL: a new one
static CURL *easy_on(CURL *reuse, const char *path, struct curl_slist **headers, char *url, size_t urlsize)
{
    CURL *c = reuse;
    if (c)
        curl_easy_reset(c);
    else if (!(c = curl_easy_init()))
        return NULL;
    bool own = !is_full_url(path);
    if (own)
        snprintf(url, urlsize, "%s%s", g_cfg.url, path);
    else
        snprintf(url, urlsize, "%s", path);
    encode_url(url, urlsize);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");

    char ca[CFG_STR + 32];
    snprintf(ca, sizeof(ca), "%s/cacert.pem", g_home);
    if (access(ca, R_OK) == 0)
        curl_easy_setopt(c, CURLOPT_CAINFO, ca);
    if (own && g_cfg.insecure) {
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    if (own) {
        // only to RomM: a file on GitHub and the like answers JSON otherwise
        *headers = curl_slist_append(*headers, "Accept: application/json");
        if (g_cfg.token[0]) {
            char h[CFG_STR + 32];
            snprintf(h, sizeof(h), "Authorization: Bearer %s", g_cfg.token);
            *headers = curl_slist_append(*headers, h);
        }
        else if (g_cfg.user[0]) {
            curl_easy_setopt(c, CURLOPT_HTTPAUTH, (long)CURLAUTH_BASIC);
            curl_easy_setopt(c, CURLOPT_USERNAME, g_cfg.user);
            curl_easy_setopt(c, CURLOPT_PASSWORD, g_cfg.pass);
        }
    }
    return c;
}

static CURL *easy(const char *path, struct curl_slist **headers, char *url, size_t urlsize)
{
    return easy_on(NULL, path, headers, url, urlsize);
}

static long finish_on(CURL *c, bool keep, CURLcode rc, struct curl_slist *h, char *err, size_t errlen)
{
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    if (rc != CURLE_OK && code < 400 && err)
        snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    if (rc == CURLE_PEER_FAILED_VERIFICATION && err) {
        // A Miyoo Mini has no battery clock: after a power loss it starts
        // in the past and every HTTPS certificate is "not yet valid".
        time_t now = time(NULL);
        if (now < CLOCK_SANE) {
            char d[16];
            strftime(d, sizeof(d), "%Y-%m-%d", localtime(&now));
            snprintf(err, errlen, "Device date is wrong (%s): certificates fail. Set it in Onion: Tweaks > System > Date and time.", d);
        }
        fprintf(stderr, "TLS verification failed (%s), device time %ld\n", curl_easy_strerror(rc), (long)now);
    }
    if (code >= 400 && err) {
        if (code == 401 || code == 403)
            snprintf(err, errlen, "Login refused (HTTP %ld)", code);
        else
            snprintf(err, errlen, "Server error (HTTP %ld)", code);
    }
    curl_slist_free_all(h);
    if (!keep)
        curl_easy_cleanup(c);
    return code;
}

static long finish(CURL *c, CURLcode rc, struct curl_slist *h, char *err, size_t errlen)
{
    return finish_on(c, false, rc, h, err, errlen);
}

struct NetConn {
    CURL *c;
};

NetConn *net_connNew(void)
{
    NetConn *n = calloc(1, sizeof(*n));
    if (n && !(n->c = curl_easy_init())) {
        free(n);
        n = NULL;
    }
    return n;
}

void net_connFree(NetConn *n)
{
    if (n) {
        curl_easy_cleanup(n->c);
        free(n);
    }
}

long net_get(const char *path, Buf *out, char *err, size_t errlen)
{
    struct curl_slist *h = NULL;
    char url[2048];
    memset(out, 0, sizeof(*out));
    CURL *c = easy(path, &h, url, sizeof(url));
    if (!c)
        return 0;
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 45L);
    CURLcode rc = curl_easy_perform(c);
    return finish(c, rc, h, err, errlen);
}

// One easy handle per request in flight, reused for the next one: the
// multi handle keeps the connections, so they stay open between requests.
typedef struct {
    CURL *c;
    struct curl_slist *h;
    int req; // index in reqs, -1 idle
} Lane;

static bool lane_start(CURLM *m, Lane *l, NetGet *r, int idx)
{
    char url[2048];
    l->h = NULL;
    if (!easy_on(l->c, r->path, &l->h, url, sizeof(url)))
        return false;
    curl_easy_setopt(l->c, CURLOPT_HTTPHEADER, l->h);
    curl_easy_setopt(l->c, CURLOPT_WRITEFUNCTION, to_buf);
    curl_easy_setopt(l->c, CURLOPT_WRITEDATA, &r->out);
    curl_easy_setopt(l->c, CURLOPT_TIMEOUT, 45L);
    curl_easy_setopt(l->c, CURLOPT_PRIVATE, (char *)l);
    if (curl_multi_add_handle(m, l->c) != CURLM_OK) {
        curl_slist_free_all(l->h);
        l->h = NULL;
        return false;
    }
    l->req = idx;
    return true;
}

void net_getMany(NetGet *reqs, int n, int parallel, net_progress_cb cb, void *ud)
{
    for (int i = 0; i < n; i++) {
        memset(&reqs[i].out, 0, sizeof(reqs[i].out));
        reqs[i].code = 0;
        reqs[i].err[0] = '\0';
    }
    if (n <= 0)
        return;
    if (parallel < 1)
        parallel = 1;
    if (parallel > n)
        parallel = n;
    if (!g_multi)
        g_multi = curl_multi_init();
    CURLM *m = g_multi;
    Lane *lanes = calloc(parallel, sizeof(Lane));
    int nl = 0;
    for (; m && lanes && nl < parallel; nl++) {
        if (!(lanes[nl].c = curl_easy_init()))
            break;
        lanes[nl].req = -1;
    }
    if (!m || !lanes || nl == 0) { // no multi handle: one after the other
        for (int i = 0; i < n; i++) {
            reqs[i].code = net_get(reqs[i].path, &reqs[i].out, reqs[i].err, sizeof(reqs[i].err));
            if (cb && !cb(ud, i + 1, n))
                break;
        }
        goto out;
    }
    curl_multi_setopt(m, CURLMOPT_MAX_HOST_CONNECTIONS, (long)nl);

    int next = 0, done = 0, active = 0;
    bool stop = false;
    while (done < n && !stop) {
        for (int i = 0; i < nl && next < n; i++)
            if (lanes[i].req < 0) {
                if (lane_start(m, &lanes[i], &reqs[next], next))
                    active++;
                else { // left with code 0
                    snprintf(reqs[next].err, sizeof(reqs[next].err), "Out of memory");
                    done++;
                }
                next++;
            }
        if (!active)
            continue;
        int running = 0;
        if (curl_multi_perform(m, &running) != CURLM_OK)
            break;
        CURLMsg *msg;
        int left;
        while ((msg = curl_multi_info_read(m, &left))) {
            if (msg->msg != CURLMSG_DONE)
                continue;
            Lane *l = NULL;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, (char **)&l);
            CURLcode rc = msg->data.result;
            curl_multi_remove_handle(m, l->c);
            NetGet *r = &reqs[l->req];
            r->code = finish_on(l->c, true, rc, l->h, r->err, sizeof(r->err));
            l->h = NULL;
            l->req = -1;
            active--;
            done++;
            if (cb && !cb(ud, done, n))
                stop = true;
        }
        if (running && !stop)
            curl_multi_poll(m, NULL, 0, 200, NULL);
    }
    for (int i = 0; i < nl; i++)
        if (lanes[i].req >= 0) { // stopped: dropped unfinished
            curl_multi_remove_handle(m, lanes[i].c);
            curl_slist_free_all(lanes[i].h);
            buf_free(&reqs[lanes[i].req].out);
            snprintf(reqs[lanes[i].req].err, sizeof(reqs[lanes[i].req].err), "Cancelled");
        }
out:
    for (int i = 0; lanes && i < nl; i++)
        curl_easy_cleanup(lanes[i].c);
    free(lanes);
}

long net_postJson(const char *path, const char *json, bool auth, Buf *out, char *err, size_t errlen)
{
    struct curl_slist *h = NULL;
    char url[2048];
    memset(out, 0, sizeof(*out));
    char token[CFG_STR], user[CFG_STR];
    if (!auth) { // a pairing exchange is made without the old login
        memcpy(token, g_cfg.token, sizeof(token));
        memcpy(user, g_cfg.user, sizeof(user));
        g_cfg.token[0] = g_cfg.user[0] = '\0';
    }
    CURL *c = easy(path, &h, url, sizeof(url));
    if (!auth) {
        memcpy(g_cfg.token, token, sizeof(token));
        memcpy(g_cfg.user, user, sizeof(user));
    }
    if (!c)
        return 0;
    h = curl_slist_append(h, "Content-Type: application/json");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, json);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    CURLcode rc = curl_easy_perform(c);
    return finish(c, rc, h, err, errlen);
}

long net_sendJsonH(const char *method, const char *path, const char *json, const char *const *headers,
                   long timeout, Buf *out, char *err, size_t errlen)
{
    struct curl_slist *h = NULL;
    char url[2048];
    memset(out, 0, sizeof(*out));
    CURL *c = easy(path, &h, url, sizeof(url));
    if (!c)
        return 0;
    h = curl_slist_append(h, "Content-Type: application/json");
    for (int i = 0; headers && headers[i]; i++)
        h = curl_slist_append(h, headers[i]);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, json ? json : "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout);
    CURLcode rc = curl_easy_perform(c);
    return finish(c, rc, h, err, errlen);
}

long net_sendJson(const char *method, const char *path, const char *json, Buf *out, char *err, size_t errlen)
{
    return net_sendJsonH(method, path, json, NULL, 20L, out, err, errlen);
}

typedef struct {
    net_progress_cb cb;
    void *ud;
} Up;

static int up_xfer(void *ud, curl_off_t dt, curl_off_t dn, curl_off_t total, curl_off_t now)
{
    (void)dt;
    (void)dn;
    Up *u = ud;
    return u->cb && !u->cb(u->ud, (int64_t)now, (int64_t)total) ? 1 : 0;
}

long net_putBytes(const char *path, const void *data, size_t len, const char *const *headers,
                  net_progress_cb cb, void *ud, Buf *out, char *err, size_t errlen)
{
    struct curl_slist *h = NULL;
    char url[2048];
    memset(out, 0, sizeof(*out));
    CURL *c = easy(path, &h, url, sizeof(url));
    if (!c)
        return 0;
    h = curl_slist_append(h, "Content-Type: application/octet-stream");
    h = curl_slist_append(h, "Expect:"); // no waiting for "100 Continue"
    for (int i = 0; headers && headers[i]; i++)
        h = curl_slist_append(h, headers[i]);
    Up u = {.cb = cb, .ud = ud};
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, "PUT");
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, data);
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)len);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, up_xfer);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &u);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 512L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    CURLcode rc = curl_easy_perform(c);
    if (rc == CURLE_ABORTED_BY_CALLBACK && err) {
        snprintf(err, errlen, "Cancelled");
        err = NULL;
    }
    return finish(c, rc, h, err, errlen);
}

typedef struct {
    FILE *fp;
    CURL *c;
    size_t written, max;
    net_progress_cb cb;
    void *ud;
} Dl;

static size_t to_file(char *ptr, size_t sz, size_t n, void *ud)
{
    Dl *d = ud;
    size_t add = sz * n;
    long code = 0;
    curl_easy_getinfo(d->c, CURLINFO_RESPONSE_CODE, &code);
    if (code >= 400) // an error page: read and dropped, the connection stays usable
        return add;
    if (d->max && d->written + add > d->max)
        return 0;
    size_t w = fwrite(ptr, 1, add, d->fp);
    d->written += w;
    return w;
}

static int xfer(void *ud, curl_off_t total, curl_off_t now, curl_off_t ut, curl_off_t un)
{
    (void)ut;
    (void)un;
    Dl *d = ud;
    if (d->cb && !d->cb(d->ud, (int64_t)now, (int64_t)total))
        return 1; // aborts with CURLE_ABORTED_BY_CALLBACK
    return 0;
}

long net_download(const char *path, const char *dest, size_t max_bytes,
                  net_progress_cb cb, void *ud, char *err, size_t errlen)
{
    return net_downloadOn(NULL, path, dest, max_bytes, cb, ud, err, errlen);
}

long net_downloadOn(NetConn *conn, const char *path, const char *dest, size_t max_bytes,
                    net_progress_cb cb, void *ud, char *err, size_t errlen)
{
    char part[2048];
    snprintf(part, sizeof(part), "%s.part", dest);
    Dl d = {.fp = fopen(part, "wb"), .max = max_bytes, .cb = cb, .ud = ud};
    if (!d.fp) {
        if (err)
            snprintf(err, errlen, "Cannot write %s", part);
        return 0;
    }
    struct curl_slist *h = NULL;
    char url[2048];
    CURL *c = easy_on(conn ? conn->c : NULL, path, &h, url, sizeof(url));
    if (!c) {
        fclose(d.fp);
        unlink(part);
        return 0;
    }
    d.c = c;
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_file);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xfer);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &d);
    // stalled for 30 s below 512 B/s: given up (no overall time limit)
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 512L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 128L * 1024L);
    CURLcode rc = curl_easy_perform(c);
    bool flushed = fflush(d.fp) == 0;
    fsync(fileno(d.fp));
    bool closed = fclose(d.fp) == 0;
    if (rc == CURLE_ABORTED_BY_CALLBACK && err) {
        snprintf(err, errlen, "Cancelled");
        rc = CURLE_ABORTED_BY_CALLBACK;
    }
    long code = finish_on(c, conn != NULL, rc, h, rc == CURLE_ABORTED_BY_CALLBACK ? NULL : err, errlen);
    if (rc == CURLE_WRITE_ERROR && err)
        snprintf(err, errlen, "Write failed (SD card full?)");
    if (rc != CURLE_OK || code < 200 || code >= 300 || !flushed || !closed) {
        unlink(part);
        if (rc == CURLE_OK && (!flushed || !closed) && err)
            snprintf(err, errlen, "Write failed (SD card full?)");
        return rc == CURLE_OK && code >= 200 && code < 300 ? 0 : (code >= 400 ? code : 0);
    }
    if (rename(part, dest) != 0) {
        unlink(part);
        if (err)
            snprintf(err, errlen, "Cannot rename to %s", dest);
        return 0;
    }
    return code;
}

long net_upload(const char *path, const char *field, const char *file, const char *filename,
                Buf *out, char *err, size_t errlen)
{
    struct curl_slist *h = NULL;
    char url[2048];
    memset(out, 0, sizeof(*out));
    CURL *c = easy(path, &h, url, sizeof(url));
    if (!c)
        return 0;
    curl_mime *mime = curl_mime_init(c);
    curl_mimepart *part = curl_mime_addpart(mime);
    curl_mime_name(part, field);
    if (curl_mime_filedata(part, file) != CURLE_OK) {
        if (err)
            snprintf(err, errlen, "Cannot read %s", file);
        curl_mime_free(mime);
        curl_slist_free_all(h);
        curl_easy_cleanup(c);
        return 0;
    }
    curl_mime_filename(part, filename);
    curl_mime_type(part, "application/octet-stream");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_MIMEPOST, mime);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 120L);
    CURLcode rc = curl_easy_perform(c);
    long code = finish(c, rc, h, err, errlen);
    curl_mime_free(mime);
    return code;
}
