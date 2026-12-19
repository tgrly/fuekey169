/*
 * bms.c - BMS パーサー実装（設計メモ §4）。方針は bms.h のコメント参照。
 */

#include "bms.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/* 小物                                                                */
/* ------------------------------------------------------------------ */

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) { fprintf(stderr, "bms: out of memory\n"); exit(1); }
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

/* 数値ヘッダの検証付き読み取り。NaN / Inf / 範囲外は def を返す
 * （#BPM 0 や #BPM abc で全ノート時刻が NaN 化するのを防ぐ） */
static double parse_num_range(const char *val, double lo, double hi,
                              double def)
{
    char *end = NULL;
    double v = strtod(val, &end);
    if (end == val || !isfinite(v) || v < lo || v > hi) return def;
    return v;
}

/* base36 1文字 -> 値。不正なら -1 */
static int b36val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    return -1;
}

/* base36 2文字 -> ID (0..1295)。不正なら -1 */
static int b36pair(const char *s)
{
    int a = b36val((unsigned char)s[0]);
    int b = b36val((unsigned char)s[1]);
    if (a < 0 || b < 0) return -1;
    return a * 36 + b;
}

/* base62 1文字 -> 値（ラウンドBE）。'0'-'9' -> 0..9, 'A'-'Z' -> 10..35,
 * 'a'-'z' -> 36..61。不正なら -1 */
static int b62val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    if (c >= 'a' && c <= 'z') return c - 'a' + 36;
    return -1;
}

/* base62 2文字 -> ID (0..3843)。不正なら -1 */
static int b62pair(const char *s)
{
    int a = b62val((unsigned char)s[0]);
    int b = b62val((unsigned char)s[1]);
    if (a < 0 || b < 0) return -1;
    return a * 62 + b;
}

/* 譜面の解釈モードに応じた ID 変換。base62 でない譜面は従来の
 * base36（大文字小文字を同一視）解釈を完全に維持する */
static int idpair(const char *s, int base62)
{
    return base62 ? b62pair(s) : b36pair(s);
}

static int hexval(int c);   /* 前方宣言（定義は直下） */

/* ------------------------------------------------------------------ */
/* 62進数定義の検出（ラウンドBE）                                      */
/*                                                                     */
/* LRbase62 と同じく「62進数譜面と判定されたときだけ解釈を切り替える」 */
/* 方式。兆候は ID の現れる位置だけに限る:                             */
/*   - 定義行の ID 部分（#WAVxx/#BMPxx/#BPMxx/#STOPxx、#LNOBJ の値）  */
/*   - オブジェクトチャンネル（02 小節長・03 BPM変更 以外）のデータ   */
/* のどちらかに小文字 [a-z] が現れたら 62進数と判定する。ファイル名・  */
/* タイトル・コメント内の小文字では発動しない。                        */
/* ------------------------------------------------------------------ */

static int ci_prefix(const char *s, size_t len, const char *word)
{
    size_t n = strlen(word);
    if (len < n) return 0;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)word[i]))
            return 0;
    return 1;
}

static int line_suggests_base62(const char *s, size_t len)
{
    if (len < 2 || s[0] != '#') return 0;

    /* チャンネル行: #MMMCC:DATA */
    if (len >= 7 && isdigit((unsigned char)s[1]) &&
        isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) &&
        s[6] == ':') {
        int h1 = hexval((unsigned char)s[4]);
        int h2 = hexval((unsigned char)s[5]);
        if (h1 < 0 || h2 < 0) return 0;
        int ch = h1 * 16 + h2;
        /* 02 = 小節長（10進値）、03 = BPM変更（16進値）。
         * どちらも ID ではないので検出対象から外す */
        if (ch == 0x02 || ch == 0x03) return 0;
        for (size_t i = 7; i < len; i++)
            if (s[i] >= 'a' && s[i] <= 'z') return 1;
        return 0;
    }

    /* 定義行（ID はコマンド直後の2文字） */
    if (ci_prefix(s + 1, len - 1, "WAV") ||
        ci_prefix(s + 1, len - 1, "BMP") ||
        ci_prefix(s + 1, len - 1, "BPM")) {
        /* "#XXXcc " 形式のときだけ ID 位置を見る */
        if (len >= 6 && (len == 6 || s[6] == ' ' || s[6] == '\t'))
            return (s[4] >= 'a' && s[4] <= 'z') ||
                   (s[5] >= 'a' && s[5] <= 'z');
        return 0;
    }
    if (ci_prefix(s + 1, len - 1, "STOP")) {
        if (len >= 7 && (len == 7 || s[7] == ' ' || s[7] == '\t'))
            return (s[5] >= 'a' && s[5] <= 'z') ||
                   (s[6] >= 'a' && s[6] <= 'z');
        return 0;
    }
    if (ci_prefix(s + 1, len - 1, "LNOBJ")) {
        size_t i = 6;
        while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
        if (i + 1 < len)
            return (s[i] >= 'a' && s[i] <= 'z') ||
                   (s[i + 1] >= 'a' && s[i + 1] <= 'z');
        return 0;
    }
    return 0;
}

