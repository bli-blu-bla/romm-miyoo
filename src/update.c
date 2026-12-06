#include "update.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cjson/cJSON.h"

#include "cfg.h"
#include "md5.h"
#include "version.h"

#define ZIP_NAME "RomM.zip"
#define MAX_ZIP (64 * 1024 * 1024)

static void paths(char *zip, char *dir, size_t size)
{
    snprintf(zip, size, "%s/update.zip", g_home);
    snprintf(dir, size, "%s/update.new", g_home);
}

static int run(const char *const argv[])
{
    pid_t pid = fork();
    if (pid == 0) {
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    if (pid < 0)
        return -1;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void remove_tree(const char *path)
{
    const char *argv[] = {"rm", "-rf", path, NULL};
    run(argv);
}

// "v1.2.3-4-gabc" -> 1, 2, 3; the rest after the numbers in *rest
static void parse_version(const char *s, long n[3], const char **rest)
{
    n[0] = n[1] = n[2] = 0;
    if (*s == 'v' || *s == 'V')
        s++;
    for (int i = 0; i < 3; i++) {
        char *end;
        n[i] = strtol(s, &end, 10);
        if (end == s)
            break;
        s = end;
        if (*s != '.')
            break;
        s++;
    }
    *rest = s;
}

// 1.2.0-rc1 is before 1.2.0; a build after a tag (git describe: "-4-gabc",
// "-dirty") counts as the tag
static bool is_pre(const char *rest)
{
    if (rest[0] != '-' || !strcmp(rest, "-dirty"))
        return false;
    const char *p = rest + 1;
    while (isdigit((unsigned char)*p))
        p++;
    return !(p > rest + 1 && !strncmp(p, "-g", 2));
}

int update_cmpVersion(const char *a, const char *b)
{
    long na[3], nb[3];
    const char *ra, *rb;
    parse_version(a, na, &ra);
    parse_version(b, nb, &rb);
    for (int i = 0; i < 3; i++)
        if (na[i] != nb[i])
            return na[i] < nb[i] ? -1 : 1;
    bool pa = is_pre(ra), pb = is_pre(rb);
    return pa == pb ? 0 : pa ? -1 : 1;
}

static void latest_url(char *out, size_t size)
{
    const char *env = getenv("ROMM_UPDATE_URL"); // tests: the mock
    if (env && *env)
        snprintf(out, size, "%s", env);
    else
        snprintf(out, size, "https://api.github.com/repos/%s/releases/latest", ROMM_UPDATE_REPO);
}

bool update_check(UpdateInfo *u, char *err, size_t errlen)
{
    memset(u, 0, sizeof(*u));
    char url[512];
    latest_url(url, sizeof(url));
    Buf b;
    long code = net_get(url, &b, err, errlen);
    if (code == 404) {
        snprintf(err, errlen, "No release of the app on GitHub (%s).", ROMM_UPDATE_REPO);
        buf_free(&b);
        return false;
    }
    if (code != 200) {
        if (code == 403 || code == 429)
            snprintf(err, errlen, "GitHub asks to wait (too many requests). Try again in an hour.");
        buf_free(&b);
        return false;
    }
    cJSON *j = cJSON_Parse(b.data);
    buf_free(&b);
    const cJSON *tag = cJSON_GetObjectItem(j, "tag_name");
    if (!cJSON_IsString(tag)) {
        snprintf(err, errlen, "GitHub's answer has no version.");
        cJSON_Delete(j);
        return false;
    }
    const char *v = tag->valuestring;
    snprintf(u->version, sizeof(u->version), "%s", (*v == 'v' || *v == 'V') ? v + 1 : v);
    const cJSON *a;
    cJSON_ArrayForEach(a, cJSON_GetObjectItem(j, "assets"))
    {
        const cJSON *name = cJSON_GetObjectItem(a, "name"), *dl = cJSON_GetObjectItem(a, "browser_download_url");
        if (!cJSON_IsString(name) || !cJSON_IsString(dl))
            continue;
        if (!strcmp(name->valuestring, ZIP_NAME)) {
            snprintf(u->zip_url, sizeof(u->zip_url), "%s", dl->valuestring);
            const cJSON *sz = cJSON_GetObjectItem(a, "size");
            u->size = cJSON_IsNumber(sz) ? (int64_t)sz->valuedouble : 0;
        }
        else if (!strcmp(name->valuestring, ZIP_NAME ".md5"))
            snprintf(u->md5_url, sizeof(u->md5_url), "%s", dl->valuestring);
    }
    cJSON_Delete(j);
    u->newer = update_cmpVersion(u->version, ROMM_VERSION) > 0;
    if (u->newer && !u->zip_url[0]) {
        snprintf(err, errlen, "Release %s has no " ZIP_NAME ".", u->version);
        return false;
    }
    return true;
}

bool update_download(const UpdateInfo *u, net_progress_cb cb, void *ud, char *err, size_t errlen)
{
    char zip[CFG_STR + 32], dir[CFG_STR + 32];
    paths(zip, dir, sizeof(zip));
    unlink(zip);
    long code = net_download(u->zip_url, zip, MAX_ZIP, cb, ud, err, errlen);
    if (code < 200 || code >= 300)
        return false;
    if (u->size > 0) {
        struct stat st;
        if (stat(zip, &st) != 0 || st.st_size != u->size) {
            snprintf(err, errlen, "The download is incomplete.");
            unlink(zip);
            return false;
        }
    }
    if (u->md5_url[0]) {
        Buf b;
        char want[33] = "", got[33];
        if (net_get(u->md5_url, &b, err, errlen) == 200 && b.data && b.len >= 32)
            snprintf(want, sizeof(want), "%.32s", b.data);
        buf_free(&b);
        if (!want[0] || !md5_file(zip, got) || strcasecmp(want, got) != 0) {
            snprintf(err, errlen, "The download is damaged (MD5 does not match).");
            unlink(zip);
            return false;
        }
    }
    return true;
}

// Moves the files of src over those in dst (rename: a running program or
// script keeps its old file), folders made as needed. skip: not moved.
static bool move_tree(const char *src, const char *dst, const char *skip, char *err, size_t errlen)
{
    DIR *d = opendir(src);
    if (!d) {
        snprintf(err, errlen, "Cannot read %s", src);
        return false;
    }
    mkdir(dst, 0755);
    bool ok = true;
    struct dirent *e;
    while (ok && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (skip && !strcmp(e->d_name, skip)))
            continue;
        char from[PATH_MAX], to[PATH_MAX];
        snprintf(from, sizeof(from), "%s/%s", src, e->d_name);
        snprintf(to, sizeof(to), "%s/%s", dst, e->d_name);
        struct stat st;
        if (stat(from, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode))
            ok = move_tree(from, to, NULL, err, errlen);
        else if (rename(from, to) != 0) {
            snprintf(err, errlen, "Cannot replace %s: %s", to, strerror(errno));
            ok = false;
        }
    }
    closedir(d);
    return ok;
}

bool update_install(char *err, size_t errlen)
{
    char zip[CFG_STR + 32], dir[CFG_STR + 32], p[PATH_MAX], q[PATH_MAX];
    paths(zip, dir, sizeof(zip));
    remove_tree(dir);
    // BusyBox unzip changes into -d and does not create it (Info-ZIP does)
    mkdir(dir, 0755);
    const char *argv[] = {"unzip", "-o", "-q", zip, "-d", dir, NULL};
    int rc = run(argv);
    bool ok = false;
    struct stat st;
    snprintf(p, sizeof(p), "%s/App/RomM/romm", dir);
    if (rc != 0)
        snprintf(err, errlen, "Unpacking failed (unzip: %d). SD card full?", rc);
    else if (stat(p, &st) != 0 || st.st_size == 0)
        snprintf(err, errlen, "The download holds no app.");
    else {
        // the app's folder, the program last: a failure before leaves the old one working
        snprintf(p, sizeof(p), "%s/App/RomM", dir);
        ok = move_tree(p, g_home, "romm", err, errlen);
        // the icon, when the app is in its usual place (<SD>/App/RomM)
        size_t n = strlen(g_home);
        if (ok && n > 9 && !strcmp(g_home + n - 9, "/App/RomM")) {
            snprintf(p, sizeof(p), "%s/Icons", dir);
            snprintf(q, sizeof(q), "%.*s/Icons", (int)(n - 9), g_home);
            if (stat(p, &st) == 0)
                ok = move_tree(p, q, NULL, err, errlen);
        }
        if (ok) {
            snprintf(p, sizeof(p), "%s/App/RomM/romm", dir);
            snprintf(q, sizeof(q), "%s/romm", g_home);
            if (rename(p, q) != 0) {
                snprintf(err, errlen, "Cannot replace %s: %s", q, strerror(errno));
                ok = false;
            }
            else
                chmod(q, 0755);
        }
    }
    sync();
    remove_tree(dir);
    unlink(zip);
    return ok;
}
