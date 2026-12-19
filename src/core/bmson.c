/*
 * bmson.c - bmson パーサー実装。方針は bmson.h のコメント参照。
 *
 * tick→ms 換算: bmson の y / duration は「四分音符 = resolution tick」
 * の絶対 tick 座標。BPM 変更と STOP を織り込んだ時刻は、BMS と同じ
 * 意味論（その位置のノート → BPM 適用 → STOP 換算）でブレーク
 * ポイント表を作り、任意の y を引けるようにする。
 */

#include "bmson.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) { fprintf(stderr, "bmson: out of memory\n"); exit(1); }
    return q;
}

#define PUSH(arr, cnt, cap, item)                                       \
    do {                                                                \
        if ((cnt) >= (cap)) {                                           \
            (cap) = (cap) ? (cap) * 2 : 64;                             \
            (arr) = xrealloc((arr), (size_t)(cap) * sizeof(*(arr)));    \
        }                                                               \
        (arr)[(cnt)++] = (item);                                        \
    } while (0)

/* ------------------------------------------------------------------ */
/* 最小 JSON パーサ（DOM 型、自前実装。依存追加なし）                  */
/* ------------------------------------------------------------------ */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct Json Json;
struct Json {
    JType  type;
    double num;         /* J_NUM / J_BOOL */
    char  *str;         /* J_STR（所有権あり） */
    Json **items;       /* J_ARR: 要素列 / J_OBJ: 値列 */
    char **keys;        /* J_OBJ: キー列（items と並行） */
    int    count;
};

typedef struct {
    const char *p;
    int         failed;
    int         depth;   /* 入れ子深度（スタック枯渇防止に上限あり） */
} JParser;

#define JS_MAX_DEPTH 128

static void json_free(Json *j)
{
    if (!j) return;
    free(j->str);
    for (int i = 0; i < j->count; i++) {
        json_free(j->items[i]);
        if (j->keys) free(j->keys[i]);
    }
    free(j->items);
    free(j->keys);
    free(j);
}

static Json *json_new(JType t)
{
    Json *j = calloc(1, sizeof(Json));
    if (j) j->type = t;
    return j;
}

static void js_skip_ws(JParser *ps)
{
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')
        ps->p++;
}

/* UTF-8 へ 1 コードポイント書き出す。戻り値は書いたバイト数 */
static int utf8_put(char *out, unsigned cp)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int hex4(const char *s)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

/* 文字列リテラルをパースし、エスケープ解除済みの新規文字列を返す */
static char *js_parse_string_raw(JParser *ps)
{
    if (*ps->p != '"') { ps->failed = 1; return NULL; }
    ps->p++;
    /* 小容量から倍増する（以前はファイル残量まるごとを確保して
     * いたため、キー文字列の数だけ巨大確保が積み上がった） */
    size_t cap = 64;
    char *out = xrealloc(NULL, cap);
    size_t n = 0;
    while (*ps->p && *ps->p != '"') {
        if (n + 8 >= cap) {   /* 1文字の最大出力（UTF-8 4バイト）＋終端 */
            cap *= 2;
            out = xrealloc(out, cap);
        }
        unsigned char c = (unsigned char)*ps->p;
        if (c == '\\') {
            ps->p++;
            char e = *ps->p;
            if (e == '\0') { ps->failed = 1; break; }
            ps->p++;
            switch (e) {
            case '"':  out[n++] = '"';  break;
            case '\\': out[n++] = '\\'; break;
            case '/':  out[n++] = '/';  break;
            case 'b':  out[n++] = '\b'; break;
            case 'f':  out[n++] = '\f'; break;
            case 'n':  out[n++] = '\n'; break;
            case 'r':  out[n++] = '\r'; break;
            case 't':  out[n++] = '\t'; break;
            case 'u': {
                int cp = hex4(ps->p);
                if (cp < 0) { ps->failed = 1; free(out); return NULL; }
                ps->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF &&
                    ps->p[0] == '\\' && ps->p[1] == 'u') {
                    int lo = hex4(ps->p + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        ps->p += 6;
                    }
                }
                n += (size_t)utf8_put(out + n, (unsigned)cp);
                break;
            }
            default: ps->failed = 1; free(out); return NULL;
            }
        } else {
            out[n++] = (char)c;
            ps->p++;
        }
    }
    if (*ps->p != '"') { ps->failed = 1; free(out); return NULL; }
    ps->p++;
    out[n] = '\0';
    /* 実長まで縮める（失敗しても元の確保のまま使える） */
    char *shrunk = realloc(out, n + 1);
    return shrunk ? shrunk : out;
}

