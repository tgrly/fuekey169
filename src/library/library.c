/*
 * library.c - ライブラリ層の実装。方針は library.h 参照。
 * ヘッダ軽走査の核（header_value / trim_copy / scan_chart_header）は
 * Miyoo版 browser.c からの抽出・移植。
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1   /* dirent の DT_* 用 */
#endif

#include "library.h"
#include "bms.h"
#include "bmson.h"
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
    if (!q) { fprintf(stderr, "library: out of memory\n"); exit(1); }
    return q;
}

/* ------------------------------------------------------------------ */
/* ディスクキャッシュ（任意）                                          */
/*                                                                     */
/* 走査＋全件パースは実測で約17秒（Air, 2,931譜面: enrich 8.0秒 +     */
/* サムネイル再パース 8.6秒）かかり、タイトル→選曲の遷移を遅くして   */
/* いた。譜面ファイルの (パス, mtime, サイズ) が前回と同じエントリは  */
/* ヘッダ＋enrich 結果をキャッシュから復元し、パースを省略する。      */
/* 形式はタブ区切りテキストで、文字列は %XX 逃避する。                */
/* ------------------------------------------------------------------ */

static char g_cache_file[LIB_PATH_LEN];
static SongEntry *g_cache;
static int g_cache_count;

void library_set_cache_file(const char *path)
{
    if (path && path[0])
        snprintf(g_cache_file, sizeof(g_cache_file), "%s", path);
    else
        g_cache_file[0] = '\0';
}

static void esc_into(FILE *fp, const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '%' || *p == '\t' || *p == '\n' || *p == '\r')
            fprintf(fp, "%%%02X", *p);
        else
            fputc(*p, fp);
    }
}