int bms_line_suggests_base62(const char *line)
{
    return line_suggests_base62(line, strlen(line));
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static void copy_trimmed(char *dst, size_t dst_size, const char *src)
{
    while (*src == ' ' || *src == '\t') src++;
    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' ||
                       src[len - 1] == '\r' || src[len - 1] == '\n'))
        len--;
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* ------------------------------------------------------------------ */
/* 生チャンネル行                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    int   measure;
    int   channel;      /* 16進値 (0x01, 0x11, 0x51 など) */
    char *data;         /* ':' の後ろ（所有権あり） */
} RawLine;

/* レーンオブジェクト（時刻確定済み、LN 組み立て前） */
typedef struct {
    double time_ms;
    int    wav;
    int    measure;
    int    from_ln;     /* 1 = LN チャンネル(5x)由来、0 = 通常チャンネル */
} LaneObj;

/* 分数イベント（小節内ソート用） */
enum { FEV_NOTE, FEV_LN, FEV_BGM, FEV_BGA, FEV_BPM, FEV_STOP, FEV_GHOST };
typedef struct {
    double frac;
    int    kind;
    int    a;           /* NOTE/LN: レーン, BGA: 種別, BPM: 新BPM値の元, STOP: ID */
    int    b;           /* NOTE/LN/BGM: WAV ID, BGA: BMP ID */
    double bpm_value;   /* FEV_BPM: 適用する BPM */
    int    seq;         /* ファイル内の出現順（同一小節・同一チャンネルの
                           複数行を統合する際の安定順序。同 frac では
                           後ろの行を後に処理する） */
} FEv;

static int fev_cmp(const void *pa, const void *pb)
{
    const FEv *a = pa, *b = pb;
    if (a->frac != b->frac) return a->frac < b->frac ? -1 : 1;
    return a->seq - b->seq;
}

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

/* チャンネル番号 -> レーン。通常/LN 両対応。対象外は -1
 *
 * FUEKEY169 フェーズ1: 7keys 一般化（design.md §3.1）。
 * 標準 BMS の 1P チャンネル配置:
 *   通常  11 12 13 14 15 16    18 19
 *         白1 黒1 白2 黒2 白3 ｽｸﾗｯﾁ 黒3 白4
 *   LN    51..56 / 58 / 59、不可視 31..36 / 38 / 39 も同配置。
 * ch 17 / 57 / 37 は 1P では使われない（27 系は 2P 側）ため対象外。
 * 既存レーン値 0..5 は不変、増分鍵は BMS_LANE_BLACK3 / WHITE4 に置く
 *
 * FUEKEY169 フェーズ3先行: PMS（9keys）対応（design.md §9-5）。
 * pms 引数（BMS_PMS_*）が NONE でなければ PMS の解釈に切り替える。
 * PMS のレーンは表示順 K1..K9（BMS_PMS_LANE_*）:
 *   Standard: 通常 11-15 / 22-25、LN 51-55 / 62-65、不可視 31-35 / 42-45
 *   BME-type: 通常 11-15 / 18 / 19 / 16 / 17（K6/K7/K8/K9 の順）、
 *             LN 51-55 / 58 / 59 / 56 / 57、不可視 31-35 / 38 / 39 / 36 / 37
 * Standard 形式では BME-type 側のチャンネル（16-19 等）は対象外として
 * 落ちる（混在譜面で Standard を優先する beatoraja の挙動に倣う）
 *
 * FUEKEY169 フェーズ3: DP（10/14keys）。dp != 0 のとき 2P 側
 * チャンネルを BMS_LANE_2P_OFFSET 以降へ割り当てる:
 *   通常 21-25（白1-白3）/ 26（ｽｸﾗｯﾁ）/ 28（黒3）/ 29（白4）
 *   LN   61-65 / 66 / 68 / 69 も同配置。1P 側は従来の beat 配置のまま */
