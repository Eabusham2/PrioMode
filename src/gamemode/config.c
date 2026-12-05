/* config.c - settings persistence (INI) and the StrList helper type.
 *
 * PrioMode copy of originals/game-mode/src/config.c. Changes: settings live in
 * %LOCALAPPDATA%\PrioMode\gamemode.ini (PRIOMODE_CONFIG_DIR overrides the
 * folder), and GameMode's %USERPROFILE%\.gamemode\config.ini is imported
 * the first time. The INI format is unchanged. */
#include "config.h"
#include "gamemode.h"
#include "known_lists.h"
#include <stdlib.h>
#include <string.h>
#include <shlobj.h>

/* ------------------------------------------------------------ small utils */
void str_lower_copy(char *dst, size_t size, const char *src)
{
    size_t i = 0;
    if (!size) return;
    for (; src && src[i] && i + 1 < size; ++i) {
        char ch = src[i];
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        dst[i] = ch;
    }
    dst[i] = '\0';
}

int str_ieq(const char *a, const char *b)
{
    return lstrcmpiA(a, b) == 0;
}

/* ----------------------------------------------------------------- StrList */
void strlist_init(StrList *l) { l->items = NULL; l->count = 0; l->cap = 0; }

void strlist_free(StrList *l)
{
    int i;
    for (i = 0; i < l->count; ++i) free(l->items[i]);
    free(l->items);
    strlist_init(l);
}

void strlist_clear(StrList *l)
{
    int i;
    for (i = 0; i < l->count; ++i) free(l->items[i]);
    l->count = 0;
}

int strlist_contains(const StrList *l, const char *name_lower)
{
    int i;
    for (i = 0; i < l->count; ++i)
        if (strcmp(l->items[i], name_lower) == 0) return 1;
    return 0;
}

/* Append an already-normalised string, growing as needed. */
static int strlist_push(StrList *l, const char *s)
{
    char *copy;
    if (l->count >= l->cap) {
        int ncap = l->cap ? l->cap * 2 : 8;
        char **ni = (char **)realloc(l->items, (size_t)ncap * sizeof(char *));
        if (!ni) return 0;
        l->items = ni; l->cap = ncap;
    }
    copy = (char *)malloc(strlen(s) + 1);
    if (!copy) return 0;
    strcpy(copy, s);
    l->items[l->count++] = copy;
    return 1;
}

/* Trim leading/trailing whitespace in place; returns the trimmed start. */
static char *trim_inplace(char *s)
{
    char *e;
    while (*s == ' ') ++s;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\r' || e[-1] == '\n')) *--e = '\0';
    return s;
}

int strlist_add(StrList *l, const char *name)
{
    char buf[260];
    char *s;
    if (!name || !*name) return 0;
    str_lower_copy(buf, sizeof(buf), name);
    s = trim_inplace(buf);
    if (!*s) return 0;
    if (strlist_contains(l, s)) return 0;          /* already lower-case: strcmp ok */
    return strlist_push(l, s);
}

/* Like strlist_add but preserves the original case (used for image paths that
 * must be passed back to CreateProcess verbatim). Dedupe is case-insensitive. */
int strlist_add_raw(StrList *l, const char *name)
{
    char buf[MAX_PATH];
    char *s;
    int i;
    if (!name || !*name) return 0;
    lstrcpynA(buf, name, sizeof(buf));
    s = trim_inplace(buf);
    if (!*s) return 0;
    for (i = 0; i < l->count; ++i)
        if (lstrcmpiA(l->items[i], s) == 0) return 0;
    return strlist_push(l, s);
}

/* Deep-copy src into dst (dst is cleared first). Items are already normalised,
 * so they are copied verbatim. */
void strlist_copy(StrList *dst, const StrList *src)
{
    int i;
    strlist_clear(dst);
    for (i = 0; i < src->count; ++i)
        strlist_push(dst, src->items[i]);
}