static void unescape(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (*r == '%' && r[1] && r[2]) {
            unsigned int v;
            if (sscanf(r + 1, "%2x", &v) == 1) {
                *w++ = (char)v;
                r += 3;
                continue;
            }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

static int cache_cmp(const void *pa, const void *pb)
{
    return strcmp(((const SongEntry *)pa)->path,
                  ((const SongEntry *)pb)->path);
}

static void cache_load(void)
{
    free(g_cache);
    g_cache = NULL;
    g_cache_count = 0;
    if (!g_cache_file[0]) return;
    FILE *fp = fopen(g_cache_file, "r");
    if (!fp) return;
    char line[8192];
    if (!fgets(line, sizeof(line), fp) ||
        strncmp(line, "F169LIB2", 8) != 0) {
        fclose(fp);
        return;
    }
    int cap = 0;
    while (fgets(line, sizeof(line), fp)) {
        /* タブで 20 フィールドに割る */
        char *f[20];
        int nf = 0;
        char *p = line;
        while (nf < 20) {
            f[nf++] = p;
            char *t = strchr(p, '\t');
            if (!t) break;
            *t = '\0';
            p = t + 1;
        }
        if (nf < 20) continue;
        char *nl = strchr(f[19], '\n');
        if (nl) *nl = '\0';
        if (g_cache_count >= cap) {
            cap = cap ? cap * 2 : 256;
            g_cache = xrealloc(g_cache, (size_t)cap * sizeof(SongEntry));
        }
        SongEntry *e = &g_cache[g_cache_count];
        memset(e, 0, sizeof(*e));
        snprintf(e->path, sizeof(e->path), "%s", f[0]);
        unescape(e->path);
        e->file_mtime = strtoll(f[1], NULL, 10);
        e->file_size = strtoll(f[2], NULL, 10);
        e->has_info = atoi(f[3]);
        e->playlevel = atoi(f[4]);
        e->bpm = strtod(f[5], NULL);
        e->rank = atoi(f[6]);
        e->difficulty = atoi(f[7]);
        e->key_mode = atoi(f[8]);
        e->lane_count = atoi(f[9]);
        e->player = atoi(f[10]);
        e->total_notes = atoi(f[11]);
        e->duration_ms = strtod(f[12], NULL);
        e->parsed = atoi(f[13]);
        snprintf(e->title, sizeof(e->title), "%s", f[14]);
        unescape(e->title);
        snprintf(e->artist, sizeof(e->artist), "%s", f[15]);
        unescape(e->artist);
        snprintf(e->genre, sizeof(e->genre), "%s", f[16]);
        unescape(e->genre);
        snprintf(e->chart_name, sizeof(e->chart_name), "%s", f[17]);
        unescape(e->chart_name);
        snprintf(e->thumb_path, sizeof(e->thumb_path), "%s", f[18]);
        unescape(e->thumb_path);
        e->has_base_bga = atoi(f[19]);
        g_cache_count++;
    }
    fclose(fp);
    if (g_cache_count > 1)
        qsort(g_cache, (size_t)g_cache_count, sizeof(SongEntry), cache_cmp);
}

static const SongEntry *cache_lookup(const char *path, long long mtime,
                                     long long size)
{
    if (!g_cache || g_cache_count == 0) return NULL;
    int lo = 0, hi = g_cache_count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(path, g_cache[mid].path);
        if (c == 0) {
            if (g_cache[mid].file_mtime == mtime &&
                g_cache[mid].file_size == size)
                return &g_cache[mid];
            return NULL;
        }
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}

static void cache_save(const Library *lib)
{
    if (!g_cache_file[0]) return;
    char tmp[LIB_PATH_LEN + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_cache_file);
    FILE *fp = fopen(tmp, "w");
    if (!fp) return;
    fprintf(fp, "F169LIB2\n");
    for (int i = 0; i < lib->count; i++) {
        const SongEntry *e = &lib->entries[i];
        esc_into(fp, e->path);
        fprintf(fp, "\t%lld\t%lld\t%d\t%d\t%.17g\t%d\t%d\t%d\t%d\t%d"
                    "\t%d\t%.17g\t%d\t",
                e->file_mtime, e->file_size, e->has_info, e->playlevel,
                e->bpm, e->rank, e->difficulty, e->key_mode,
                e->lane_count, e->player, e->total_notes, e->duration_ms,
                e->parsed);
        esc_into(fp, e->title);
        fputc('\t', fp);
        esc_into(fp, e->artist);
        fputc('\t', fp);
        esc_into(fp, e->genre);
        fputc('\t', fp);
        esc_into(fp, e->chart_name);
        fputc('\t', fp);
        esc_into(fp, e->thumb_path);
        fprintf(fp, "\t%d\n", e->has_base_bga);
    }
    fclose(fp);
    rename(tmp, g_cache_file);
}

/* フォルダ表示名: 既に UTF-8 ならそのまま、そうでなければ
 * SJIS として変換する（Windows 由来の SJIS フォルダ名への備え）。
 * UTF-8 判定は sjis.h の utf8_is_valid を共有する（メタデータの
 * text_to_utf8 と同じ判定に揃える） */
static void folder_display_name(const char *base, char *out, size_t out_size)
{
    if (utf8_is_valid(base))
        snprintf(out, out_size, "%s", base);
    else
        sjis_to_utf8(base, out, out_size);
}

static int has_chart_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    return strcasecmp(dot, ".bms") == 0 || strcasecmp(dot, ".bme") == 0 ||
           strcasecmp(dot, ".bml") == 0 ||
           strcasecmp(dot, ".pms") == 0 || strcasecmp(dot, ".bmson") == 0;
}

static void join_path(char *out, size_t out_size, const char *dir,
                      const char *name)
{
    if (strcmp(dir, "/") == 0)
        snprintf(out, out_size, "/%s", name);
    else
        snprintf(out, out_size, "%s/%s", dir, name);
}

/* ------------------------------------------------------------------ */
/* ヘッダの軽い走査（browser.c から抽出）                               */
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

/* 譜面ファイルのヘッダだけを読んで e の表示情報を埋める。
 * データ行（#xxx: チャンネル行）に当たったら打ち切る */
static void scan_chart_header(const char *path, SongEntry *e)
{
    e->has_info = 0;
    e->playlevel = -1;
    e->bpm = 0;
    e->rank = 2;
    e->title[0] = '\0';
    e->artist[0] = '\0';
    e->genre[0] = '\0';

    /* 既定の表示名はファイル名（拡張子を除く） */
    char base[LIB_NAME_LEN];
    snprintf(base, sizeof(base), "%s", e->name);
    char *dot = strrchr(base, '.');
    if (dot) *dot = '\0';
    snprintf(e->title, sizeof(e->title), "%s", base);

    FILE *fp = fopen(path, "rb");
    if (!fp) return;

    char raw_title[LIB_TEXT_LEN] = "";
    char raw_artist[LIB_TEXT_LEN] = "";
    char raw_genre[LIB_TEXT_LEN] = "";
    char line[1024];
    int lines = 0;
    while (fgets(line, sizeof(line), fp) && lines++ < 4000) {
        const char *v;
        if (line[0] == '#' && isdigit((unsigned char)line[1]) &&
            isdigit((unsigned char)line[2]) && isdigit((unsigned char)line[3]))
            break;
        if ((v = header_value(line, "TITLE")) != NULL) {
            trim_copy(raw_title, sizeof(raw_title), v);
        } else if ((v = header_value(line, "ARTIST")) != NULL) {
            trim_copy(raw_artist, sizeof(raw_artist), v);
        } else if ((v = header_value(line, "GENRE")) != NULL) {
            trim_copy(raw_genre, sizeof(raw_genre), v);
        } else if ((v = header_value(line, "PLAYLEVEL")) != NULL) {
            e->playlevel = atoi(v);
        } else if ((v = header_value(line, "BPM")) != NULL) {
            e->bpm = atof(v);
        } else if ((v = header_value(line, "RANK")) != NULL) {
            e->rank = atoi(v);
        }
        if (raw_title[0] && e->playlevel >= 0 && raw_artist[0] &&
            raw_genre[0] && e->bpm > 0)
            break;
    }
    fclose(fp);

    /* UTF-8 で書かれた譜面も実在するため、自動判定で変換する
     * （無条件の SJIS 変換は UTF-8 のタイトルを化けさせる。
     * 2026-12-07 本人報告の文字化けの主因） */
    if (raw_title[0])
        text_to_utf8(raw_title, e->title, sizeof(e->title));
    if (raw_artist[0])
        text_to_utf8(raw_artist, e->artist, sizeof(e->artist));
    if (raw_genre[0])
        text_to_utf8(raw_genre, e->genre, sizeof(e->genre));
    e->has_info = 1;
}

void library_read_header(const char *path, char *title, size_t title_size,
                         char *artist, size_t artist_size, int *playlevel)
{
    SongEntry e;
    memset(&e, 0, sizeof(e));
    const char *base = strrchr(path, '/');
    snprintf(e.name, sizeof(e.name), "%s", base ? base + 1 : path);
    snprintf(e.path, sizeof(e.path), "%s", path);
    scan_chart_header(path, &e);
    if (title) snprintf(title, title_size, "%s", e.title);
    if (artist) snprintf(artist, artist_size, "%s", e.artist);
    if (playlevel) *playlevel = e.playlevel;
}

/* ------------------------------------------------------------------ */
/* 走査                                                                */
/* ------------------------------------------------------------------ */

static void lib_reserve(Library *lib, int need)
{
    if (need <= lib->cap) return;
    int cap = lib->cap ? lib->cap : 32;
    while (cap < need) cap *= 2;
    lib->entries = xrealloc(lib->entries,
                            (size_t)cap * sizeof(SongEntry));
    lib->cap = cap;
}

/* dir が走査ルート root（末尾スラッシュ無し）以下にある前提で、
 * ルートからの相対フォルダパスを out に書く。dir == root なら "" */
static void rel_folder(const char *root, const char *dir,
                       char *out, size_t out_size)
{
    size_t rl = strlen(root);
    if (strcmp(dir, root) == 0 || dir[rl] == '\0') {
        snprintf(out, out_size, "%s", "");
        return;
    }
    const char *p = dir + rl;
    if (*p == '/') p++;
    snprintf(out, out_size, "%s", p);
}

static void scan_walk(Library *lib, const char *root, const char *dir,
                      int depth)
{
    if (depth > 6) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char full[LIB_PATH_LEN];
        join_path(full, sizeof(full), dir, de->d_name);
        int is_dir;
        if (de->d_type == DT_DIR) is_dir = 1;
        else if (de->d_type == DT_REG || de->d_type == DT_LNK) is_dir = 0;
        else {
            struct stat st;
            if (stat(full, &st) != 0) continue;
            is_dir = S_ISDIR(st.st_mode);
        }
        if (is_dir) {
            scan_walk(lib, root, full, depth + 1);
            continue;
        }
        if (!has_chart_ext(de->d_name)) continue;
        SongEntry e;
        memset(&e, 0, sizeof(e));
        snprintf(e.path, sizeof(e.path), "%s", full);
        snprintf(e.name, sizeof(e.name), "%s", de->d_name);
        rel_folder(root, dir, e.folder, sizeof(e.folder));
        struct stat fst;
        if (stat(full, &fst) == 0) {
            e.file_mtime = (long long)fst.st_mtime;
            e.file_size = (long long)fst.st_size;
        }
        const SongEntry *hit = cache_lookup(full, e.file_mtime,
                                            e.file_size);
        if (hit) {
            /* ヘッダ＋enrich 結果を復元し、どちらのパースも省く */
            e.has_info = hit->has_info;
            snprintf(e.title, sizeof(e.title), "%s", hit->title);
            snprintf(e.artist, sizeof(e.artist), "%s", hit->artist);
            snprintf(e.genre, sizeof(e.genre), "%s", hit->genre);
            e.playlevel = hit->playlevel;
            e.bpm = hit->bpm;
            e.rank = hit->rank;
            e.difficulty = hit->difficulty;
            snprintf(e.chart_name, sizeof(e.chart_name), "%s",
                     hit->chart_name);
            e.parsed = hit->parsed;
            e.key_mode = hit->key_mode;
            e.lane_count = hit->lane_count;
            e.player = hit->player;
            e.total_notes = hit->total_notes;
            e.duration_ms = hit->duration_ms;
            snprintf(e.thumb_path, sizeof(e.thumb_path), "%s",
                     hit->thumb_path);
            e.has_base_bga = hit->has_base_bga;
            e.from_cache = 1;
        } else {
            scan_chart_header(full, &e);
        }
        lib_reserve(lib, lib->count + 1);
        lib->entries[lib->count++] = e;
    }
    closedir(dp);
}