static int channel_lane(int ch, int pms, int dp)
{
    if (pms == BMS_PMS_STANDARD) {
        if (ch >= 0x11 && ch <= 0x15) return ch - 0x11;
        if (ch >= 0x22 && ch <= 0x25) return BMS_PMS_LANE_K6 + (ch - 0x22);
        if (ch >= 0x51 && ch <= 0x55) return ch - 0x51;
        if (ch >= 0x62 && ch <= 0x65) return BMS_PMS_LANE_K6 + (ch - 0x62);
        return -1;
    }
    if (pms == BMS_PMS_BME) {
        if (ch >= 0x11 && ch <= 0x15) return ch - 0x11;
        if (ch == 0x18) return BMS_PMS_LANE_K6;
        if (ch == 0x19) return BMS_PMS_LANE_K7;
        if (ch == 0x16) return BMS_PMS_LANE_K8;
        if (ch == 0x17) return BMS_PMS_LANE_K9;
        if (ch >= 0x51 && ch <= 0x55) return ch - 0x51;
        if (ch == 0x58) return BMS_PMS_LANE_K6;
        if (ch == 0x59) return BMS_PMS_LANE_K7;
        if (ch == 0x56) return BMS_PMS_LANE_K8;
        if (ch == 0x57) return BMS_PMS_LANE_K9;
        return -1;
    }
    if (ch >= 0x11 && ch <= 0x15) return ch - 0x11;
    if (ch == 0x16) return BMS_LANE_SCRATCH;
    if (ch == 0x18) return BMS_LANE_BLACK3;
    if (ch == 0x19) return BMS_LANE_WHITE4;
    if (ch >= 0x51 && ch <= 0x55) return ch - 0x51;
    if (ch == 0x56) return BMS_LANE_SCRATCH;
    if (ch == 0x58) return BMS_LANE_BLACK3;
    if (ch == 0x59) return BMS_LANE_WHITE4;
    if (dp) {
        if (ch >= 0x21 && ch <= 0x25)
            return BMS_LANE_2P_OFFSET + (ch - 0x21);
        if (ch == 0x26) return BMS_LANE_2P_SCRATCH;
        if (ch == 0x28) return BMS_LANE_2P_BLACK3;
        if (ch == 0x29) return BMS_LANE_2P_WHITE4;
        if (ch >= 0x61 && ch <= 0x65)
            return BMS_LANE_2P_OFFSET + (ch - 0x61);
        if (ch == 0x66) return BMS_LANE_2P_SCRATCH;
        if (ch == 0x68) return BMS_LANE_2P_BLACK3;
        if (ch == 0x69) return BMS_LANE_2P_WHITE4;
    }
    return -1;
}

static int channel_is_ln(int ch, int pms, int dp)
{
    if (pms == BMS_PMS_STANDARD)
        return (ch >= 0x51 && ch <= 0x55) || (ch >= 0x62 && ch <= 0x65);
    if (pms == BMS_PMS_BME)
        return ch >= 0x51 && ch <= 0x59;
    if ((ch >= 0x51 && ch <= 0x56) || ch == 0x58 || ch == 0x59) return 1;
    if (dp)
        return (ch >= 0x61 && ch <= 0x66) || ch == 0x68 || ch == 0x69;
    return 0;
}

/* 不可視オブジェクト（ゴースト）のチャンネル -> レーン。対象外は -1 */
static int channel_ghost_lane(int ch, int pms, int dp)
{
    if (pms == BMS_PMS_STANDARD) {
        if (ch >= 0x31 && ch <= 0x35) return ch - 0x31;
        if (ch >= 0x42 && ch <= 0x45) return BMS_PMS_LANE_K6 + (ch - 0x42);
        return -1;
    }
    if (pms == BMS_PMS_BME) {
        if (ch >= 0x31 && ch <= 0x35) return ch - 0x31;
        if (ch == 0x38) return BMS_PMS_LANE_K6;
        if (ch == 0x39) return BMS_PMS_LANE_K7;
        if (ch == 0x36) return BMS_PMS_LANE_K8;
        if (ch == 0x37) return BMS_PMS_LANE_K9;
        return -1;
    }
    if (ch >= 0x31 && ch <= 0x35) return ch - 0x31;
    if (ch == 0x36) return BMS_LANE_SCRATCH;
    if (ch == 0x38) return BMS_LANE_BLACK3;
    if (ch == 0x39) return BMS_LANE_WHITE4;
    if (dp) {
        if (ch >= 0x41 && ch <= 0x45)
            return BMS_LANE_2P_OFFSET + (ch - 0x41);
        if (ch == 0x46) return BMS_LANE_2P_SCRATCH;
        if (ch == 0x48) return BMS_LANE_2P_BLACK3;
        if (ch == 0x49) return BMS_LANE_2P_WHITE4;
    }
    return -1;
}

/* PMS Standard の K6-K9 チャンネル（通常/LN/不可視のいずれか）を含むか */
static int channel_is_pms_std_upper(int ch)
{
    return (ch >= 0x22 && ch <= 0x25) || (ch >= 0x62 && ch <= 0x65) ||
           (ch >= 0x42 && ch <= 0x45);
}

/* PMS BME-type の K6-K9 チャンネル（通常/LN/不可視のいずれか）を含むか。
 * beat 系では 16/36=スクラッチ、18/19 系=7keys 増分と重なるため、
 * この判定が意味を持つのは .pms ファイルに限る */
static int channel_is_pms_bme_upper(int ch)
{
    return ch == 0x16 || ch == 0x17 || ch == 0x18 || ch == 0x19 ||
           (ch >= 0x56 && ch <= 0x59) ||
           ch == 0x36 || ch == 0x37 || ch == 0x38 || ch == 0x39;
}

/* DP（2P）の兆候: PMS Standard の K6-K9 と重ならない 2P チャンネル。
 * これらを使う譜面は PMS ではなく DP として扱う */
static int channel_is_dp_other(int ch)
{
    return ch == 0x21 || (ch >= 0x26 && ch <= 0x29) ||
           ch == 0x61 || (ch >= 0x66 && ch <= 0x69) ||
           ch == 0x41 || (ch >= 0x46 && ch <= 0x49);
}

/* DP の 7keys 側（2P 増分鍵）の兆候: 2P の黒3/白4 系チャンネル。
 * 1P 側の増分は channel_is_7k_extra で見る。どちらかがあれば
 * 14keys、無ければ 10keys */