void strlist_remove(StrList *l, const char *name_lower)
{
    int i;
    for (i = 0; i < l->count; ++i) {
        if (strcmp(l->items[i], name_lower) == 0) {
            free(l->items[i]);
            memmove(&l->items[i], &l->items[i + 1],
                    (size_t)(l->count - i - 1) * sizeof(char *));
            --l->count;
            return;
        }
    }
}

/* Join with ';' into dst. */
static void strlist_join(const StrList *l, char *dst, size_t size)
{
    int i;
    dst[0] = '\0';
    for (i = 0; i < l->count; ++i) {
        if (i) strncat(dst, ";", size - strlen(dst) - 1);
        strncat(dst, l->items[i], size - strlen(dst) - 1);
    }
}

/* Split a ';'-separated string into a list. */
static void strlist_split(StrList *l, const char *src)
{
    char buf[4096];
    char *tok, *ctx = NULL;
    strlist_clear(l);
    if (!src || !*src) return;
    lstrcpynA(buf, src, sizeof(buf));
    for (tok = strtok_s(buf, ";", &ctx); tok; tok = strtok_s(NULL, ";", &ctx))
        strlist_add(l, tok);
}

/* ------------------------------------------------------------------ paths */
/* Bounded "a + b" into dst (always NUL-terminated); b carries its separator. */
static void path_join(char *dst, size_t size, const char *a, const char *b)
{
    size_t la;
    if (!size) return;
    lstrcpynA(dst, a, (int)size);
    la = strlen(dst);
    if (la + 1 < size)
        lstrcpynA(dst + la, b, (int)(size - la));
}

static void config_dir(char *out, size_t size)
{
    char base[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("PRIOMODE_CONFIG_DIR", base, sizeof(base));
    if (n > 0 && n < sizeof(base)) {
        lstrcpynA(out, base, (int)size);
    } else if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base))) {
        path_join(out, size, base, "\\PrioMode");
    } else {
        lstrcpynA(out, ".", (int)size);
    }
    SHCreateDirectoryExA(NULL, out, NULL);
}

static void config_path(char *out, size_t size)
{
    char dir[MAX_PATH];
    config_dir(dir, sizeof(dir));
    path_join(out, size, dir, "\\gamemode.ini");
    /* First run: bring over GameMode's settings (same INI format). */
    if (GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) {
        char profile[MAX_PATH], legacy[MAX_PATH];
        DWORD n = GetEnvironmentVariableA("USERPROFILE", profile, sizeof(profile));
        if (n > 0 && n < sizeof(profile)) {
            path_join(legacy, sizeof(legacy), profile, "\\.gamemode\\config.ini");
            if (GetFileAttributesA(legacy) != INVALID_FILE_ATTRIBUTES)
                CopyFileA(legacy, out, TRUE);
        }
    }
}

/* ------------------------------------------------------------------ config */
void config_defaults(Config *c)
{
    int i;
    c->mode = MODE_SMART;
    c->scan_interval = 3.0;
    c->dry_run = 0;
    c->manage_services = 0;
    c->enabled_on_start = 0;
    c->heuristics = 1;           /* smart detection on by default */
    c->minimize_to_tray = 1;
    c->run_at_startup = 0;
    c->notifications = 1;
    c->restore_services = 1;     /* temporary by design: restore on OFF */
    c->relaunch_apps = 0;
    for (i = 0; i < MAX_PRESETS; ++i)
        c->presets[i] = (i < PRESET_COUNT) ? PRESETS[i].default_on : 0;
    strlist_init(&c->whitelist);
    strlist_init(&c->blacklist);
}

void config_free(Config *c)
{
    strlist_free(&c->whitelist);
    strlist_free(&c->blacklist);
}