static int g_sort_mode = LIB_SORT_ARTIST;

static int entry_cmp(const void *pa, const void *pb)
{
    const SongEntry *a = pa, *b = pb;
    int c = 0;
    switch (g_sort_mode) {
    case LIB_SORT_TITLE:
        c = strcasecmp(a->title, b->title);
        if (!c) c = strcasecmp(a->artist, b->artist);
        break;
    case LIB_SORT_LEVEL:
        if (a->playlevel != b->playlevel) {
            if (a->playlevel < 0) return 1;
            if (b->playlevel < 0) return -1;
            return a->playlevel < b->playlevel ? -1 : 1;
        }
        c = strcasecmp(a->title, b->title);
        break;
    default:   /* LIB_SORT_ARTIST */
        c = strcasecmp(a->artist, b->artist);
        if (!c) c = strcasecmp(a->title, b->title);
        break;
    }
    if (c) return c;
    return strcmp(a->path, b->path);
}

void library_sort(Library *lib, int mode)
{
    if (!lib || lib->count < 2) return;
    if (mode < 0 || mode > LIB_SORT_LEVEL) mode = LIB_SORT_ARTIST;
    g_sort_mode = mode;
    qsort(lib->entries, (size_t)lib->count, sizeof(SongEntry), entry_cmp);
}