static Json *js_parse_value(JParser *ps);

static Json *js_parse_array(JParser *ps)
{
    Json *j = json_new(J_ARR);
    if (!j) { ps->failed = 1; return NULL; }
    ps->p++;   /* '[' */
    js_skip_ws(ps);
    if (*ps->p == ']') { ps->p++; return j; }
    int cap = 0;
    for (;;) {
        Json *v = js_parse_value(ps);
        if (ps->failed) { json_free(j); return NULL; }
        if (j->count >= cap) {
            cap = cap ? cap * 2 : 16;
            j->items = xrealloc(j->items, sizeof(Json *) * (size_t)cap);
        }
        j->items[j->count++] = v;
        js_skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == ']') { ps->p++; return j; }
        ps->failed = 1;
        json_free(j);
        return NULL;
    }
}

static Json *js_parse_object(JParser *ps)
{
    Json *j = json_new(J_OBJ);
    if (!j) { ps->failed = 1; return NULL; }
    ps->p++;   /* '{' */
    js_skip_ws(ps);
    if (*ps->p == '}') { ps->p++; return j; }
    int cap = 0;
    for (;;) {
        js_skip_ws(ps);
        char *key = js_parse_string_raw(ps);
        if (ps->failed || !key) { json_free(j); return NULL; }
        js_skip_ws(ps);
        if (*ps->p != ':') { free(key); ps->failed = 1; json_free(j); return NULL; }
        ps->p++;
        Json *v = js_parse_value(ps);
        if (ps->failed) { free(key); json_free(j); return NULL; }
        if (j->count >= cap) {
            cap = cap ? cap * 2 : 16;
            j->items = xrealloc(j->items, sizeof(Json *) * (size_t)cap);
            j->keys  = xrealloc(j->keys,  sizeof(char *) * (size_t)cap);
        }
        j->keys[j->count] = key;
        j->items[j->count] = v;
        j->count++;
        js_skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == '}') { ps->p++; return j; }
        ps->failed = 1;
        json_free(j);
        return NULL;
    }
}

static Json *js_parse_value(JParser *ps)
{
    js_skip_ws(ps);
    char c = *ps->p;
    if (c == '{' || c == '[') {
        if (ps->depth >= JS_MAX_DEPTH) { ps->failed = 1; return NULL; }
        ps->depth++;
        Json *j = (c == '{') ? js_parse_object(ps) : js_parse_array(ps);
        ps->depth--;
        return j;
    }
    if (c == '"') {
        Json *j = json_new(J_STR);
        if (!j) { ps->failed = 1; return NULL; }
        j->str = js_parse_string_raw(ps);
        if (ps->failed) { json_free(j); return NULL; }
        return j;
    }
    if (c == 't' && strncmp(ps->p, "true", 4) == 0) {
        Json *j = json_new(J_BOOL);
        if (!j) { ps->failed = 1; return NULL; }
        j->num = 1; ps->p += 4; return j;
    }
    if (c == 'f' && strncmp(ps->p, "false", 5) == 0) {
        Json *j = json_new(J_BOOL);
        if (!j) { ps->failed = 1; return NULL; }
        j->num = 0; ps->p += 5; return j;
    }
    if (c == 'n' && strncmp(ps->p, "null", 4) == 0) {
        Json *j = json_new(J_NULL);
        if (!j) ps->failed = 1;
        ps->p += 4; return j;
    }
    char *end = NULL;
    double v = strtod(ps->p, &end);
    /* JSON に無い NaN / Inf 表記や桁あふれは数値として受けない
     * （後段の <= 0 チェックを NaN が素通りして時刻が壊れるため） */
    if (end == ps->p || !isfinite(v)) { ps->failed = 1; return NULL; }
    ps->p = end;
    Json *j = json_new(J_NUM);
    if (!j) { ps->failed = 1; return NULL; }
    j->num = v;
    return j;
}

/* ---- DOM アクセサ ---- */

static const Json *jobj_get(const Json *j, const char *key)
{
    if (!j || j->type != J_OBJ) return NULL;
    for (int i = 0; i < j->count; i++)
        if (strcmp(j->keys[i], key) == 0) return j->items[i];
    return NULL;
}

static const char *jstr(const Json *j, const char *key, const char *def)
{
    const Json *v = jobj_get(j, key);
    return (v && v->type == J_STR) ? v->str : def;
}