void config_load(Config *c)
{
    char path[MAX_PATH];
    char buf[4096];
    config_defaults(c);
    config_path(path, sizeof(path));

    c->mode = GetPrivateProfileIntA("general", "mode", MODE_SMART, path);
    if (c->mode < 0 || c->mode >= MODE_COUNT) c->mode = MODE_SMART;
    c->scan_interval = GetPrivateProfileIntA("general", "scan_interval", 3, path);
    if (c->scan_interval < 1) c->scan_interval = 1;
    if (c->scan_interval > 60) c->scan_interval = 60;
    c->dry_run = GetPrivateProfileIntA("general", "dry_run", 0, path) ? 1 : 0;
    c->manage_services = GetPrivateProfileIntA("general", "manage_services", 0, path) ? 1 : 0;
    c->enabled_on_start = GetPrivateProfileIntA("general", "enabled_on_start", 0, path) ? 1 : 0;
    c->heuristics = GetPrivateProfileIntA("general", "heuristics", 1, path) ? 1 : 0;
    c->minimize_to_tray = GetPrivateProfileIntA("general", "minimize_to_tray", 1, path) ? 1 : 0;
    c->run_at_startup = GetPrivateProfileIntA("general", "run_at_startup", 0, path) ? 1 : 0;
    c->notifications = GetPrivateProfileIntA("general", "notifications", 1, path) ? 1 : 0;
    c->restore_services = GetPrivateProfileIntA("general", "restore_services", 1, path) ? 1 : 0;
    c->relaunch_apps = GetPrivateProfileIntA("general", "relaunch_apps", 0, path) ? 1 : 0;

    {
        int i;
        for (i = 0; i < PRESET_COUNT && i < MAX_PRESETS; ++i)
            c->presets[i] = GetPrivateProfileIntA("presets", PRESETS[i].key,
                                                  PRESETS[i].default_on, path) ? 1 : 0;
    }

    GetPrivateProfileStringA("lists", "whitelist", "", buf, sizeof(buf), path);
    strlist_split(&c->whitelist, buf);
    GetPrivateProfileStringA("lists", "blacklist", "", buf, sizeof(buf), path);
    strlist_split(&c->blacklist, buf);
}

void config_save(const Config *c)
{
    char path[MAX_PATH];
    char num[32];
    char buf[4096];
    config_path(path, sizeof(path));

    wsprintfA(num, "%d", c->mode);
    WritePrivateProfileStringA("general", "mode", num, path);
    wsprintfA(num, "%d", (int)(c->scan_interval + 0.5));
    WritePrivateProfileStringA("general", "scan_interval", num, path);
    WritePrivateProfileStringA("general", "dry_run", c->dry_run ? "1" : "0", path);
    WritePrivateProfileStringA("general", "manage_services", c->manage_services ? "1" : "0", path);
    WritePrivateProfileStringA("general", "enabled_on_start", c->enabled_on_start ? "1" : "0", path);
    WritePrivateProfileStringA("general", "heuristics", c->heuristics ? "1" : "0", path);
    WritePrivateProfileStringA("general", "minimize_to_tray", c->minimize_to_tray ? "1" : "0", path);
    WritePrivateProfileStringA("general", "run_at_startup", c->run_at_startup ? "1" : "0", path);
    WritePrivateProfileStringA("general", "notifications", c->notifications ? "1" : "0", path);
    WritePrivateProfileStringA("general", "restore_services", c->restore_services ? "1" : "0", path);
    WritePrivateProfileStringA("general", "relaunch_apps", c->relaunch_apps ? "1" : "0", path);

    {
        int i;
        for (i = 0; i < PRESET_COUNT && i < MAX_PRESETS; ++i)
            WritePrivateProfileStringA("presets", PRESETS[i].key,
                                       c->presets[i] ? "1" : "0", path);
    }

    strlist_join(&c->whitelist, buf, sizeof(buf));
    WritePrivateProfileStringA("lists", "whitelist", buf, path);
    strlist_join(&c->blacklist, buf, sizeof(buf));
    WritePrivateProfileStringA("lists", "blacklist", buf, path);
}
