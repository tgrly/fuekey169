/*
 * playlist.c - プレイリストの保存/読込/編集。方針は playlist.h 参照。
 */

#include "playlist.h"
#include "sjis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) { fprintf(stderr, "playlist: out of memory\n"); exit(1); }
    return q;
}

static void join_path(char *out, size_t out_size, const char *dir,
                      const char *name)
{
    size_t dn = strlen(dir);
    if (dn > 0 && dir[dn - 1] == '/')
        snprintf(out, out_size, "%s%s", dir, name);
    else
        snprintf(out, out_size, "%s/%s", dir, name);
}

int playlist_name_valid(const char *name)
{
    if (!name || !name[0]) return 0;
    if (name[0] == '.') return 0;
    if (strchr(name, '/') || strchr(name, '\\')) return 0;
    if (strlen(name) >= PLAYLIST_NAME_LEN) return 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* 譜面ヘッダの軽い走査（browser.c と同じ流儀: #TITLE / #PLAYLEVEL）   */
/* ------------------------------------------------------------------ */

static const char *header_value(const char *line, const char *cmd)
{
    if (line[0] != '#') return NULL;
    size_t cl = strlen(cmd);
    for (size_t i = 0; i < cl; i++) {
        if (line[1 + i] == '\0') return NULL;
        if (toupper((unsigned char)line[1 + i]) != cmd[i]) return NULL;
    }
    const char *v = line + 1 + cl;
    if (*v != ' ' && *v != '\t' && *v != '\0' && *v != '\r' && *v != '\n')
        return NULL;
    while (*v == ' ' || *v == '\t') v++;
    return v;
}

static void trim_copy(char *dst, size_t dst_size, const char *src)
{
    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == '\r' || src[len - 1] == '\n' ||
                       src[len - 1] == ' ' || src[len - 1] == '\t'))
        len--;
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void playlist_scan_entry(PlaylistEntry *e)
{
    /* 既定の表示名はファイル名（拡張子を除く） */
    const char *base = strrchr(e->path, '/');
    base = base ? base + 1 : e->path;
    char tmp[PLAYLIST_TITLE_LEN];
    snprintf(tmp, sizeof(tmp), "%.255s", base);
    char *dot = strrchr(tmp, '.');
    if (dot) *dot = '\0';
    snprintf(e->title, sizeof(e->title), "%s", tmp);
    e->playlevel = -1;

    FILE *fp = fopen(e->path, "rb");
    if (!fp) return;

    char raw_title[PLAYLIST_TITLE_LEN] = "";
    char line[1024];
    int lines = 0;
    while (fgets(line, sizeof(line), fp) && lines++ < 4000) {
        const char *v;
        if (line[0] == '#' && isdigit((unsigned char)line[1]) &&
            isdigit((unsigned char)line[2]) && isdigit((unsigned char)line[3]))
            break;
        if ((v = header_value(line, "TITLE")) != NULL) {
            trim_copy(raw_title, sizeof(raw_title), v);
        } else if ((v = header_value(line, "PLAYLEVEL")) != NULL) {
            e->playlevel = atoi(v);
        }
        if (raw_title[0] && e->playlevel >= 0) break;
    }
    fclose(fp);
    if (raw_title[0])
        text_to_utf8(raw_title, e->title, sizeof(e->title));
}

/* ------------------------------------------------------------------ */
/* セット（一覧）                                                      */
/* ------------------------------------------------------------------ */

static int name_cmp(const void *pa, const void *pb)
{
    return strcasecmp((const char *)pa, (const char *)pb);
}

int playlist_set_scan(PlaylistSet *set, const char *dir)
{
    free(set->names);
    set->names = NULL;
    set->count = 0;
    set->cap = 0;

    DIR *dp = opendir(dir);
    if (!dp) return 1;   /* フォルダが無い = 0件で正常 */

    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!playlist_name_valid(de->d_name)) continue;
        char full[PLAYLIST_PATH_LEN];
        join_path(full, sizeof(full), dir, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (set->count >= set->cap) {
            set->cap = set->cap ? set->cap * 2 : 16;
            set->names = xrealloc(set->names,
                                  (size_t)set->cap * PLAYLIST_NAME_LEN);
        }
        snprintf(set->names[set->count], PLAYLIST_NAME_LEN, "%.63s", de->d_name);
        set->count++;
    }
    closedir(dp);
    if (set->count > 1)
        qsort(set->names, (size_t)set->count, PLAYLIST_NAME_LEN, name_cmp);
    return 1;
}