static void library_build_groups(Library *lib);

int library_scan(Library *lib, const char *root)
{
    memset(lib, 0, sizeof(*lib));
    cache_load();
    DIR *dp = opendir(root);
    if (!dp) return 0;
    closedir(dp);
    /* 末尾スラッシュを取り除いたルートで相対パスを計算する */
    char rootbuf[LIB_PATH_LEN];
    snprintf(rootbuf, sizeof(rootbuf), "%s", root);
    size_t rl = strlen(rootbuf);
    while (rl > 1 && rootbuf[rl - 1] == '/') rootbuf[--rl] = '\0';
    scan_walk(lib, rootbuf, rootbuf, 0);
    library_sort(lib, LIB_SORT_ARTIST);
    library_build_groups(lib);
    return 1;
}

void library_free(Library *lib)
{
    free(lib->entries);
    lib->entries = NULL;
    lib->count = 0;
    lib->cap = 0;
    free(lib->groups);
    lib->groups = NULL;
    lib->group_count = 0;
    lib->group_cap = 0;
}

/* 動画ファイル名かどうか（ブリッジ側 find_thumbnail と同じ拡張子表） */
static int name_is_movie_lib(const char *name)
{
    static const char *exts[] = {
        ".mpg", ".mpeg", ".m1v", ".m2v", ".mp4",
        ".avi", ".wmv", ".mov", ".webm", NULL
    };
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    for (int i = 0; exts[i]; i++)
        if (strcasecmp(dot, exts[i]) == 0) return 1;
    return 0;
}

