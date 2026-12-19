/*
 * pathutil.c - pathutil.h の実装（ラウンドAP：大文字小文字フォールバック、
 * ラウンドAQ：Shift_JIS 定義名→UTF-8 実ファイルのフォールバック）。
 */

/* -std=c99 では POSIX 宣言が隠れるため（sound.c と同じ作法） */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1

#include "pathutil.h"
#include "sjis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <SDL.h>

/* ディレクトリ一覧キャッシュの上限（譜面フォルダ＋素材サブフォルダ
 * 程度を想定。超えたら古いものから捨てる） */
#define DIR_CACHE_MAX 16
/* 解決済みペア（定義パス→実パス）のキャッシュ上限 */
#define PAIR_CACHE_MAX 512

typedef struct {
    char *dir;        /* ディレクトリ部（末尾の '/' を含まない） */
    char **names;     /* そのディレクトリ内のエントリ名一覧 */
    int count;
} DirList;

typedef struct {
    char *from;       /* 定義パス */
    char *to;         /* 実パス */
} Pair;

static DirList g_dirs[DIR_CACHE_MAX];
static int g_dir_count = 0;
static Pair g_pairs[PAIR_CACHE_MAX];
static int g_pair_count = 0;
static int g_fallback_count = 0;
static SDL_mutex *g_lock = NULL;
static SDL_SpinLock g_lock_init = 0;

static void lock(void)
{
    /* 遅延初期化の競合防止: 生成はスピンロックで直列化する
     * （初回同時呼び出しで別々のミューテックスを掴まない） */
    if (!g_lock) {
        SDL_AtomicLock(&g_lock_init);
        if (!g_lock) g_lock = SDL_CreateMutex();
        SDL_AtomicUnlock(&g_lock_init);
    }
    if (g_lock) SDL_LockMutex(g_lock);
}

static void unlock(void)
{
    if (g_lock) SDL_UnlockMutex(g_lock);
}

static int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

/* ASCII 英字だけを畳むバイト比較（名前の長さも一致すること）。
 * 日本語ファイル名（Shift-JIS/UTF-8）のバイト列は英字範囲以外
 * 一致しなければならず、実質「英字部分の大文字小文字だけが違う」
 * 名前同士だけが一致する */
static int name_equal_ci(const char *a, const char *b)
{
    size_t i;
    for (i = 0; a[i] && b[i]; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca == cb) continue;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return a[i] == b[i];
}

/* 入力が厳密な UTF-8（RFC 3629：過長形式・サロゲート・U+10FFFF超を
 * 拒否）であり、かつ非ASCIIバイトを含む場合に 1 を返す。
 * その場合は既に UTF-8 の定義名なので、Shift_JIS として読み替える
 * ことはしない（完全一致で見つからなければ不在扱い）。
 * Shift_JIS のバイト列は UTF-8 として不正になることがほとんどだが、
 * 3バイト UTF-8 と見まがう並びもありうるため、ここで区別する */