static int channel_is_dp_extra(int ch)
{
    return ch == 0x28 || ch == 0x29 || ch == 0x68 || ch == 0x69 ||
           ch == 0x48 || ch == 0x49;
}

/* パスの拡張子が .pms か（大文字小文字不問） */
static int path_has_pms_ext(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    return (dot[1] == 'p' || dot[1] == 'P') &&
           (dot[2] == 'm' || dot[2] == 'M') &&
           (dot[3] == 's' || dot[3] == 'S') && dot[4] == '\0';
}

/* 7keys 増分チャンネル（通常/LN/不可視のいずれか）を含むか */
static int channel_is_7k_extra(int ch)
{
    return ch == 0x18 || ch == 0x19 || ch == 0x58 || ch == 0x59 ||
           ch == 0x38 || ch == 0x39;
}

/* ------------------------------------------------------------------ */
/* パース                                                              */
/* ------------------------------------------------------------------ */

BmsChart *bms_load(const char *path, char *err, size_t err_size)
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
    if (fsize > 64L * 1024 * 1024) {
        fclose(fp);
        if (err) snprintf(err, err_size, "bms too large: %s", path);
        return NULL;
    }
    char *buf = xrealloc(NULL, (size_t)fsize + 1);
    if (fsize > 0 && fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        fclose(fp); free(buf);
        if (err) snprintf(err, err_size, "read error: %s", path);
        return NULL;
    }
    fclose(fp);
    buf[fsize] = '\0';

    BmsChart *c = calloc(1, sizeof(BmsChart));
    if (!c) { free(buf); return NULL; }
    c->player = 1;
    c->bpm = 130.0;
    c->volwav = 100;
    c->lntype = 1;
    c->lnobj = 0;

    /* ディレクトリ部分 */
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

    double exbpm[BMS_MAX_DEFS];
    double stopv[BMS_MAX_DEFS];
    memset(exbpm, 0, sizeof(exbpm));
    memset(stopv, 0, sizeof(stopv));

    /* ---- 0パス目: 62進数定義の検出（ラウンドBE） ----
     * 判定された譜面だけ全 ID を base62 で解釈する。それ以外は
     * 従来の base36 解釈を完全に維持する */
    int base62 = 0;
    {
        const char *q = buf;
        while (*q && !base62) {
            const char *le = strchr(q, '\n');
            size_t rawlen = le ? (size_t)(le - q) : strlen(q);
            size_t ll = rawlen;
            while (ll > 0 && q[ll - 1] == '\r') ll--;
            if (line_suggests_base62(q, ll)) base62 = 1;
            q = le ? le + 1 : q + rawlen;
        }
    }
    c->base62 = base62;

    RawLine *raw = NULL;
    int raw_cnt = 0, raw_cap = 0;
    int max_measure = -1;

    /* ---- 1パス目: ヘッダと生チャンネル行を集める ---- */
    char *p = buf;
    while (*p) {
        char *line_end = strchr(p, '\n');
        size_t rawlen = line_end ? (size_t)(line_end - p) : strlen(p);
        size_t linelen = rawlen;
        while (linelen > 0 && p[linelen - 1] == '\r') linelen--;

        if (linelen > 1 && p[0] == '#') {
            /* チャンネル行か? #MMMCC:DATA （MMM は数字3桁, 6文字目が ':'） */
            if (linelen >= 7 && isdigit((unsigned char)p[1]) &&
                isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) &&
                p[6] == ':') {
                int measure = (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
                int h1 = hexval((unsigned char)p[4]);
                int h2 = hexval((unsigned char)p[5]);
                if (h1 >= 0 && h2 >= 0) {
                    int channel = h1 * 16 + h2;
                    char *data = xrealloc(NULL, linelen - 7 + 1);
                    memcpy(data, p + 7, linelen - 7);
                    data[linelen - 7] = '\0';
                    /* 同一 (measure, channel) の複数行は全て保持し、
                     * 2パス目でイベントとして統合する（bms.h の
                     * 「複数行の扱い」参照）。かつては後勝ちで先行行を
                     * 捨てていたが、YU-RA-GI のように BGM を複数行で
                     * レイヤーする譜面では先行行のイベントが丸ごと
                     * 欠落した（ラウンドIで修正）。小節長 (02) は
                     * 値の意味なので、比率解決側で後勝ちにする */
                    RawLine rl = { measure, channel, data };
                    PUSH(raw, raw_cnt, raw_cap, rl);
                    if (measure > max_measure) max_measure = measure;
                }
            } else {
                /* ヘッダ行: トークンと値に分ける */
                char token[32];
                size_t ti = 0;
                size_t i = 1;
                while (i < linelen && p[i] != ' ' && p[i] != '\t' && ti < sizeof(token) - 1)
                    token[ti++] = (char)toupper((unsigned char)p[i++]);
                token[ti] = '\0';
                const char *val = "";
                /* ローカルバッファにする: bms_load を複数スレッドが
                 * 同時に呼んでも値が混ざらないように（static だった頃は
                 * 共有バッファ経由で他スレッドの行の値が混入し得た）。
                 * val の消費はこの反復内で完結する */
                char valbuf[1024];
                if (i < linelen) {
                    size_t vlen = linelen - i;
                    if (vlen >= sizeof(valbuf)) vlen = sizeof(valbuf) - 1;
                    memcpy(valbuf, p + i, vlen);
                    valbuf[vlen] = '\0';
                    val = valbuf;
                }

                if (strcmp(token, "PLAYER") == 0) c->player = atoi(val);
                else if (strcmp(token, "GENRE") == 0) copy_trimmed(c->genre, sizeof(c->genre), val);
                else if (strcmp(token, "TITLE") == 0) copy_trimmed(c->title, sizeof(c->title), val);
                else if (strcmp(token, "ARTIST") == 0) copy_trimmed(c->artist, sizeof(c->artist), val);
                else if (strcmp(token, "STAGEFILE") == 0) copy_trimmed(c->stagefile, sizeof(c->stagefile), val);
                else if (strcmp(token, "PREVIEW") == 0) copy_trimmed(c->preview, sizeof(c->preview), val);
                else if (strcmp(token, "BPM") == 0)
                    c->bpm = parse_num_range(val, 0.001, 100000.0, c->bpm);
                else if (strcmp(token, "PLAYLEVEL") == 0) c->playlevel = atoi(val);
                else if (strcmp(token, "DIFFICULTY") == 0) c->difficulty = atoi(val);
                else if (strcmp(token, "RANK") == 0) c->rank = atoi(val);
                else if (strcmp(token, "TOTAL") == 0)
                    c->total = parse_num_range(val, 0.0, 100000.0, 0.0);
                else if (strcmp(token, "VOLWAV") == 0) c->volwav = atoi(val);
                else if (strcmp(token, "LNTYPE") == 0) c->lntype = atoi(val);
                else if (strcmp(token, "LNOBJ") == 0) {
                    char t[64]; copy_trimmed(t, sizeof(t), val);
                    int id = (strlen(t) >= 2) ? idpair(t, base62) : -1;
                    if (id > 0) c->lnobj = id;
                }
                /* 定義 ID は token（大文字化済み）ではなく行の生バイト
                 * から取る。base62 では大文字小文字が別 ID になるため、
                 * toupper 済みの token からは復元できない。token は
                 * p[1] から連続して読まれているので、token の ID 部分は
                 * WAV/BMP/BPM では p[4..5]、STOP では p[5..6] に対応する */
                else if (strncmp(token, "WAV", 3) == 0 && strlen(token) == 5) {
                    int id = idpair(p + 4, base62);
                    if (id >= 0) {
                        copy_trimmed(c->wav_name[id], BMS_NAME_LEN, val);
                        c->wav_defined[id] = 1;
                    }
                }
                else if (strncmp(token, "BMP", 3) == 0 && strlen(token) == 5) {
                    int id = idpair(p + 4, base62);
                    if (id >= 0) {
                        copy_trimmed(c->bmp_name[id], BMS_NAME_LEN, val);
                        c->bmp_defined[id] = 1;
                    }
                }
                else if (strncmp(token, "BPM", 3) == 0 && strlen(token) == 5) {
                    int id = idpair(p + 4, base62);
                    if (id >= 0)
                        exbpm[id] = parse_num_range(val, 0.001, 100000.0, 0.0);
                }
                else if (strncmp(token, "STOP", 4) == 0 && strlen(token) == 6) {
                    int id = idpair(p + 5, base62);
                    if (id >= 0)
                        stopv[id] = parse_num_range(val, 0.0, 100000.0, 0.0);
                }
            }
        }
        p = line_end ? line_end + 1 : p + rawlen;
    }
    free(buf);

    if (max_measure < 0) {
        for (int i = 0; i < raw_cnt; i++) free(raw[i].data);
        free(raw);
        free(c);
        if (err) snprintf(err, err_size, "no chart data: %s", path);
        return NULL;
    }

    c->measure_count = max_measure + 1;
    c->measure_start_ms = calloc((size_t)c->measure_count + 1, sizeof(double));
    if (!c->measure_start_ms) {
        for (int i = 0; i < raw_cnt; i++) free(raw[i].data);
        free(raw);
        free(c);
        if (err) snprintf(err, err_size, "out of memory: %s", path);
        return NULL;
    }

    /* 小節長比率（チャンネル 02 は「値」なので後勝ちにする:
     * raw をファイル順に走査して上書きすれば最後の行が残る） */
    double *ratio = xrealloc(NULL, sizeof(double) * (size_t)c->measure_count);
    for (int i = 0; i < c->measure_count; i++) ratio[i] = 1.0;
    for (int i = 0; i < raw_cnt; i++)
        if (raw[i].channel == 0x02) {
            double v = parse_num_range(raw[i].data, 0.001, 100.0, 0.0);
            if (v > 0.0) ratio[raw[i].measure] = v;
        }

    /* キー数モード判定（FUEKEY169 フェーズ1＋フェーズ3先行＋フェーズ3）:
     * 基本は使用チャンネル範囲で決める（design.md §3.1 の方針）。
     *   - PMS（9keys）: 拡張子 .pms は無条件に PMS。形式は Standard の
     *     兆候があれば Standard、無ければ BME-type の兆候で BME-type
     *     （bmz-player / beatoraja の判定優先順位に倣う）。
     *     .bms 等でも Standard の K6-K9 チャンネルを使い、DP の兆候
     *     （#PLAYER 3 / 他の 2P チャンネル）が無ければ PMS とする
     *   - DP（10/14keys）: PMS に該当せず、#PLAYER 3 か PMS と重なら
     *     ない 2P 専用チャンネルを使う譜面。増分鍵（1P の 18/19 系
     *     または 2P の 28/29 系）があれば 14keys、無ければ 10keys
     *   - 7keys: 増分チャンネルが 1 行でもあれば 7keys、無ければ 5keys */
    c->key_mode = 5;
    c->lane_count = 6;
    c->pms_variant = BMS_PMS_NONE;
    int is_dp = 0;
    {
        int ext_pms = path_has_pms_ext(path);
        int has_std_upper = 0, has_bme_upper = 0, has_dp_other = 0;
        int has_7k = 0, has_dp_extra = 0;
        for (int i = 0; i < raw_cnt; i++) {
            int ch = raw[i].channel;
            if (channel_is_pms_std_upper(ch)) has_std_upper = 1;
            if (channel_is_pms_bme_upper(ch)) has_bme_upper = 1;
            if (channel_is_dp_other(ch)) has_dp_other = 1;
            if (channel_is_7k_extra(ch)) has_7k = 1;
            if (channel_is_dp_extra(ch)) has_dp_extra = 1;
        }
        if (ext_pms) {
            c->key_mode = 9;
            c->lane_count = BMS_PMS_LANE_COUNT;
            c->pms_variant = has_std_upper ? BMS_PMS_STANDARD
                             : has_bme_upper ? BMS_PMS_BME
                                             : BMS_PMS_STANDARD;
        } else if (has_std_upper && !has_dp_other && c->player != 3) {
            c->key_mode = 9;
            c->lane_count = BMS_PMS_LANE_COUNT;
            c->pms_variant = BMS_PMS_STANDARD;
        } else if (c->player == 3 || has_dp_other) {
            is_dp = 1;
            if (has_7k || has_dp_extra) {
                c->key_mode = 14;
                c->lane_count = 16;
            } else {
                c->key_mode = 10;
                c->lane_count = 12;
            }
        } else if (has_7k) {
            c->key_mode = 7;
            c->lane_count = 8;
        }
    }

    /* ---- 2パス目: 小節を歩いて絶対時刻テーブルを構築 ---- */
    LaneObj *lane_obj[BMS_LANE_COUNT_MAX] = { NULL };
    int lane_cnt[BMS_LANE_COUNT_MAX] = { 0 };
    int lane_cap[BMS_LANE_COUNT_MAX] = { 0 };
    int bgm_cap = 0, bga_cap = 0, tempo_cap = 0, ghost_cap = 0;

    double bpm = c->bpm;
    double time_ms = 0.0;
    int fev_seq = 0;   /* FEv の出現順（複数行統合時の安定順序） */