/* 静止画サムネイル候補をパース結果から計算する。選定規則は
 * ブリッジ側 find_thumbnail と同一（土台 BGA の約40%位置から
 * 前後フォールバック、無ければ #STAGEFILE）。表示側が同じ
 * 選定のために再パースする二重コスト（実測で全件約8.6秒）を
 * 無くすため、enrich のパース結果を共有する */
static void enrich_thumb(SongEntry *e, BmsChart *c)
{
    e->thumb_path[0] = '\0';
    int cand[64], nc = 0;
    for (int i = 0; i < c->bga_count && nc < 64; i++) {
        if (c->bga[i].kind != BMS_BGA_BASE) continue;
        const char *name = c->bmp_name[c->bga[i].bmp];
        if (!name || !name[0] || name_is_movie_lib(name)) continue;
        cand[nc++] = i;
    }
    int start = nc > 0 ? (int)(nc * 0.4) : 0;
    for (int k = 0; k < nc; k++) {
        int idx = k == 0 ? start
                : (k % 2 == 1 ? start + (k + 1) / 2 : start - k / 2);
        if (idx < 0 || idx >= nc) continue;
        const char *name = c->bmp_name[c->bga[cand[idx]].bmp];
        char path[LIB_PATH_LEN];
        snprintf(path, sizeof(path), "%s/%s", c->dir, name);
        struct stat st;
        if (stat(path, &st) == 0) {
            snprintf(e->thumb_path, sizeof(e->thumb_path), "%s", path);
            return;
        }
    }
    if (c->stagefile[0]) {
        char path[LIB_PATH_LEN];
        snprintf(path, sizeof(path), "%s/%s", c->dir, c->stagefile);
        struct stat st;
        if (stat(path, &st) == 0)
            snprintf(e->thumb_path, sizeof(e->thumb_path), "%s", path);
    }
}