void playlist_set_free(PlaylistSet *set)
{
    free(set->names);
    set->names = NULL;
    set->count = 0;
    set->cap = 0;
}

/* ------------------------------------------------------------------ */
/* 個別リスト                                                          */
/* ------------------------------------------------------------------ */

static void pl_reserve(Playlist *pl, int need)
{
    if (need <= pl->cap) return;
    int cap = pl->cap ? pl->cap : 16;
    while (cap < need) cap *= 2;
    pl->entries = xrealloc(pl->entries, (size_t)cap * sizeof(PlaylistEntry));
    pl->cap = cap;
}

int playlist_load(Playlist *pl, const char *dir, const char *name)
{
    memset(pl, 0, sizeof(*pl));
    if (!playlist_name_valid(name)) return 0;
    snprintf(pl->name, sizeof(pl->name), "%s", name);

    char full[PLAYLIST_PATH_LEN];
    join_path(full, sizeof(full), dir, name);
    FILE *fp = fopen(full, "r");
    if (!fp) return 1;   /* 無ければ空リスト */

    char line[PLAYLIST_PATH_LEN + 64];
    while (fgets(line, sizeof(line), fp)) {
        /* 前後の空白・改行を落とす */
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        size_t n = strlen(s);
        while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                         s[n - 1] == ' ' || s[n - 1] == '\t'))
            s[--n] = '\0';
        if (n == 0 || s[0] == '#') continue;
        PlaylistEntry e;
        memset(&e, 0, sizeof(e));
        snprintf(e.path, sizeof(e.path), "%s", s);
        playlist_scan_entry(&e);
        pl_reserve(pl, pl->count + 1);
        pl->entries[pl->count++] = e;
    }
    fclose(fp);
    return 1;
}

int playlist_save(const Playlist *pl, const char *dir)
{
    if (!playlist_name_valid(pl->name)) return 0;
    char full[PLAYLIST_PATH_LEN];
    join_path(full, sizeof(full), dir, pl->name);
    FILE *fp = fopen(full, "w");
    if (!fp) return 0;
    fprintf(fp, "# fuekey playlist: %s\n", pl->name);
    for (int i = 0; i < pl->count; i++)
        fprintf(fp, "%s\n", pl->entries[i].path);
    return fclose(fp) == 0;
}

void playlist_free(Playlist *pl)
{
    free(pl->entries);
    pl->entries = NULL;
    pl->count = 0;
    pl->cap = 0;
}

int playlist_add(Playlist *pl, const char *path)
{
    for (int i = 0; i < pl->count; i++)
        if (strcmp(pl->entries[i].path, path) == 0) return 0;
    PlaylistEntry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.path, sizeof(e.path), "%s", path);
    playlist_scan_entry(&e);
    pl_reserve(pl, pl->count + 1);
    pl->entries[pl->count++] = e;
    return 1;
}

int playlist_remove(Playlist *pl, int idx)
{
    if (idx < 0 || idx >= pl->count) return 0;
    memmove(&pl->entries[idx], &pl->entries[idx + 1],
            (size_t)(pl->count - idx - 1) * sizeof(PlaylistEntry));
    pl->count--;
    return 1;
}

int playlist_move(Playlist *pl, int idx, int delta)
{
    if (idx < 0 || idx >= pl->count) return -1;
    int dst = idx + delta;
    if (dst < 0 || dst >= pl->count) return idx;
    PlaylistEntry tmp = pl->entries[idx];
    pl->entries[idx] = pl->entries[dst];
    pl->entries[dst] = tmp;
    return dst;
}

static const char *path_basename(const char *path)
{
    const char *b = strrchr(path, '/');
    return b ? b + 1 : path;
}

static int g_sort_mode = PL_SORT_FILENAME;