#define PUSH_EV(e) do { (e).seq = fev_seq++; PUSH(ev, ev_cnt, ev_cap, (e)); } while (0)

    /* テンポテーブル: 先頭は時刻 0 の初期 BPM */
    {
        BmsTempoSeg seg = { 0.0, bpm };
        PUSH(c->tempo, c->tempo_count, tempo_cap, seg);
        c->bpm_min = c->bpm_max = bpm;
    }

    for (int m = 0; m <= max_measure; m++) {
        c->measure_start_ms[m] = time_ms;
        double beats = 4.0 * ratio[m];

        FEv *ev = NULL;
        int ev_cnt = 0, ev_cap = 0;

        for (int i = 0; i < raw_cnt; i++) {
            if (raw[i].measure != m) continue;
            int ch = raw[i].channel;
            const char *data = raw[i].data;
            if (ch == 0x02) continue;
            size_t dlen = strlen(data);
            int npairs = (int)(dlen / 2);
            if (npairs <= 0) continue;
            for (int k = 0; k < npairs; k++) {
                double frac = (double)k / (double)npairs;
                FEv e;
                e.frac = frac;
                if (ch == 0x03) {           /* BPM 変更: 値は16進 */
                    int h1 = hexval((unsigned char)data[k * 2]);
                    int h2 = hexval((unsigned char)data[k * 2 + 1]);
                    if (h1 < 0 || h2 < 0) continue;
                    int v = h1 * 16 + h2;
                    if (v == 0) continue;   /* 00 は無オブジェクト */
                    e.kind = FEV_BPM; e.bpm_value = (double)v; e.a = e.b = 0;
                    PUSH_EV(e);
                } else if (ch == 0x08) {    /* 拡張 BPM */
                    int id = idpair(data + k * 2, base62);
                    if (id <= 0 || exbpm[id] <= 0.0) continue;
                    e.kind = FEV_BPM; e.bpm_value = exbpm[id]; e.a = e.b = 0;
                    PUSH_EV(e);
                } else if (ch == 0x09) {    /* STOP */
                    int id = idpair(data + k * 2, base62);
                    if (id <= 0) continue;
                    e.kind = FEV_STOP; e.a = id; e.b = 0; e.bpm_value = 0;
                    PUSH_EV(e);
                } else if (ch == 0x01) {    /* BGM */
                    int id = idpair(data + k * 2, base62);
                    if (id <= 0) continue;
                    e.kind = FEV_BGM; e.a = 0; e.b = id; e.bpm_value = 0;
                    PUSH_EV(e);
                } else if (channel_ghost_lane(ch, c->pms_variant, is_dp) >= 0) {
                    /* 1P 不可視オブジェクト（31-35 鍵盤 / 36 スク
                     * ラッチ / 38-39 は 7keys 増分）: 表示も判定も
                     * しない。音は、その位置・レーンを実際に叩いた
                     * ときだけ鳴る（ラウンドCUで本人が仕様を確定。
                     * ラウンドAJ〜は BGM として自動再生していたが、
                     * 本人の指摘で改めた）。ゴーストとして取り込み、
                     * 発音は judge 側の押下処理が担う。2P 側の
                     * 41-49 は DP モードでのみ 2P レーンのゴースト
                     * として取り込む（SP では従来どおり落とす。
                     * PMS モードでは 42-45 が K6-K9 の不可視になる） */
                    int id = idpair(data + k * 2, base62);
                    if (id <= 0) continue;
                    e.kind = FEV_GHOST;
                    e.a = channel_ghost_lane(ch, c->pms_variant, is_dp);
                    e.b = id; e.bpm_value = 0;
                    PUSH_EV(e);
                } else if (ch == 0x04 || ch == 0x07 || ch == 0x0A) {
                    /* BGA 系チャンネルでも 00 は他チャンネルと同じく
                     * 「イベントなし（空スロット）」として読み捨てる。
                     * かつては 00 を「消去」イベントとして保持する仕様
                     * だったが（Phase 3 追加仕様）、実在譜面 YU-RA-GI
                     * （tests/YU-RA-GI/yuragi2.bms）の解析で撤回した:
                     * この譜面の土台チャンネルは全 1441 スロット中
                     * 566 件が 00 で、それらは画像フレームの合間に置か
                     * れた「グリッドの空きマス」にすぎない（例: 192
                     * 分割の小節でフレームが約12〜24マスおきに置かれ、
                     * 次のフレームまで表示が持続する前提の作り）。
                     * 00 を消去として扱うとフレーム表示→即消去→黒を
                     * スロット周期で繰り返し、実機で激しい点滅になる。
                     * 実物の再生動画でもフレーム間に黒への点滅は無く、
                     * 画像が持続して表示されることを確認済み */
                    int id = idpair(data + k * 2, base62);
                    if (id <= 0) continue;
                    e.kind = FEV_BGA;
                    e.a = (ch == 0x04) ? BMS_BGA_BASE : (ch == 0x07) ? BMS_BGA_LAYER : BMS_BGA_MISS;
                    e.b = id; e.bpm_value = 0;
                    PUSH_EV(e);
                } else {
                    int lane = channel_lane(ch, c->pms_variant, is_dp);
                    if (lane < 0) continue;
                    int id = idpair(data + k * 2, base62);
                    if (id <= 0) continue;
                    e.kind = channel_is_ln(ch, c->pms_variant, is_dp) ? FEV_LN : FEV_NOTE;
                    e.a = lane; e.b = id; e.bpm_value = 0;
                    PUSH_EV(e);
                }
            }
        }

        if (ev_cnt > 1) qsort(ev, (size_t)ev_cnt, sizeof(FEv), fev_cmp);

        double last_frac = 0.0;
        int idx = 0;
        while (idx < ev_cnt) {
            double frac = ev[idx].frac;
            /* 1. その位置まで旧 BPM で進める */
            time_ms += (frac - last_frac) * beats * 60000.0 / bpm;
            last_frac = frac;
            int j = idx;
            /* 2. ノート/BGA の時刻確定 */
            for (; j < ev_cnt && ev[j].frac == frac; j++) {
                const FEv *e = &ev[j];
                if (e->kind == FEV_NOTE || e->kind == FEV_LN) {
                    LaneObj o = { time_ms, e->b, m, e->kind == FEV_LN };
                    PUSH(lane_obj[e->a], lane_cnt[e->a], lane_cap[e->a], o);
                } else if (e->kind == FEV_BGM) {
                    BmsBgmEvent be = { time_ms, e->b };
                    PUSH(c->bgm, c->bgm_count, bgm_cap, be);
                } else if (e->kind == FEV_BGA) {
                    BmsBgaEvent ge = { time_ms, e->a, e->b, e->seq };
                    PUSH(c->bga, c->bga_count, bga_cap, ge);
                } else if (e->kind == FEV_GHOST) {
                    BmsGhost gh = { time_ms, e->a, e->b };
                    PUSH(c->ghosts, c->ghost_count, ghost_cap, gh);
                }
            }
            /* 3. BPM 変更を適用 */
            for (int t = idx; t < j; t++)
                if (ev[t].kind == FEV_BPM && ev[t].bpm_value > 0.0)
                    bpm = ev[t].bpm_value;
            /* テンポテーブルへ記録（値が変わった点だけ。STOP は含めない） */
            if (c->tempo_count == 0 || bpm != c->tempo[c->tempo_count - 1].bpm) {
                BmsTempoSeg seg = { time_ms, bpm };
                PUSH(c->tempo, c->tempo_count, tempo_cap, seg);
                if (bpm < c->bpm_min) c->bpm_min = bpm;
                if (bpm > c->bpm_max) c->bpm_max = bpm;
            }
            /* 4. STOP を変更後の BPM で換算 */
            for (int t = idx; t < j; t++)
                if (ev[t].kind == FEV_STOP)
                    time_ms += stopv[ev[t].a] * 240000.0 / (192.0 * bpm);
            idx = j;
        }
        /* 小節の残り */
        time_ms += (1.0 - last_frac) * beats * 60000.0 / bpm;
        c->measure_start_ms[m + 1] = time_ms;
        free(ev);
    }