int library_enrich(Library *lib)
{
    int ok = 0;
    char err[256];
    for (int i = 0; i < lib->count; i++) {
        SongEntry *e = &lib->entries[i];
        if (e->from_cache) {
            if (e->parsed) ok++;
            continue;
        }
        BmsChart *c = chart_load(e->path, err, sizeof err);
        if (!c) { e->parsed = 0; continue; }
        e->parsed = 1;
        enrich_thumb(e, c);
        /* 土台 BGA の有無（選曲 ZIDOEIZO チップ用）。判定条件は
         * ブリッジ側 chart_has_base_bga_loaded と同一: 土台
         * イベントが実在ファイルを参照しているか（動画含む） */
        e->has_base_bga = 0;
        for (int k = 0; k < c->bga_count; k++) {
            if (c->bga[k].kind != BMS_BGA_BASE) continue;
            const char *name = c->bmp_name[c->bga[k].bmp];
            if (!name || !name[0]) continue;
            char path[LIB_PATH_LEN];
            snprintf(path, sizeof(path), "%s/%s", c->dir, name);
            struct stat st;
            if (stat(path, &st) == 0) { e->has_base_bga = 1; break; }
        }
        e->difficulty = c->difficulty;
        snprintf(e->chart_name, sizeof(e->chart_name), "%s", c->chart_name);
        e->key_mode = c->key_mode;
        e->lane_count = c->lane_count;
        e->player = c->player;
        e->total_notes = c->note_count;
        e->duration_ms = c->duration_ms;
        /* bmson はヘッダ軽走査（BMSテキスト前提）でメタデータが取れず
         * タイトルがファイル名のままになるため、パース結果から補う。
         * bmson の文字列は UTF-8 のまま格納されているので変換しない */
        const char *dot = strrchr(e->path, '.');
        if (dot && strcasecmp(dot, ".bmson") == 0) {
            if (c->title[0]) {
                snprintf(e->title, sizeof(e->title), "%s", c->title);
                e->has_info = 1;
            }
            if (c->artist[0])
                snprintf(e->artist, sizeof(e->artist), "%s", c->artist);
            if (c->genre[0])
                snprintf(e->genre, sizeof(e->genre), "%s", c->genre);
            if (e->playlevel < 0) e->playlevel = c->playlevel;
            if (e->bpm <= 0) e->bpm = c->bpm;
        }
        ok++;
        bms_free(c);
    }
    cache_save(lib);
    return ok;
}

const SongEntry *library_at(const Library *lib, int idx)
{
    if (!lib || idx < 0 || idx >= lib->count) return NULL;
    return &lib->entries[idx];
}

const SongEntry *library_find(const Library *lib, const char *path)
{
    if (!lib || !path) return NULL;
    for (int i = 0; i < lib->count; i++)
        if (strcmp(lib->entries[i].path, path) == 0) return &lib->entries[i];
    return NULL;
}

/* ------------------------------------------------------------------ */
/* フォルダグループ（階層）                                             */
/* ------------------------------------------------------------------ */

const char *library_group_parent(const char *rel, char *out, size_t out_size)
{
    if (!rel || !out || out_size == 0) return out;
    const char *slash = strrchr(rel, '/');
    if (!slash) {
        snprintf(out, out_size, "%s", "");
    } else {
        size_t n = (size_t)(slash - rel);
        if (n >= out_size) n = out_size - 1;
        memcpy(out, rel, n);
        out[n] = '\0';
    }
    return out;
}

static void group_reserve(Library *lib, int need)
{
    if (need <= lib->group_cap) return;
    int cap = lib->group_cap ? lib->group_cap : 32;
    while (cap < need) cap *= 2;
    lib->groups = xrealloc(lib->groups, (size_t)cap * sizeof(LibGroup));
    lib->group_cap = cap;
}