static double jnum(const Json *j, const char *key, double def)
{
    const Json *v = jobj_get(j, key);
    return (v && v->type == J_NUM && isfinite(v->num)) ? v->num : def;
}

/* 整数として読む。巨大な有限値の (int) 変換（未定義動作）を避ける */
static int jint(const Json *j, const char *key, int def)
{
    double v = jnum(j, key, (double)def);
    if (v > 1000000000.0) return 1000000000;
    if (v < -1000000000.0) return -1000000000;
    return (int)v;
}

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (!src) src = "";
    size_t len = strlen(src);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* ------------------------------------------------------------------ */
/* tick → ms 変換（ブレークポイント表）                                */
/* ------------------------------------------------------------------ */

typedef struct { double y; double bpm; } BpmEv;
typedef struct { double y; double dur; } StopEv;

static int dblev_cmp(const void *a, const void *b)
{
    double d = ((const BpmEv *)a)->y - ((const BpmEv *)b)->y;
    return d < 0 ? -1 : d > 0 ? 1 : 0;
}
static int stop_cmp(const void *a, const void *b)
{
    double d = ((const StopEv *)a)->y - ((const StopEv *)b)->y;
    return d < 0 ? -1 : d > 0 ? 1 : 0;
}

typedef struct {
    double *y;        /* ブレークポイントの tick（昇順、重複なし） */
    double *time;     /* その tick の絶対時刻（その tick の STOP は未適用。
                         それ以前の STOP は織り込み済み） */
    double *bpm;      /* その tick の BPM イベント適用後の BPM */
    double *stopms;   /* その tick で適用される STOP の長さ (ms)。
                         time[] には含まれないので、y がその tick を
                         過ぎた位置では呼び出し側で加算する */
    int     count;
    double  resolution;
} TimeMap;

static void timemap_build(TimeMap *tm, BpmEv *bpms, int nbpm,
                          StopEv *stops, int nstop,
                          double init_bpm, double resolution)
{
    if (nbpm > 1) qsort(bpms, (size_t)nbpm, sizeof(BpmEv), dblev_cmp);
    if (nstop > 1) qsort(stops, (size_t)nstop, sizeof(StopEv), stop_cmp);

    /* ブレークポイント = {0} ∪ BPM イベントの y ∪ STOP イベントの y */
    int cap = nbpm + nstop + 1;
    tm->y     = xrealloc(NULL, sizeof(double) * (size_t)cap);
    tm->time  = xrealloc(NULL, sizeof(double) * (size_t)cap);
    tm->bpm   = xrealloc(NULL, sizeof(double) * (size_t)cap);
    tm->stopms = xrealloc(NULL, sizeof(double) * (size_t)cap);
    tm->resolution = resolution;
    tm->count = 0;
    {
        int i = 0, k = 0;
        double last = -1.0;
        /* マージ済み走査: 候補 y を小さい順に重複なく拾う */
        for (;;) {
            double cand = -1.0;
            if (tm->count == 0) cand = 0.0;
            else {
                double nb = (i < nbpm) ? bpms[i].y : -1.0;
                double ns = (k < nstop) ? stops[k].y : -1.0;
                if (nb >= 0 && (ns < 0 || nb <= ns)) cand = nb;
                else if (ns >= 0) cand = ns;
                else break;
            }
            while (i < nbpm && bpms[i].y <= cand) i++;
            while (k < nstop && stops[k].y <= cand) k++;
            if (cand == last) continue;
            last = cand;
            tm->y[tm->count++] = cand;
        }
    }

    double cur_time = 0.0, cur_bpm = init_bpm, prev_y = tm->y[0];
    int bi = 0, si = 0;
    for (int idx = 0; idx < tm->count; idx++) {
        double y = tm->y[idx];
        cur_time += (y - prev_y) * 60000.0 / (cur_bpm * resolution);
        prev_y = y;
        tm->time[idx] = cur_time;
        while (bi < nbpm && bpms[bi].y <= y) {
            if (bpms[bi].y == y && bpms[bi].bpm > 0.0) cur_bpm = bpms[bi].bpm;
            bi++;
        }
        tm->bpm[idx] = cur_bpm;
        tm->stopms[idx] = 0.0;
        while (si < nstop && stops[si].y <= y) {
            if (stops[si].y == y) {
                double add = stops[si].dur * 60000.0 / (cur_bpm * resolution);
                tm->stopms[idx] += add;
                cur_time += add;
            }
            si++;
        }
    }
}