#undef PUSH_EV
    c->duration_ms = time_ms;

    for (int i = 0; i < raw_cnt; i++) free(raw[i].data);
    free(raw);
    free(ratio);

    /* ---- 3パス目: レーン別オブジェクトからノートを組み立てる ---- */
    BmsNote *notes = NULL;
    int n_cnt = 0, n_cap = 0;

    for (int lane = 0; lane < BMS_LANE_COUNT_MAX; lane++) {
        /* 通常チャンネル: LNOBJ 変換をしながら確定ノート化 */
        int last_plain = -1;   /* notes 内の直近の通常ノートの位置（このレーン分） */
        int lane_note_start = n_cnt;
        (void)lane_note_start;
        for (int i = 0; i < lane_cnt[lane]; i++) {
            const LaneObj *o = &lane_obj[lane][i];
            if (o->from_ln) continue;
            if (c->lnobj > 0 && o->wav == c->lnobj) {
                if (last_plain >= 0 && !notes[last_plain].is_ln) {
                    notes[last_plain].is_ln = 1;
                    notes[last_plain].end_ms = o->time_ms;
                }
                continue;   /* LNOBJ 自体はノートにしない */
            }
            BmsNote n = { o->time_ms, o->time_ms, lane, o->wav, 0 };
            PUSH(notes, n_cnt, n_cap, n);
            last_plain = n_cnt - 1;
        }

        /* LN チャンネル */
        if (c->lntype == 2) {
            for (int i = 0; i < lane_cnt[lane]; i++) {
                const LaneObj *o = &lane_obj[lane][i];
                if (!o->from_ln) continue;
                double end;
                int next = -1;
                for (int k = i + 1; k < lane_cnt[lane]; k++)
                    if (lane_obj[lane][k].from_ln) { next = k; break; }
                if (next >= 0) end = lane_obj[lane][next].time_ms;
                else end = c->measure_start_ms[o->measure + 1];
                BmsNote n = { o->time_ms, end, lane, o->wav, 1 };
                PUSH(notes, n_cnt, n_cap, n);
            }
        } else {   /* LNTYPE 1: トグル */
            int open = -1, open_measure = 0;
            for (int i = 0; i < lane_cnt[lane]; i++) {
                const LaneObj *o = &lane_obj[lane][i];
                if (!o->from_ln) continue;
                if (open < 0) {
                    BmsNote n = { o->time_ms, o->time_ms, lane, o->wav, 1 };
                    PUSH(notes, n_cnt, n_cap, n);
                    open = n_cnt - 1;
                    open_measure = o->measure;
                } else {
                    notes[open].end_ms = o->time_ms;
                    open = -1;
                }
            }
            if (open >= 0)   /* 終端のない LN は開始小節の終わりまで */
                notes[open].end_ms = c->measure_start_ms[open_measure + 1];
        }
        free(lane_obj[lane]);
    }

    c->notes = notes;
    c->note_count = n_cnt;
    if (n_cnt > 1) qsort(c->notes, (size_t)n_cnt, sizeof(BmsNote), note_cmp);
    if (c->bgm_count > 1) qsort(c->bgm, (size_t)c->bgm_count, sizeof(BmsBgmEvent), bgm_cmp);
    if (c->bga_count > 1) qsort(c->bga, (size_t)c->bga_count, sizeof(BmsBgaEvent), bga_cmp);

    if (err && err_size > 0) err[0] = '\0';
    return c;
}

void bms_free(BmsChart *chart)
{
    if (!chart) return;
    free(chart->notes);
    free(chart->bgm);
    free(chart->bga);
    free(chart->ghosts);
    free(chart->measure_start_ms);
    free(chart->tempo);
    free(chart);
}

double bms_bpm_at(const BmsChart *chart, double pos_ms)
{
    if (!chart->tempo || chart->tempo_count <= 0) return chart->bpm;
    double bpm = chart->tempo[0].bpm;
    for (int i = 0; i < chart->tempo_count; i++) {
        if (chart->tempo[i].time_ms <= pos_ms) bpm = chart->tempo[i].bpm;
        else break;
    }
    return bpm;
}