static int entry_cmp(const void *pa, const void *pb)
{
    const PlaylistEntry *a = pa, *b = pb;
    int r = 0;
    switch (g_sort_mode) {
    case PL_SORT_TITLE:
        r = strcasecmp(a->title, b->title);
        break;
    case PL_SORT_LEVEL: {
        int la = a->playlevel < 0 ? 9999 : a->playlevel;
        int lb = b->playlevel < 0 ? 9999 : b->playlevel;
        r = (la > lb) - (la < lb);
        if (r == 0) r = strcasecmp(a->title, b->title);
        break;
    }
    default:   /* PL_SORT_FILENAME */
        r = strcasecmp(path_basename(a->path), path_basename(b->path));
        break;
    }
    if (r == 0) r = strcasecmp(a->path, b->path);
    return r;
}

void playlist_sort(Playlist *pl, int mode)
{
    if (pl->count < 2) return;
    if (mode < 0 || mode >= PL_SORT_COUNT) mode = PL_SORT_FILENAME;
    g_sort_mode = mode;
    qsort(pl->entries, (size_t)pl->count, sizeof(PlaylistEntry), entry_cmp);
}

int playlist_rename(PlaylistSet *set, const char *dir,
                    const char *old_name, const char *new_name)
{
    if (!set || !dir || !dir[0]) return 0;
    if (!playlist_name_valid(old_name)) return 0;
    if (!playlist_name_valid(new_name)) return 0;

    /* パスが切り詰められる長さでは改名しない（意図しない
     * 短いパスへの rename を防ぐ） */
    if (strlen(dir) + 1 + strlen(old_name) >= PLAYLIST_PATH_LEN ||
        strlen(dir) + 1 + strlen(new_name) >= PLAYLIST_PATH_LEN)
        return 0;
    char old_path[PLAYLIST_PATH_LEN], new_path[PLAYLIST_PATH_LEN];
    join_path(old_path, sizeof(old_path), dir, old_name);
    join_path(new_path, sizeof(new_path), dir, new_name);

    struct stat st_old;
    if (stat(old_path, &st_old) != 0 || !S_ISREG(st_old.st_mode))
        return 0;   /* 改名元が無い */

    if (strcmp(old_name, new_name) == 0) {
        playlist_set_scan(set, dir);
        return 1;   /* 同名は成功扱い（何もしない） */
    }

    /* 既存名との重複は拒否する。playlist_create と同じく大文字
     * 小文字違いも重複とみなすが、old_name 自身との大文字小文字
     * 違いだけの改名（"foo" -> "Foo"）は許す */
    for (int i = 0; i < set->count; i++) {
        if (strcasecmp(set->names[i], new_name) == 0 &&
            strcmp(set->names[i], old_name) != 0)
            return 0;
    }
    /* set が古くて一覧に無くても、改名先に実ファイルがあれば
     * rename(2) で上書きしてしまうため拒否する。大文字小文字を
     * 区別しないファイルシステムでの大文字小文字違いだけの改名は
     * 改名先が改名元自身（同一 inode）を指すので、その場合だけ許す */
    struct stat st_new;
    if (stat(new_path, &st_new) == 0) {
        if (st_new.st_dev != st_old.st_dev ||
            st_new.st_ino != st_old.st_ino)
            return 0;
    }

    if (rename(old_path, new_path) != 0) return 0;
    playlist_set_scan(set, dir);
    return 1;
}

int playlist_create(PlaylistSet *set, const char *dir,
                    char *out_name, size_t out_size)
{
    for (int n = 1; n < 1000; n++) {
        char cand[PLAYLIST_NAME_LEN];
        snprintf(cand, sizeof(cand), "PLAYLIST %d", n);
        int used = 0;
        for (int i = 0; i < set->count; i++)
            if (strcasecmp(set->names[i], cand) == 0) { used = 1; break; }
        if (used) continue;
        Playlist pl;
        memset(&pl, 0, sizeof(pl));
        snprintf(pl.name, sizeof(pl.name), "%s", cand);
        if (!playlist_save(&pl, dir)) return 0;
        snprintf(out_name, out_size, "%s", cand);
        playlist_set_scan(set, dir);
        return 1;
    }
    return 0;
}