static double timemap_at(const TimeMap *tm, double y)
{
    /* y 以下で最大のブレークポイントを二分探索 */
    int lo = 0, hi = tm->count - 1, idx = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (tm->y[mid] <= y) { idx = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    /* その tick ちょうどの位置は STOP 適用前、それを過ぎたら適用後 */
    double base = tm->time[idx] + (y > tm->y[idx] ? tm->stopms[idx] : 0.0);
    return base +
           (y - tm->y[idx]) * 60000.0 / (tm->bpm[idx] * tm->resolution);
}

static void timemap_free(TimeMap *tm)
{
    free(tm->y); free(tm->time); free(tm->bpm); free(tm->stopms);
    tm->y = tm->time = tm->bpm = tm->stopms = NULL;
    tm->count = 0;
}

/* ------------------------------------------------------------------ */
/* キー配置（mode_hint / x → レーン）                                  */
/* ------------------------------------------------------------------ */

/* mode: 5 / 7 / 9 (popn) / 10 / 14。x=0 は BGM として呼び出し側で処理 */
static int bmson_lane_of_x(int mode, int x)
{
    static const int map5[]  = { -1, 0, 1, 2, 3, 4, BMS_LANE_SCRATCH };
    static const int map7[]  = { -1, 0, 1, 2, 3, 4, BMS_LANE_BLACK3,
                                 BMS_LANE_WHITE4, BMS_LANE_SCRATCH };
    static const int map10[] = { -1, 0, 1, 2, 3, 4, BMS_LANE_SCRATCH,
                                 BMS_LANE_2P_WHITE1, BMS_LANE_2P_BLACK1,
                                 BMS_LANE_2P_WHITE2, BMS_LANE_2P_BLACK2,
                                 BMS_LANE_2P_WHITE3, BMS_LANE_2P_SCRATCH };
    static const int map14[] = { -1, 0, 1, 2, 3, 4, BMS_LANE_BLACK3,
                                 BMS_LANE_WHITE4, BMS_LANE_SCRATCH,
                                 BMS_LANE_2P_WHITE1, BMS_LANE_2P_BLACK1,
                                 BMS_LANE_2P_WHITE2, BMS_LANE_2P_BLACK2,
                                 BMS_LANE_2P_WHITE3, BMS_LANE_2P_BLACK3,
                                 BMS_LANE_2P_WHITE4, BMS_LANE_2P_SCRATCH };
    switch (mode) {
    case 5:  return (x >= 0 && x <= 6)  ? map5[x]  : -1;
    case 7:  return (x >= 0 && x <= 8)  ? map7[x]  : -1;
    case 10: return (x >= 0 && x <= 12) ? map10[x] : -1;
    case 14: return (x >= 0 && x <= 16) ? map14[x] : -1;
    case 9:  return (x >= 1 && x <= 9)  ? x - 1    : -1;  /* popn-9k */
    default: return -1;
    }
}

static int bmson_lane_count(int mode)
{
    switch (mode) {
    case 5:  return 6;
    case 7:  return 8;
    case 9:  return 9;
    case 10: return 12;
    case 14: return 16;
    default: return 6;
    }
}

/* ------------------------------------------------------------------ */
/* パース                                                              */
/* ------------------------------------------------------------------ */

static int note_cmp(const void *pa, const void *pb)
{
    const BmsNote *a = pa, *b = pb;
    if (a->time_ms != b->time_ms) return a->time_ms < b->time_ms ? -1 : 1;
    return a->lane - b->lane;
}

static int bgm_cmp(const void *pa, const void *pb)
{
    double d = ((const BmsBgmEvent *)pa)->time_ms - ((const BmsBgmEvent *)pb)->time_ms;
    return d < 0 ? -1 : d > 0 ? 1 : 0;
}

static int bga_cmp(const void *pa, const void *pb)
{
    const BmsBgaEvent *a = pa, *b = pb;
    if (a->time_ms != b->time_ms) return a->time_ms < b->time_ms ? -1 : 1;
    if (a->kind != b->kind) return a->kind - b->kind;
    return a->seq - b->seq;
}

static int dbl_cmp(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0 ? 1 : 0;
}

typedef struct { double y; int x; double l; int cont; } RawNote;
static int rawnote_cmp(const void *pa, const void *pb)
{
    const RawNote *a = pa, *b = pb;
    if (a->y != b->y) return a->y < b->y ? -1 : 1;
    return a->x - b->x;
}

BmsChart *bmson_load(const char *path, char *err, size_t err_size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (err) snprintf(err, err_size, "cannot open: %s", path);
        return NULL;
    }
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 0) fsize = 0;
    /* 譜面 JSON として現実的でない巨大入力は確保前に弾く */
    if (fsize > 128L * 1024 * 1024) {
        fclose(fp);
        if (err) snprintf(err, err_size, "bmson too large: %s", path);
        return NULL;
    }
    char *buf = xrealloc(NULL, (size_t)fsize + 2);
    if (fsize > 0 && fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        fclose(fp); free(buf);
        if (err) snprintf(err, err_size, "read error: %s", path);
        return NULL;
    }
    fclose(fp);
    buf[fsize] = '\0';

    JParser ps = { buf, 0, 0 };
    Json *root = js_parse_value(&ps);
    if (ps.failed || !root || root->type != J_OBJ) {
        json_free(root);
        free(buf);
        if (err) snprintf(err, err_size, "invalid bmson (JSON parse failed): %s", path);
        return NULL;
    }

    BmsChart *c = calloc(1, sizeof(BmsChart));
    if (!c) { json_free(root); free(buf); return NULL; }
    c->player = 1;
    c->bpm = 130.0;
    c->volwav = 100;
    c->lntype = 1;
    c->rank = 2;

    {
        const char *slash = strrchr(path, '/');
        if (slash) {
            size_t n = (size_t)(slash - path);
            if (n >= sizeof(c->dir)) n = sizeof(c->dir) - 1;
            memcpy(c->dir, path, n);
            c->dir[n] = '\0';
        } else {
            snprintf(c->dir, sizeof(c->dir), ".");
        }
    }

    const Json *info = jobj_get(root, "info");
    double resolution = 240.0;
    const char *mode_hint = "";
    if (info && info->type == J_OBJ) {
        copy_str(c->title, sizeof(c->title), jstr(info, "title", ""));
        const char *sub = jstr(info, "subtitle", "");
        if (sub && *sub) {
            size_t used = strlen(c->title);
            if (used + 1 < sizeof(c->title)) {
                c->title[used] = ' ';
                copy_str(c->title + used + 1,
                         sizeof(c->title) - used - 1, sub);
            }
        }
        copy_str(c->artist, sizeof(c->artist), jstr(info, "artist", ""));
        const Json *subs = jobj_get(info, "subartists");
        if (subs && subs->type == J_ARR) {
            for (int i = 0; i < subs->count; i++) {
                if (subs->items[i]->type != J_STR) continue;
                size_t used = strlen(c->artist);
                if (used + 3 < sizeof(c->artist)) {
                    memcpy(c->artist + used, ", ", 2);
                    copy_str(c->artist + used + 2,
                             sizeof(c->artist) - used - 2,
                             subs->items[i]->str);
                }
            }
        }
        copy_str(c->genre, sizeof(c->genre), jstr(info, "genre", ""));
        copy_str(c->stagefile, sizeof(c->stagefile),
                 jstr(info, "eyecatch_image", ""));
        copy_str(c->chart_name, sizeof(c->chart_name),
                 jstr(info, "chart_name", ""));
        copy_str(c->preview, sizeof(c->preview),
                 jstr(info, "preview_music", ""));
        c->bpm = jnum(info, "init_bpm", 130.0);
        if (!(c->bpm > 0.0) || c->bpm > 100000.0) c->bpm = 130.0;
        c->playlevel = jint(info, "level", 0);
        c->total = jnum(info, "total", 0.0);
        if (!(c->total >= 0.0)) c->total = 0.0;
        resolution = jnum(info, "resolution", 240.0);
        if (!(resolution >= 1.0) || resolution > 100000.0)
            resolution = 240.0;
        mode_hint = jstr(info, "mode_hint", "");
    }

    /* ---- BPM / STOP イベント ---- */
    BpmEv *bpms = NULL;   int nbpm = 0, cbpm = 0;
    StopEv *stops = NULL; int nstop = 0, cstop = 0;
    const Json *bev = jobj_get(root, "bpm_events");
    if (bev && bev->type == J_ARR) {
        for (int i = 0; i < bev->count; i++) {
            BpmEv e = { jnum(bev->items[i], "y", 0.0),
                        jnum(bev->items[i], "bpm", 0.0) };
            if (e.y >= 0.0 && e.bpm > 0.0 && e.bpm <= 100000.0)
                PUSH(bpms, nbpm, cbpm, e);
        }
    }
    const Json *sev = jobj_get(root, "stop_events");
    if (sev && sev->type == J_ARR) {
        for (int i = 0; i < sev->count; i++) {
            StopEv e = { jnum(sev->items[i], "y", 0.0),
                         jnum(sev->items[i], "duration", 0.0) };
            if (e.y >= 0.0 && e.dur > 0.0) PUSH(stops, nstop, cstop, e);
        }
    }

    TimeMap tm;
    timemap_build(&tm, bpms, nbpm, stops, nstop, c->bpm, resolution);
    free(bpms); free(stops);

    /* テンポテーブル（BPM 変更点のみ。STOP は含めない。bms.c と同じ） */
    {
        int tcap = 0;
        BmsTempoSeg seg = { 0.0, c->bpm };
        PUSH(c->tempo, c->tempo_count, tcap, seg);
        c->bpm_min = c->bpm_max = c->bpm;
        /* bpm_events を y 昇順に舐めて変更点を記録する */
        if (bev && bev->type == J_ARR) {
            BpmEv *sorted = NULL; int ns = 0, cs = 0;
            for (int i = 0; i < bev->count; i++) {
                BpmEv e = { jnum(bev->items[i], "y", 0.0),
                            jnum(bev->items[i], "bpm", 0.0) };
                if (e.y >= 0.0 && e.bpm > 0.0 && e.bpm <= 100000.0)
                    PUSH(sorted, ns, cs, e);
            }
            if (ns > 1) qsort(sorted, (size_t)ns, sizeof(BpmEv), dblev_cmp);
            double cur = c->bpm;
            for (int i = 0; i < ns; i++) {
                if (sorted[i].bpm == cur) continue;
                cur = sorted[i].bpm;
                BmsTempoSeg s2 = { timemap_at(&tm, sorted[i].y), cur };
                PUSH(c->tempo, c->tempo_count, tcap, s2);
                if (cur < c->bpm_min) c->bpm_min = cur;
                if (cur > c->bpm_max) c->bpm_max = cur;
            }
            free(sorted);
        }
    }

    /* ---- キー数モード ---- */
    const Json *sch = jobj_get(root, "sound_channels");
    int mode = 0;
    if (mode_hint && *mode_hint) {
        if (strstr(mode_hint, "14k")) mode = 14;
        else if (strstr(mode_hint, "10k")) mode = 10;
        else if (strstr(mode_hint, "7k")) mode = 7;
        else if (strstr(mode_hint, "5k") &&
                 strstr(mode_hint, "beat")) mode = 5;
        else if (strstr(mode_hint, "popn-9k")) mode = 9;
    }
    double max_y = 0.0;
    if (!mode) {
        int max_x = 0;
        if (sch && sch->type == J_ARR) {
            for (int i = 0; i < sch->count; i++) {
                const Json *notes = jobj_get(sch->items[i], "notes");
                if (!notes || notes->type != J_ARR) continue;
                for (int k = 0; k < notes->count; k++) {
                    int x = jint(notes->items[k], "x", 0);
                    if (x > max_x) max_x = x;
                }
            }
        }
        mode = (max_x <= 6) ? 5 : (max_x <= 8) ? 7 : (max_x <= 12) ? 10 : 14;
    }
    c->key_mode = mode;
    c->lane_count = bmson_lane_count(mode);
    if (mode == 10 || mode == 14) c->player = 3;

    /* ---- ノート / BGM ---- */
    int notes_cap = 0, bgm_cap = 0, bga_cap = 0;
    if (sch && sch->type == J_ARR) {
        for (int i = 0; i < sch->count; i++) {
            int wav_id = i + 1;
            if (wav_id >= BMS_MAX_DEFS) break;
            copy_str(c->wav_name[wav_id], BMS_NAME_LEN,
                     jstr(sch->items[i], "name", ""));
            c->wav_defined[wav_id] = 1;

            const Json *notes = jobj_get(sch->items[i], "notes");
            if (!notes || notes->type != J_ARR) continue;
            RawNote *rn = NULL; int nrn = 0, crn = 0;
            for (int k = 0; k < notes->count; k++) {
                const Json *n = notes->items[k];
                RawNote r;
                r.y = jnum(n, "y", 0.0);
                r.x = jint(n, "x", 0);
                r.l = jnum(n, "l", 0.0);
                const Json *cv = jobj_get(n, "c");
                r.cont = (cv && cv->type == J_BOOL && cv->num != 0.0);
                if (r.y < 0.0) continue;
                if (r.l < 0.0) r.l = 0.0;
                PUSH(rn, nrn, crn, r);
                double ey = r.y + (r.l > 0.0 ? r.l : 0.0);
                if (ey > max_y) max_y = ey;
            }
            if (nrn > 1) qsort(rn, (size_t)nrn, sizeof(RawNote), rawnote_cmp);

            /* レーンごとに「LN が開いているか」を持ち、c=true の
             * 継続ノートを読み捨てる（他レーンのノートが挟まっても
             * 継続扱いは切れない） */
            /* スライス再生の起点: チャンネル先頭ノート（y 最小）の
             * 時刻をファイル内 0 とし、各ノートの開始オフセットを
             * 持たせる（bmson 仕様。従来はオフセット概念が無く、
             * 全ノートがファイル先頭から再生されていた） */
            double t_first = nrn > 0 ? timemap_at(&tm, rn[0].y) : 0.0;
            int ln_open[BMS_LANE_COUNT_MAX] = { 0 };
            /* スライス終了位置（wav_end_ms）の確定用に、この
             * チャンネルで取り込んだエントリ（ノート/BGM 混在、
             * y 昇順）を記録する。終了位置は「同じチャンネルの
             * 次のエントリの開始位置」で、LN は終端まで最低限
             * 保証する。同時刻のエントリ（和音）は同じ終了位置を
             * 共有する（次に大きいオフセットまで） */
            typedef struct { int is_bgm; int idx; double off; double ln_end; } EntRec;
            EntRec *ents = NULL; int nent = 0, cent = 0;
            for (int k = 0; k < nrn; k++) {
                const RawNote *r = &rn[k];
                double t = timemap_at(&tm, r->y);
                if (r->x == 0) {
                    BmsBgmEvent be = { t, wav_id };
                    be.wav_offset_ms = t - t_first;
                    be.cont = r->cont ? 1 : 0;
                    be.wav_end_ms = 0.0;
                    int idx = c->bgm_count;
                    PUSH(c->bgm, c->bgm_count, bgm_cap, be);
                    EntRec er = { 1, idx, t - t_first, 0.0 };
                    PUSH(ents, nent, cent, er);
                    continue;
                }
                int lane = bmson_lane_of_x(mode, r->x);
                if (lane < 0) continue;
                if (r->cont && ln_open[lane]) continue;
                BmsNote n;
                n.time_ms = t;
                n.end_ms = (r->l > 0.0) ? timemap_at(&tm, r->y + r->l) : t;
                n.lane = lane;
                n.wav = wav_id;
                n.is_ln = (r->l > 0.0);
                n.wav_offset_ms = t - t_first;
                n.cont = r->cont ? 1 : 0;
                n.wav_end_ms = 0.0;
                int idx = c->note_count;
                PUSH(c->notes, c->note_count, notes_cap, n);
                EntRec er = { 0, idx, t - t_first,
                              n.is_ln ? n.end_ms - t_first : 0.0 };
                PUSH(ents, nent, cent, er);
                ln_open[lane] = n.is_ln;
            }
            for (int e2 = 0; e2 < nent; e2++) {
                double end = 0.0;
                for (int e3 = e2 + 1; e3 < nent; e3++) {
                    if (ents[e3].off > ents[e2].off) {
                        end = ents[e3].off;
                        break;
                    }
                }
                if (ents[e2].ln_end > end) end = ents[e2].ln_end;
                if (ents[e2].is_bgm)
                    c->bgm[ents[e2].idx].wav_end_ms = end;
                else
                    c->notes[ents[e2].idx].wav_end_ms = end;
            }
            free(ents);
            free(rn);
        }
    }

    /* ---- BGA ---- */
    const Json *bga = jobj_get(root, "bga");
    if (bga && bga->type == J_OBJ) {
        const Json *hdr = jobj_get(bga, "bga_header");
        if (hdr && hdr->type == J_ARR) {
            for (int i = 0; i < hdr->count; i++) {
                int id = jint(hdr->items[i], "id", -1) + 1;
                if (id < 1 || id >= BMS_MAX_DEFS) continue;
                copy_str(c->bmp_name[id], BMS_NAME_LEN,
                         jstr(hdr->items[i], "name", ""));
                c->bmp_defined[id] = 1;
            }
        }
        static const struct { const char *key; int kind; } evtab[] = {
            { "bga_events",   BMS_BGA_BASE  },
            { "layer_events", BMS_BGA_LAYER },
            { "poor_events",  BMS_BGA_MISS  },
        };
        int seq = 0;
        for (size_t e = 0; e < sizeof(evtab) / sizeof(evtab[0]); e++) {
            const Json *evs = jobj_get(bga, evtab[e].key);
            if (!evs || evs->type != J_ARR) continue;
            for (int i = 0; i < evs->count; i++) {
                double y = jnum(evs->items[i], "y", -1.0);
                int id = jint(evs->items[i], "id", -1) + 1;
                if (id < 1 || id >= BMS_MAX_DEFS || y < 0.0) continue;
                if (y > max_y) max_y = y;
                BmsBgaEvent ge = { timemap_at(&tm, y), evtab[e].kind, id, seq++ };
                PUSH(c->bga, c->bga_count, bga_cap, ge);
            }
        }
    }

    /* ---- 小節テーブル ---- */
    const Json *lines = jobj_get(root, "lines");
    int have_lines = 0;
    if (lines && lines->type == J_ARR && lines->count > 0) {
        for (int i = 0; i < lines->count; i++)
            if (jnum(lines->items[i], "y", -1.0) >= 0.0) {
                have_lines = 1;
                break;
            }
    }
    if (have_lines) {
        double *lys = NULL; int nl = 0, cl = 0;
        for (int i = 0; i < lines->count; i++) {
            double y = jnum(lines->items[i], "y", -1.0);
            if (y < 0.0) continue;
            PUSH(lys, nl, cl, y);
            if (y > max_y) max_y = y;
        }
        if (nl > 1) qsort(lys, (size_t)nl, sizeof(double), dbl_cmp);
        if (nl > 100000) nl = 100000;   /* 小節テーブル確保の上限 */
        c->measure_count = nl;
        c->measure_start_ms = xrealloc(NULL, sizeof(double) * (size_t)(nl + 1));
        for (int i = 0; i < nl; i++)
            c->measure_start_ms[i] = timemap_at(&tm, lys[i]);
        /* 最終小節の終端は「最終ライン + 直前小節の長さ」で近似する */
        double last_len = (nl >= 2)
            ? c->measure_start_ms[nl - 1] - c->measure_start_ms[nl - 2]
            : 4.0 * 60000.0 / c->bpm;
        c->measure_start_ms[nl] = c->measure_start_ms[nl - 1] + last_len;
        c->duration_ms = timemap_at(&tm, max_y);
        if (c->duration_ms < c->measure_start_ms[nl])
            c->duration_ms = c->measure_start_ms[nl];
        free(lys);
    } else {
        double mlen = 4.0 * resolution;
        /* 巨大な y や極小 resolution で小節数が天文学的にならない
         * よう上限を設ける（実譜面は数百小節程度） */
        double nm_d = max_y / mlen;
        int nm = (nm_d > 100000.0) ? 100000 : (int)nm_d + 1;
        if (nm < 1) nm = 1;
        c->measure_count = nm;
        c->measure_start_ms = xrealloc(NULL, sizeof(double) * (size_t)(nm + 1));
        for (int i = 0; i <= nm; i++)
            c->measure_start_ms[i] = timemap_at(&tm, i * mlen);
        c->duration_ms = timemap_at(&tm, max_y);
    }

    timemap_free(&tm);
    json_free(root);
    free(buf);

    if (c->note_count > 1)
        qsort(c->notes, (size_t)c->note_count, sizeof(BmsNote), note_cmp);
    if (c->bgm_count > 1)
        qsort(c->bgm, (size_t)c->bgm_count, sizeof(BmsBgmEvent), bgm_cmp);
    if (c->bga_count > 1)
        qsort(c->bga, (size_t)c->bga_count, sizeof(BmsBgaEvent), bga_cmp);

    if (err && err_size > 0) err[0] = '\0';
    return c;
}

BmsChart *chart_load(const char *path, char *err, size_t err_size)
{
    const char *dot = strrchr(path, '.');
    if (dot) {
        const char *e = dot + 1;
        if ((e[0] == 'b' || e[0] == 'B') &&
            (e[1] == 'm' || e[1] == 'M') &&
            (e[2] == 's' || e[2] == 'S') &&
            (e[3] == 'o' || e[3] == 'O') &&
            (e[4] == 'n' || e[4] == 'N') && e[5] == '\0')
            return bmson_load(path, err, err_size);
    }
    return bms_load(path, err, err_size);
}