static int is_utf8_with_non_ascii(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    int non_ascii = 0;
    while (*p) {
        unsigned char c = *p;
        if (c < 0x80) { p++; continue; }
        non_ascii = 1;
        unsigned int cp;
        int n;
        if (c >= 0xC2 && c <= 0xDF) { cp = c & 0x1F; n = 1; }
        else if (c >= 0xE0 && c <= 0xEF) { cp = c & 0x0F; n = 2; }
        else if (c >= 0xF0 && c <= 0xF4) { cp = c & 0x07; n = 3; }
        else return 0;  /* 0x80-0xC1, 0xF5-0xFF は UTF-8 の先頭にならない */
        for (int i = 1; i <= n; i++) {
            if ((p[i] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) ||
            (n == 3 && cp < 0x10000) || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return 0;  /* 過長形式・サロゲート・範囲外 */
        p += n + 1;
    }
    return non_ascii;
}

/* Shift_JIS バイト列 in を UTF-8 に厳密に変換して out に書く。
 * sjis_to_utf8() と違い、変換できないバイト列（不正なリード・
 * トレイル、途中で切れた2バイト、テーブルに無いコード）や
 * out に収まらない場合は '?' 置換をせず 0 を返す（ファイル名の
 * 解決では、推測で別名を作ってはいけないため）。
 * 全て変換できれば 1 を返す。CP932 は全て BMP なので UTF-8 は
 * 最大3バイトだが、念のため4バイトも扱う。 */
static int sjis_to_utf8_strict(const char *in, char *out, size_t out_cap)
{
    if (out_cap == 0) return 0;
    const unsigned char *p = (const unsigned char *)in;
    size_t o = 0;
    while (*p) {
        unsigned char c = *p;
        unsigned int cp;
        size_t adv;
        if (c < 0x80) {
            cp = c;
            adv = 1;
        } else if (c >= 0xA1 && c <= 0xDF) {
            int u = sjis_lookup(c);
            if (u < 0) return 0;
            cp = (unsigned int)u;
            adv = 1;
        } else if ((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) {
            if (!p[1]) return 0;  /* 途中で切れた2バイト */
            int u = sjis_lookup(((unsigned int)c << 8) | p[1]);
            if (u < 0) return 0;
            cp = (unsigned int)u;
            adv = 2;
        } else {
            return 0;  /* 0x80, 0xA0, 0xFD-0xFF は SJIS に無い */
        }
        char tmp[4];
        size_t need;
        if (cp < 0x80) {
            tmp[0] = (char)cp;
            need = 1;
        } else if (cp < 0x800) {
            tmp[0] = (char)(0xC0 | (cp >> 6));
            tmp[1] = (char)(0x80 | (cp & 0x3F));
            need = 2;
        } else if (cp < 0x10000) {
            tmp[0] = (char)(0xE0 | (cp >> 12));
            tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[2] = (char)(0x80 | (cp & 0x3F));
            need = 3;
        } else {
            tmp[0] = (char)(0xF0 | (cp >> 18));
            tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
            tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[3] = (char)(0x80 | (cp & 0x3F));
            need = 4;
        }
        if (o + need >= out_cap) return 0;
        memcpy(out + o, tmp, need);
        o += need;
        p += adv;
    }
    out[o] = '\0';
    return 1;
}

static void dir_list_free(DirList *dl)
{
    for (int i = 0; i < dl->count; i++) free(dl->names[i]);
    free(dl->names);
    free(dl->dir);
    dl->names = NULL;
    dl->dir = NULL;
    dl->count = 0;
}

/* ディレクトリ一覧を取得する（キャッシュ済みならそれを返す）。
 * 呼び出し側は g_lock を保持していること */
static DirList *dir_list_get(const char *dir)
{
    for (int i = 0; i < g_dir_count; i++)
        if (strcmp(g_dirs[i].dir, dir) == 0) return &g_dirs[i];

    DIR *d = opendir(dir[0] ? dir : ".");
    if (!d) return NULL;

    if (g_dir_count >= DIR_CACHE_MAX) {
        dir_list_free(&g_dirs[0]);
        memmove(&g_dirs[0], &g_dirs[1],
                sizeof(DirList) * (DIR_CACHE_MAX - 1));
        g_dir_count = DIR_CACHE_MAX - 1;
    }
    DirList *dl = &g_dirs[g_dir_count];
    memset(dl, 0, sizeof(*dl));
    dl->dir = strdup(dir);
    int cap = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        if (dl->count >= cap) {
            cap = cap ? cap * 2 : 64;
            char **nn = realloc(dl->names, sizeof(char *) * (size_t)cap);
            if (!nn) break;
            dl->names = nn;
        }
        dl->names[dl->count] = strdup(ent->d_name);
        if (!dl->names[dl->count]) break;
        dl->count++;
    }
    closedir(d);
    if (!dl->dir) { dir_list_free(dl); return NULL; }
    g_dir_count++;
    return dl;
}

int path_resolve_ci(const char *path, char *out, size_t out_size)
{
    if (!path || !out || out_size == 0) return 0;
    if (strlen(path) + 1 > out_size) return 0;
    strcpy(out, path);

    /* 完全一致が存在すれば従来どおり（最速経路。stat 1回のみ） */
    if (file_exists(path)) return 1;

    lock();

    /* 解決済みペアの再利用（ログもカウンタも初回だけ） */
    for (int i = 0; i < g_pair_count; i++) {
        if (strcmp(g_pairs[i].from, path) == 0) {
            if (strlen(g_pairs[i].to) + 1 > out_size) {
                unlock();
                return 0;   /* 収まらないのに成功を返さない */
            }
            strcpy(out, g_pairs[i].to);
            unlock();
            return 2;
        }
    }

    int result = 0;
    /* ディレクトリ部とファイル名部に分ける（最後の '/' 基準。
     * 素材名にサブフォルダが含まれる場合も、その階層の一覧を見る） */
    const char *slash = strrchr(path, '/');
    char dirbuf[1024];
    const char *base = path;
    const char *dir = ".";
    if (slash) {
        size_t dlen = (size_t)(slash - path);
        if (dlen == 0) dlen = 1;    /* ルート直下 */
        if (dlen < sizeof(dirbuf)) {
            memcpy(dirbuf, path, dlen);
            dirbuf[dlen] = '\0';
            dir = dirbuf;
            base = slash + 1;
        }
    }
    if (base[0]) {
        DirList *dl = dir_list_get(dir);
        if (dl) {
            /* 候補1: 定義名そのもの（ASCII大文字小文字フォールバック）。
             * 候補2: 定義名を Shift_JIS として UTF-8 に変換したもの
             * （ラウンドAQ。変換できない・既にUTF-8・非ASCII無しなら
             * 候補2は無し）。どちらも同じディレクトリ一覧キャッシュ
             * を使い、ファイルごとの全走査はしない */
            char converted[3600];  /* SJIS 2バイト→UTF-8 3バイトが最大 */
            const char *cand2 = NULL;
            int has_high = 0;
            for (const char *q = base; *q; q++)
                if ((unsigned char)*q >= 0x80) { has_high = 1; break; }
            if (has_high && !is_utf8_with_non_ascii(base) &&
                sjis_to_utf8_strict(base, converted, sizeof(converted)))
                cand2 = converted;
            const char *cands[2] = { base, cand2 };
            for (int k = 0; k < 2 && !result; k++) {
                const char *cand = cands[k];
                if (!cand) continue;
                for (int i = 0; i < dl->count; i++) {
                    if (!name_equal_ci(dl->names[i], cand)) continue;
                    /* 実パスを組み立てる */
                    char actual[1200];
                    if (slash)
                        snprintf(actual, sizeof(actual), "%s/%s", dir, dl->names[i]);
                    else
                        snprintf(actual, sizeof(actual), "%s", dl->names[i]);
                    if (strlen(actual) + 1 > out_size) break;
                    strcpy(out, actual);
                    /* ペアをキャッシュし、ログとカウンタは初回だけ */
                    if (g_pair_count < PAIR_CACHE_MAX) {
                        char *from_copy = strdup(path);
                        char *to_copy = strdup(actual);
                        if (from_copy && to_copy) {
                            g_pairs[g_pair_count].from = from_copy;
                            g_pairs[g_pair_count].to = to_copy;
                            g_pair_count++;
                        } else {
                            free(from_copy);
                            free(to_copy);
                        }
                    }
                    g_fallback_count++;
                    if (k == 0)
                        SDL_Log("path: case differs: '%s' -> '%s'", path, actual);
                    else
                        SDL_Log("path: sjis name: '%s' -> '%s'", path, actual);
                    result = 2;
                    break;
                }
            }
        }
    }
    unlock();
    return result;
}

/* ------------------------------------------------------------------ */
/* 親フォルダフォールバック（sabun 形式の差分譜面対応）              */
/* ------------------------------------------------------------------ */

static Pair g_parent_pairs[PAIR_CACHE_MAX];
static int g_parent_pair_count = 0;
static int g_parent_count = 0;

/* dir の末尾要素を取り除いた親ディレクトリを out に書く。
 * 親が作れない（要素が1つだけ、ルート等）場合は 0 */
static int parent_dir_of(const char *dir, char *out, size_t cap)
{
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/') n--;   /* 末尾の '/' を除く */
    const char *slash = NULL;
    for (size_t i = 0; i < n; i++)
        if (dir[i] == '/') slash = dir + i;
    if (!slash) return 0;
    size_t plen = (size_t)(slash - dir);
    if (plen == 0) plen = 1;                  /* ルート直下 → "/" */
    if (plen + 1 > cap) return 0;
    memcpy(out, dir, plen);
    out[plen] = '\0';
    if (strcmp(out, dir) == 0) return 0;      /* 進まない場合は止める */
    return 1;
}

/* name の拡張子が .wav/.ogg（大小文字不問）なら、もう一方へ差し替えた
 * 名前を out に書いて 1 を返す。それ以外は 0（ローダー側の差し替え
 * 規則に揃えたもの） */
static int swap_audio_ext(const char *name, char *out, size_t cap)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    const char *slash = strrchr(name, '/');
    if (slash && dot < slash) return 0;      /* 拡張子は末尾要素内のみ */
    const char *rep = NULL;
    if (strcasecmp(dot, ".wav") == 0) rep = ".ogg";
    else if (strcasecmp(dot, ".ogg") == 0) rep = ".wav";
    if (!rep) return 0;
    size_t head = (size_t)(dot - name);
    if (head + strlen(rep) + 1 > cap) return 0;
    memcpy(out, name, head);
    strcpy(out + head, rep);
    return 1;
}

int path_resolve_parent(const char *path, const char *dir,
                        char *out, size_t out_size)
{
    if (!path || !dir || !out || out_size == 0) return 0;
    if (strlen(path) + 1 > out_size) return 0;
    strcpy(out, path);

    /* path は dir + '/' + 相対名 の形であること（呼び出し側の契約） */
    size_t dlen = strlen(dir);
    while (dlen > 1 && dir[dlen - 1] == '/') dlen--;
    if (strncmp(path, dir, dlen) != 0 || path[dlen] != '/') return 0;
    const char *rel = path + dlen + 1;
    if (!rel[0]) return 0;

    /* 解決済みペアの再利用（ログもカウンタも初回だけ） */
    lock();
    for (int i = 0; i < g_parent_pair_count; i++) {
        if (strcmp(g_parent_pairs[i].from, path) == 0) {
            if (strlen(g_parent_pairs[i].to) + 1 > out_size) {
                unlock();
                return 0;   /* 収まらないのに成功を返さない */
            }
            strcpy(out, g_parent_pairs[i].to);
            unlock();
            return 1;
        }
    }
    unlock();

    char curdir[1024];
    if (dlen + 1 > sizeof(curdir)) return 0;
    memcpy(curdir, dir, dlen);
    curdir[dlen] = '\0';

    /* 親→祖父の順に最大2階層。近い階層を優先する */
    for (int level = 0; level < 2; level++) {
        char parent[1024];
        if (!parent_dir_of(curdir, parent, sizeof(parent))) break;
        char cand[1200], cand_swap[1200];
        const char *cands[2];
        int nc = 0;
        if (snprintf(cand, sizeof(cand), "%s/%s", parent, rel) <
                (int)sizeof(cand))
            cands[nc++] = cand;
        if (nc > 0 && swap_audio_ext(cand, cand_swap, sizeof(cand_swap)))
            cands[nc++] = cand_swap;
        for (int k = 0; k < nc; k++) {
            char resolved[1200];
            if (path_resolve_ci(cands[k], resolved, sizeof(resolved)) == 0)
                continue;
            if (strlen(resolved) + 1 > out_size) return 0;
            strcpy(out, resolved);
            lock();
            if (g_parent_pair_count < PAIR_CACHE_MAX) {
                char *from_copy = strdup(path);
                char *to_copy = strdup(resolved);
                if (from_copy && to_copy) {
                    g_parent_pairs[g_parent_pair_count].from = from_copy;
                    g_parent_pairs[g_parent_pair_count].to = to_copy;
                    g_parent_pair_count++;
                } else {
                    free(from_copy);
                    free(to_copy);
                }
            }
            g_parent_count++;
            unlock();
            SDL_Log("path: parent dir: '%s' -> '%s'", path, resolved);
            return 1;
        }
        strcpy(curdir, parent);
    }
    return 0;
}

int path_resolve_parent_fallback_count(void)
{
    lock();
    int n = g_parent_count;
    unlock();
    return n;
}

int path_resolve_ci_fallback_count(void)
{
    lock();
    int n = g_fallback_count;
    unlock();
    return n;
}

void path_resolve_ci_cache_clear(void)
{
    lock();
    for (int i = 0; i < g_dir_count; i++) dir_list_free(&g_dirs[i]);
    g_dir_count = 0;
    for (int i = 0; i < g_pair_count; i++) {
        free(g_pairs[i].from);
        free(g_pairs[i].to);
    }
    g_pair_count = 0;
    g_fallback_count = 0;
    for (int i = 0; i < g_parent_pair_count; i++) {
        free(g_parent_pairs[i].from);
        free(g_parent_pairs[i].to);
    }
    g_parent_pair_count = 0;
    g_parent_count = 0;
    unlock();
}