/* rel が未登録なら追加する。登録済みなら何もしない */
static void group_add(Library *lib, const char *rel)
{
    for (int i = 0; i < lib->group_count; i++)
        if (strcmp(lib->groups[i].rel, rel) == 0) return;
    group_reserve(lib, lib->group_count + 1);
    LibGroup *g = &lib->groups[lib->group_count++];
    memset(g, 0, sizeof(*g));
    snprintf(g->rel, sizeof(g->rel), "%s", rel);
}

static int group_cmp(const void *pa, const void *pb)
{
    return strcmp(((const LibGroup *)pa)->rel, ((const LibGroup *)pb)->rel);
}

/* folder が rel の配下（rel 自身を含む）かどうか */
static int folder_within(const char *folder, const char *rel)
{
    if (rel[0] == '\0') return 1;
    size_t n = strlen(rel);
    return strncmp(folder, rel, n) == 0 &&
           (folder[n] == '\0' || folder[n] == '/');
}

static void library_build_groups(Library *lib)
{
    free(lib->groups);
    lib->groups = NULL;
    lib->group_count = 0;
    lib->group_cap = 0;

    group_add(lib, "");
    for (int i = 0; i < lib->count; i++) {
        /* エントリのフォルダと、その祖先をすべて登録する */
        char rel[LIB_PATH_LEN];
        snprintf(rel, sizeof(rel), "%s", lib->entries[i].folder);
        for (;;) {
            group_add(lib, rel);
            if (rel[0] == '\0') break;
            char parent[LIB_PATH_LEN];
            library_group_parent(rel, parent, sizeof(parent));
            snprintf(rel, sizeof(rel), "%s", parent);
        }
    }
    qsort(lib->groups, (size_t)lib->group_count, sizeof(LibGroup),
          group_cmp);

    for (int gi = 0; gi < lib->group_count; gi++) {
        LibGroup *g = &lib->groups[gi];
        /* 表示名: 末尾要素。フォルダ名はファイルシステム由来なので
         * UTF-8 ならそのまま、SJIS バイト列なら変換する */
        if (g->rel[0] == '\0') {
            g->name[0] = '\0';
            g->depth = 0;
        } else {
            const char *slash = strrchr(g->rel, '/');
            const char *base = slash ? slash + 1 : g->rel;
            folder_display_name(base, g->name, sizeof(g->name));
            g->depth = 1;
            for (const char *p = g->rel; *p; p++)
                if (*p == '/') g->depth++;
        }
        for (int i = 0; i < lib->count; i++) {
            const char *f = lib->entries[i].folder;
            if (strcmp(f, g->rel) == 0) g->chart_count++;
            if (folder_within(f, g->rel)) g->total_charts++;
        }
        for (int gj = 0; gj < lib->group_count; gj++) {
            if (gj == gi) continue;
            char pj[LIB_PATH_LEN];
            library_group_parent(lib->groups[gj].rel, pj, sizeof(pj));
            if (strcmp(pj, g->rel) == 0) g->subfolder_count++;
        }
    }
}

int library_group_count(const Library *lib)
{
    return lib ? lib->group_count : 0;
}

const LibGroup *library_group_at(const Library *lib, int idx)
{
    if (!lib || idx < 0 || idx >= lib->group_count) return NULL;
    return &lib->groups[idx];
}

const LibGroup *library_group_find(const Library *lib, const char *rel)
{
    if (!lib || !rel) return NULL;
    for (int i = 0; i < lib->group_count; i++)
        if (strcmp(lib->groups[i].rel, rel) == 0) return &lib->groups[i];
    return NULL;
}

int library_group_entries(const Library *lib, const char *rel,
                          int recursive, int *out_indices, int max)
{
    if (!lib || !rel) return 0;
    int total = 0;
    for (int i = 0; i < lib->count; i++) {
        const char *f = lib->entries[i].folder;
        int hit = recursive ? folder_within(f, rel)
                            : strcmp(f, rel) == 0;
        if (!hit) continue;
        if (out_indices && total < max) out_indices[total] = i;
        total++;
    }
    return total;
}
