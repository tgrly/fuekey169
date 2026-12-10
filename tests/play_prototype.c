/*
 * play_prototype.c - プレイ画面の描画プロトタイプ（ヘッドレス）
 *
 * 使い方: play_prototype <chart.bms/.bme> [time_ms] [out.png] [margin]
 *   time_ms に "-" を渡すと自動選択（密度最大の時刻）。
 *   margin 省略時は設定ファイルの bga_margin_mode（既定 4）を使う。
 *   設定ファイルは環境変数 FUEKEY169_CONFIG、無ければカレントの
 *   fuekey169.cfg。margin を渡した場合はそちらを優先する。
 *   margin: BGA 余白モード（design.md §9、余白はアクセントとして使う）
 *     0 = 従来（黒地＋引き伸ばし、後方互換用）
 *     1 = 案1 Juice オレンジ #F97316 単色面＋アスペクト維持
 *     2 = 案2 柑橘グラデーション面＋アスペクト維持
 *     3 = 案3 BGA 平均色の淡色面＋アスペクト維持
 *     4 = 案4 BGA 自身を拡大＋強ぼかししたアンビエント拡散面＋アスペクト維持
 *
 * SDL ソフトウェアレンダラで 1920x1080（16:9）のプレイ画面を
 * 1フレーム描き、PNG に書き出す。構成は確定仕様（Juice B・白基調）:
 *   左: 7keys レーン（スクラッチ＋7鍵、小節線、ノーツ、判定ライン、
 *       判定表示＋コンボ、FAST/SLOW）
 *   レーン脇: グルーヴゲージ（80% クリアゾーン＋破線マーカー）
 *   右: 16:9 BGA 領域（その時刻の土台 BGA 実画像を表示）
 *   下段: SCORE（20万点制）/ EX / 判定数 / BPM / 進行バー
 *
 * 時刻を省略すると「2000ms 窓内のノート数が最大の時刻」を自動で選ぶ。
 * 判定値はプロトタイプ用の仮置き（その時刻までのノートを全て
 * PGREAT とみなしたコンボ/ゲージ/スコア概算）で、実プレイの
 * judge 結果ではない。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "bms.h"
#include "sjis.h"
#include "fontpath.h"
#include "config.h"

#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

#define W 1920
#define H 1080

/* Juice B パレット（モック確定値） */
#define COL_BG      255, 255, 255, 255
#define COL_INK     26, 21, 18, 255
#define COL_MUTED   122, 118, 113, 255
#define COL_HAIR    224, 224, 224, 255
#define COL_LANE_G  242, 242, 244, 255
#define COL_ORANGE  249, 115, 22, 255
#define COL_ORANGE_D 234, 88, 12, 255
#define COL_SCR_BG  255, 241, 230, 255

static SDL_Renderer *g_ren;

/* 設定ファイルから BGA 余白モードを読む（既定 4 は config 側の既定値） */
static int configured_margin_mode(void)
{
    Config cfg;
    const char *path = getenv("FUEKEY169_CONFIG");
    if (!path || !*path) path = "fuekey169.cfg";
    config_load(&cfg, path);
    return cfg.bga_margin_mode;
}

/* ---------------- テキスト（stb_truetype） ---------------- */
typedef struct { stbtt_fontinfo info; unsigned char *data; } Font;
static Font g_font, g_bold;

static int font_load(Font *f, const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    f->data = malloc((size_t)sz);
    if (fread(f->data, 1, (size_t)sz, fp) != (size_t)sz) { fclose(fp); return 0; }
    fclose(fp);
    return stbtt_InitFont(&f->info, f->data,
                          stbtt_GetFontOffsetForIndex(f->data, 0));
}

static void draw_text(Font *f, const char *utf8, int x, int y_baseline,
                      float px, SDL_Color col)
{
    float scale = stbtt_ScaleForPixelHeight(&f->info, px);
    int cx = x;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p) {
        int cp;
        if (*p < 0x80) { cp = *p++; }
        else if ((*p & 0xE0) == 0xC0) { cp = (*p & 0x1F) << 6 | (p[1] & 0x3F); p += 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = (*p & 0x0F) << 12 | (p[1] & 0x3F) << 6 | (p[2] & 0x3F); p += 3; }
        else { cp = (*p & 0x07) << 18 | (p[1] & 0x3F) << 12 | (p[2] & 0x3F) << 6 | (p[3] & 0x3F); p += 4; }
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&f->info, cp, &adv, &lsb);
        int w, h, xo, yo;
        unsigned char *bm = stbtt_GetCodepointBitmap(
            &f->info, scale, scale, cp, &w, &h, &xo, &yo);
        if (bm) {
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(
                0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
            if (s) {
                Uint32 *px32 = (Uint32 *)s->pixels;
                Uint32 v = SDL_MapRGBA(s->format, col.r, col.g, col.b, 255);
                for (int i = 0; i < w * h; i++)
                    px32[i] = bm[i] ? (v & 0x00FFFFFFu) | ((Uint32)bm[i] << 24) : 0;
                SDL_Texture *t = SDL_CreateTextureFromSurface(g_ren, s);
                if (t) {
                    SDL_Rect d = { cx + xo, y_baseline + yo, w, h };
                    SDL_RenderCopy(g_ren, t, NULL, &d);
                    SDL_DestroyTexture(t);
                }
                SDL_FreeSurface(s);
            }
            stbtt_FreeBitmap(bm, NULL);
        }
        cx += (int)(adv * scale);
    }
}

static int text_width(Font *f, const char *utf8, float px)
{
    float scale = stbtt_ScaleForPixelHeight(&f->info, px);
    int w = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p) {
        int cp;
        if (*p < 0x80) { cp = *p++; }
        else if ((*p & 0xE0) == 0xC0) { cp = (*p & 0x1F) << 6 | (p[1] & 0x3F); p += 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = (*p & 0x0F) << 12 | (p[1] & 0x3F) << 6 | (p[2] & 0x3F); p += 3; }
        else { cp = (*p & 0x07) << 18 | (p[1] & 0x3F) << 12 | (p[2] & 0x3F) << 6 | (p[3] & 0x3F); p += 4; }
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&f->info, cp, &adv, &lsb);
        w += (int)(adv * scale);
    }
    return w;
}

/* ---------------- 図形ヘルパ ---------------- */
static void fill_rect(int x, int y, int w, int h, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    SDL_SetRenderDrawColor(g_ren, r, g, b, a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderFillRect(g_ren, &rc);
}
static void line_h(int x, int y, int w, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{ fill_rect(x, y, w, 1, r, g, b, a); }
static void line_v(int x, int y, int h, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{ fill_rect(x, y, 1, h, r, g, b, a); }

/* ---- BGA 余白（マージン）アクセント ----
 * 余白モード 1..3 用。BGA 枠 (bx,by,bw,bh) 全体を余白面で塗り、
 * その上にアスペクト維持でフィットした画像を中央に置く。
 * avg_* はモード3用に画像から計算した平均色（0-255）。 */
static void fill_bga_margin(int mode, int bx, int by, int bw, int bh,
                            int avg_r, int avg_g, int avg_b)
{
    if (mode == 1) {
        /* 案1: Juice オレンジ単色 */
        fill_rect(bx, by, bw, bh, COL_ORANGE);
    } else if (mode == 2) {
        /* 案2: 柑橘グラデーション（Juice ロゴマーク配色:
         * ピンク #FF9FD5 → 紫 #A57AED → オレンジ #F97316 → 黄 #FFBB45、
         * 左→右へ水平グラデーション） */
        static const int stops[4][3] = {
            { 255, 159, 213 }, { 165, 122, 237 },
            { 249, 115, 22 },  { 255, 187, 69 }
        };
        for (int x = 0; x < bw; x++) {
            double t = bw > 1 ? (double)x / (bw - 1) : 0.0;
            double seg = t * 3.0;
            int si = (int)seg;
            if (si > 2) si = 2;
            double ft = seg - si;
            int r = (int)lrint(stops[si][0] + (stops[si + 1][0] - stops[si][0]) * ft);
            int g = (int)lrint(stops[si][1] + (stops[si + 1][1] - stops[si][1]) * ft);
            int b = (int)lrint(stops[si][2] + (stops[si + 1][2] - stops[si][2]) * ft);
            fill_rect(bx + x, by, 1, bh, (Uint8)r, (Uint8)g, (Uint8)b, 255);
        }
    } else if (mode == 3) {
        /* 案3: BGA 平均色を白へ 72% 寄せた淡色（曲ごとに変わる） */
        int r = (int)lrint(avg_r * 0.28 + 255 * 0.72);
        int g = (int)lrint(avg_g * 0.28 + 255 * 0.72);
        int b = (int)lrint(avg_b * 0.28 + 255 * 0.72);
        fill_rect(bx, by, bw, bh, (Uint8)r, (Uint8)g, (Uint8)b, 255);
    } else {
        fill_rect(bx, by, bw, bh, 16, 13, 11, 255);
    }
}

/* ---- 案4: アンビエント拡散面（乱反射＋ぼかし） ----
 * 同じ BGA 画像を枠のアスペクトへフィル（中央クロップ）で縮小し、
 * 強いボックスブラーを複数回かけてから彩度×0.82・明度×0.95 に落とし、
 * 枠全体へ線形補間で引き伸ばして敷く。元の絵柄は判別できず、
 * 色の光が拡散したような面になる。
 * 鏡像反転のバリエーションは検討したが、アスペクトフィルは単一描画で
 * 継ぎ目自体が発生しないため、乱反射感は「フィル＋強ぼかし」で
 * 十分に得られると判断し採用しなかった（phase2-log.md 参照）。 */

/* RGBA バッファへの分離型ボックスブラー（端はクランプ） */
static void box_blur_rgba(unsigned char *px, int w, int h, int radius)
{
    unsigned char *tmp = malloc((size_t)w * h * 4);
    if (!tmp) return;
    for (int y = 0; y < h; y++) {           /* 水平 */
        for (int x = 0; x < w; x++) {
            int sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int k = -radius; k <= radius; k++) {
                int xx = x + k;
                if (xx < 0) xx = 0;
                if (xx >= w) xx = w - 1;
                const unsigned char *p = px + ((size_t)y * w + xx) * 4;
                sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3]; n++;
            }
            unsigned char *q = tmp + ((size_t)y * w + x) * 4;
            q[0] = (Uint8)(sr / n); q[1] = (Uint8)(sg / n);
            q[2] = (Uint8)(sb / n); q[3] = (Uint8)(sa / n);
        }
    }
    for (int y = 0; y < h; y++) {           /* 垂直 */
        for (int x = 0; x < w; x++) {
            int sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int k = -radius; k <= radius; k++) {
                int yy = y + k;
                if (yy < 0) yy = 0;
                if (yy >= h) yy = h - 1;
                const unsigned char *p = tmp + ((size_t)yy * w + x) * 4;
                sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3]; n++;
            }
            unsigned char *q = px + ((size_t)y * w + x) * 4;
            q[0] = (Uint8)(sr / n); q[1] = (Uint8)(sg / n);
            q[2] = (Uint8)(sb / n); q[3] = (Uint8)(sa / n);
        }
    }
    free(tmp);
}

static void draw_ambient_fill(const unsigned char *img, int iw, int ih,
                              int bx, int by, int bw, int bh)
{
    const int sw = 88, sh = 50;             /* 枠の約 1/12.5 に縮小 */
    unsigned char *small = malloc((size_t)sw * sh * 4);
    if (!small) return;
    /* アスペクトフィル: 枠比に合うよう中央クロップして双線形サンプル */
    double sc = (double)sw / iw > (double)sh / ih
                    ? (double)sw / iw : (double)sh / ih;
    double cw = sw / sc, chh = sh / sc;     /* 元画像側の切り出し寸法 */
    double ox = (iw - cw) / 2.0, oy = (ih - chh) / 2.0;
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            double fx = ox + (x + 0.5) / sc - 0.5;
            double fy = oy + (y + 0.5) / sc - 0.5;
            int x0 = (int)floor(fx), y0 = (int)floor(fy);
            double tx = fx - x0, ty = fy - y0;
            if (x0 < 0) { x0 = 0; tx = 0; }
            if (y0 < 0) { y0 = 0; ty = 0; }
            if (x0 > iw - 2) { x0 = iw - 2; tx = 1; }
            if (y0 > ih - 2) { y0 = ih - 2; ty = 1; }
            unsigned char *q = small + ((size_t)y * sw + x) * 4;
            for (int ch = 0; ch < 4; ch++) {
                double v00 = img[((size_t)y0 * iw + x0) * 4 + ch];
                double v10 = img[((size_t)y0 * iw + x0 + 1) * 4 + ch];
                double v01 = img[((size_t)(y0 + 1) * iw + x0) * 4 + ch];
                double v11 = img[((size_t)(y0 + 1) * iw + x0 + 1) * 4 + ch];
                double v = (v00 * (1 - tx) + v10 * tx) * (1 - ty)
                         + (v01 * (1 - tx) + v11 * tx) * ty;
                q[ch] = (Uint8)lrint(v);
            }
        }
    }
    /* 強いぼかし: 半径4のボックスブラーを3回（実効は広いガウス状） */
    for (int i = 0; i < 3; i++) box_blur_rgba(small, sw, sh, 4);
    /* 彩度×0.82・明度×0.95（拡散光らしく少しだけ落とす） */
    for (int i = 0; i < sw * sh; i++) {
        unsigned char *q = small + (size_t)i * 4;
        double lum = 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2];
        for (int ch = 0; ch < 3; ch++) {
            double v = (lum + (q[ch] - lum) * 0.82) * 0.95;
            q[ch] = (Uint8)lrint(v < 0 ? 0 : v > 255 ? 255 : v);
        }
        q[3] = 255;
    }
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(
        small, sw, sh, 32, sw * 4, SDL_PIXELFORMAT_RGBA32);
    if (s) {
        SDL_Texture *t = SDL_CreateTextureFromSurface(g_ren, s);
        if (t) {
            SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
            SDL_Rect d = { bx, by, bw, bh };
            SDL_RenderCopy(g_ren, t, NULL, &d);
            SDL_DestroyTexture(t);
        }
        SDL_FreeSurface(s);
    }
    free(small);
}

/* 本体 BGA の境界に落とす柔らかい影（外側へ 20px、内側へフェード） */
static void draw_fit_shadow(SDL_Rect d)
{
    const int depth = 20;
    for (int i = depth; i >= 1; i--) {
        Uint8 a = (Uint8)((depth - i + 1) * 3);   /* 最大 60 */
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, a);
        SDL_Rect r = { d.x - i, d.y - i, d.w + 2 * i, d.h + 2 * i };
        SDL_RenderDrawRect(g_ren, &r);
    }
}

/* レーンの物理順（左→右）: SCR, W1, B1, W2, B2, W3, B3, W4 */
static const int LANE_ORDER[8] = {
    BMS_LANE_SCRATCH, BMS_LANE_WHITE1, BMS_LANE_BLACK1, BMS_LANE_WHITE2,
    BMS_LANE_BLACK2, BMS_LANE_WHITE3, BMS_LANE_BLACK3, BMS_LANE_WHITE4
};
static const int LANE_W[8] = { 96, 66, 42, 66, 42, 66, 42, 66 };
static const char *LANE_KEY[8] = { "SCR", "Z", "S", "X", "D", "C", "F", "G" };

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart> [time_ms] [out.png]\n", argv[0]);
        return 2;
    }
    const char *out_path = "tests/output/play_prototype.png";
    int margin_mode = configured_margin_mode();
    char err[256];
    BmsChart *c = bms_load(argv[1], err, sizeof err);
    if (!c) { fprintf(stderr, "load failed: %s\n", err); return 2; }
    if (c->key_mode != 7) {
        fprintf(stderr, "note: chart key_mode=%d (prototype draws 7keys layout)\n",
                c->key_mode);
    }

    /* 時刻決定: ノート密度が最大の 2000ms 窓の開始時刻 */
    double T;
    if (argc >= 3 && strcmp(argv[2], "-") == 0) {
        /* "-" は自動時刻。out / margin は後続引数から取る */
        if (argc >= 4) out_path = argv[3];
        if (argc >= 5) margin_mode = atoi(argv[4]);
        int best = 0; T = 0.0;
        for (int i = 0; i < c->note_count; i++) {
            int cnt = 0;
            for (int j = i; j < c->note_count &&
                            c->notes[j].time_ms < c->notes[i].time_ms + 2000.0; j++)
                cnt++;
            if (cnt > best) { best = cnt; T = c->notes[i].time_ms; }
        }
        printf("auto time: %.0f ms (notes in next 2000ms: %d)\n", T, best);
    } else if (argc >= 3) {
        T = atof(argv[2]);
        if (argc >= 4) out_path = argv[3];
        if (argc >= 5) margin_mode = atoi(argv[4]);
    } else {
        int best = 0; T = 0.0;
        for (int i = 0; i < c->note_count; i++) {
            int cnt = 0;
            for (int j = i; j < c->note_count &&
                            c->notes[j].time_ms < c->notes[i].time_ms + 2000.0; j++)
                cnt++;
            if (cnt > best) { best = cnt; T = c->notes[i].time_ms; }
        }
        printf("auto time: %.0f ms (notes in next 2000ms: %d)\n", T, best);
    }

    if (margin_mode < 0 || margin_mode > 4) margin_mode = 4;

    /* その時刻の土台 BGA */
    const char *bga_name = NULL;
    for (int i = 0; i < c->bga_count; i++) {
        if (c->bga[i].kind == BMS_BGA_BASE && c->bga[i].time_ms <= T)
            bga_name = c->bmp_name[c->bga[i].bmp];
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("play_prototype",
                                       SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       W, H, SDL_WINDOW_HIDDEN);
    g_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);

    /* フォントパスはプラットフォーム解決に任せる（直書きしない）。
     * 探索順は src/platform/fontpath.h 参照: env → assets/fonts
     * 同梱 → OS 標準候補（macOS はヒラギノ等、Linux は Noto CJK →
     * DejaVu） */
    char font_r[1024], font_b[1024];
    if (!fontpath_find(0, font_r, sizeof font_r) ||
        !fontpath_find(1, font_b, sizeof font_b) ||
        !font_load(&g_font, font_r) || !font_load(&g_bold, font_b)) {
        fprintf(stderr, "font load failed (no usable font found)\n");
        return 1;
    }
    printf("fonts: regular=%s bold=%s\n", font_r, font_b);

    /* ---- 仮の判定値（全PGREAT 前提の概算。実 judge 結果ではない） ---- */
    int passed = 0;
    for (int i = 0; i < c->note_count; i++)
        if (c->notes[i].time_ms < T) passed++;
    int combo = passed;
    double gauge = 20.0 + 80.0 * (c->note_count ? (double)passed / c->note_count : 0.0);
    if (gauge > 98.0) gauge = 98.0;
    /* 20万点制の概算: 基礎プール15万の PGREAT 単価 + コンボボーナス概算 */
    int score = 0;
    if (c->note_count > 0) {
        double base = 150000.0 * passed / c->note_count;
        double cb_max = 10.0 * c->note_count - 55.0;
        double cb = cb_max > 0 ? 50000.0 *
            (10.0 * passed - (passed > 10 ? 45.0 : passed * (passed - 1) / 2.0))
            / cb_max : 0.0;
        if (cb > 50000.0) cb = 50000.0;
        score = (int)lrint(base + cb);
    }
    double bpm_now = bms_bpm_at(c, T);

    char title_u8[BMS_TEXT_LEN * 3], artist_u8[BMS_TEXT_LEN * 3],
         genre_u8[BMS_TEXT_LEN * 3];
    sjis_to_utf8(c->title, title_u8, sizeof title_u8);
    sjis_to_utf8(c->artist, artist_u8, sizeof artist_u8);
    sjis_to_utf8(c->genre, genre_u8, sizeof genre_u8);

    /* ================= 描画 ================= */
    fill_rect(0, 0, W, H, COL_BG);

    /* ---- 上部バー ---- */
    /* 柑橘マーク（オレンジ円＋スライス線） */
    {
        int cx = 52, cy = 40;
        for (int yy = -16; yy <= 16; yy++)
            for (int xx = -16; xx <= 16; xx++)
                if (xx * xx + yy * yy <= 16 * 16)
                    fill_rect(cx + xx, cy + yy, 1, 1, COL_ORANGE);
        line_h(cx - 16, cy, 32, 255, 255, 255, 255);
        line_v(cx, cy - 16, 32, 255, 255, 255, 255);
    }
    draw_text(&g_bold, "FUEKEY169", 84, 52, 30,
              (SDL_Color){ COL_INK });
    {
        char buf[2048];
        snprintf(buf, sizeof buf, "%s  /  %s", title_u8, artist_u8);
        draw_text(&g_font, buf, 300, 50, 26, (SDL_Color){ COL_INK });
        snprintf(buf, sizeof buf, "%s   7KEYS   SP Lv%d", genre_u8, c->playlevel);
        int wch = text_width(&g_font, buf, 22);
        draw_text(&g_font, buf, W - 60 - wch, 48, 22,
                  (SDL_Color){ COL_MUTED });
    }
    line_h(40, 76, W - 80, COL_HAIR);

    /* ---- レーン ---- */
    const int lane_x = 60, lane_y = 96, lane_h = 800, judge_y = lane_y + lane_h;
    int lane_xoff[8], lx = lane_x;
    for (int i = 0; i < 8; i++) { lane_xoff[i] = lx; lx += LANE_W[i]; }
    const int lane_w_total = lx - lane_x;
    /* レーン背景 */
    for (int i = 0; i < 8; i++) {
        int lane = LANE_ORDER[i];
        if (lane == BMS_LANE_SCRATCH)
            fill_rect(lane_xoff[i], lane_y, LANE_W[i], lane_h, COL_SCR_BG);
        else if (lane == BMS_LANE_BLACK1 || lane == BMS_LANE_BLACK2 ||
                 lane == BMS_LANE_BLACK3)
            fill_rect(lane_xoff[i], lane_y, LANE_W[i], lane_h, COL_LANE_G);
        else
            fill_rect(lane_xoff[i], lane_y, LANE_W[i], lane_h, COL_BG);
        line_v(lane_xoff[i], lane_y, lane_h, COL_HAIR);
    }
    line_v(lane_x + lane_w_total - 1, lane_y, lane_h, COL_HAIR);

    const double px_per_ms = 0.42;   /* ハイスピード相当（仮値） */
    /* 小節線 */
    for (int m = 0; m < c->measure_count; m++) {
        double dt = c->measure_start_ms[m] - T;
        int y = judge_y - (int)(dt * px_per_ms);
        if (y < lane_y - 20 || y > judge_y) continue;
        fill_rect(lane_x, y, lane_w_total, 1, 210, 208, 205, 255);
        char mb[16];
        snprintf(mb, sizeof mb, "%03d", m + 1);
        draw_text(&g_font, mb, lane_x + 4, y - 6, 15,
                  (SDL_Color){ COL_MUTED });
    }
    /* ノーツ */
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        int li = -1;
        for (int k = 0; k < 8; k++) if (LANE_ORDER[k] == n->lane) li = k;
        if (li < 0) continue;
        int x = lane_xoff[li] + 3, w = LANE_W[li] - 6;
        int y1 = judge_y - (int)((n->time_ms - T) * px_per_ms);
        if (n->is_ln) {
            int y2 = judge_y - (int)((n->end_ms - T) * px_per_ms);
            if (y2 > judge_y || y1 < lane_y) continue;
            int top = y2 < lane_y ? lane_y : y2;
            int bot = y1 > judge_y ? judge_y : y1;
            fill_rect(x, top, w, bot - top, 249, 115, 22, 110);
            fill_rect(x, bot - 8, w, 8, COL_ORANGE);
            fill_rect(x, top, w, 8, COL_ORANGE);
        } else {
            if (y1 < lane_y - 12 || y1 > judge_y) continue;
            if (n->lane == BMS_LANE_SCRATCH)
                fill_rect(x, y1 - 10, w, 10, COL_ORANGE);
            else if (LANE_ORDER[li] == BMS_LANE_BLACK1 ||
                     LANE_ORDER[li] == BMS_LANE_BLACK2 ||
                     LANE_ORDER[li] == BMS_LANE_BLACK3)
                fill_rect(x, y1 - 10, w, 10, 43, 40, 38, 255);
            else {
                fill_rect(x, y1 - 10, w, 10, 255, 255, 255, 255);
                fill_rect(x, y1 - 10, w, 2, COL_INK);
                fill_rect(x, y1 - 2, w, 2, COL_INK);
                line_v(x, y1 - 10, 10, COL_INK);
                line_v(x + w - 1, y1 - 10, 10, COL_INK);
            }
        }
    }
    /* 判定ライン＋キーキャップ */
    fill_rect(lane_x, judge_y, lane_w_total, 4, COL_ORANGE);
    for (int i = 0; i < 8; i++) {
        fill_rect(lane_xoff[i] + 3, judge_y + 12, LANE_W[i] - 6, 44,
                  247, 247, 247, 255);
        int kw = text_width(&g_bold, LANE_KEY[i], 17);
        draw_text(&g_bold, LANE_KEY[i],
                  lane_xoff[i] + (LANE_W[i] - kw) / 2, judge_y + 42, 17,
                  (SDL_Color){ COL_MUTED });
    }
    /* 判定表示＋コンボ＋FAST/SLOW */
    draw_text(&g_bold, "PGREAT", lane_x + 118, judge_y - 120, 54,
              (SDL_Color){ COL_ORANGE_D });
    {
        char buf[64];
        snprintf(buf, sizeof buf, "%d COMBO", combo);
        draw_text(&g_bold, buf, lane_x + 120, judge_y - 78, 30,
                  (SDL_Color){ COL_INK });
    }
    draw_text(&g_bold, "FAST", lane_x + lane_w_total - 78, judge_y - 128, 20,
              (SDL_Color){ 41, 151, 255, 255 });

    /* ---- グルーヴゲージ（縦・レーン脇） ---- */
    const int gx = lane_x + lane_w_total + 28, gw = 34;
    const int gy = lane_y, gh = lane_h;
    fill_rect(gx, gy, gw, gh, 240, 239, 238, 255);
    {
        int filled = (int)(gh * gauge / 100.0);
        /* 下からオレンジ→柑橘グラデーション風に段階描画 */
        for (int yy = 0; yy < filled; yy++) {
            double t = (double)yy / gh;
            Uint8 r = 249, g = (Uint8)(115 + 100 * t), b = 22;
            fill_rect(gx, judge_y - 1 - yy, gw, 1, r, g, b, 255);
        }
        /* セグメント目盛（2%刻み） */
        for (int yy = 0; yy < gh; yy += gh / 50)
            fill_rect(gx, gy + yy, gw, 1, 255, 255, 255, 160);
        /* 80% クリアゾーン破線 */
        int y80 = judge_y - (int)(gh * 0.80);
        for (int xx = gx - 8; xx < gx + gw + 8; xx += 8)
            fill_rect(xx, y80, 5, 2, COL_INK);
        draw_text(&g_bold, "80", gx + gw + 12, y80 + 6, 17,
                  (SDL_Color){ COL_INK });
        char buf[32];
        snprintf(buf, sizeof buf, "%.0f%%", gauge);
        int pw = text_width(&g_bold, buf, 22);
        draw_text(&g_bold, buf, gx + (gw - pw) / 2, gy - 14, 22,
                  (SDL_Color){ COL_INK });
        draw_text(&g_font, "GROOVE", gx - 6, judge_y + 44, 15,
                  (SDL_Color){ COL_MUTED });
    }

    /* ---- BGA（右・16:9） ---- */
    const int bx = 760, by = 96, bw = 1100, bh = 619;   /* 1100x619 ≒ 16:9 */
    int bga_drawn = 0;
    {
        /* 画像を先に読み、余白面（モード依存）→ 画像の順に描く。
         * モード 1..3 は Miyoo 版仕様のアスペクト維持フィットで、
         * 余った部分が余白面になる。モード 0 は従来（黒地＋引き伸ばし） */
        unsigned char *img = NULL;
        int iw = 0, ih = 0, ich = 0;
        int avg_r = 128, avg_g = 128, avg_b = 128;
        if (bga_name) {
            char path[1200];
            snprintf(path, sizeof path, "%s/%s", c->dir, bga_name);
            img = stbi_load(path, &iw, &ih, &ich, 4);
            if (img) {
                /* 平均色（16px 間引きサンプル）: モード3 の淡色用 */
                long sr = 0, sg = 0, sb = 0, sn = 0;
                for (int i = 0; i < iw * ih; i += 16) {
                    sr += img[i * 4 + 0]; sg += img[i * 4 + 1];
                    sb += img[i * 4 + 2]; sn++;
                }
                if (sn > 0) {
                    avg_r = (int)(sr / sn); avg_g = (int)(sg / sn);
                    avg_b = (int)(sb / sn);
                }
                printf("BGA %s: %dx%d avg=(%d,%d,%d) margin_mode=%d\n",
                       bga_name, iw, ih, avg_r, avg_g, avg_b, margin_mode);
            }
        }
        fill_bga_margin(margin_mode, bx, by, bw, bh, avg_r, avg_g, avg_b);
        if (img && margin_mode == 4)
            draw_ambient_fill(img, iw, ih, bx, by, bw, bh);
        SDL_Rect fit_d = { bx, by, bw, bh };
        int have_fit = 0;
        if (img) {
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(
                img, iw, ih, 32, iw * 4, SDL_PIXELFORMAT_RGBA32);
            if (s) {
                SDL_Texture *t = SDL_CreateTextureFromSurface(g_ren, s);
                if (t) {
                    SDL_Rect d;
                    if (margin_mode >= 1 && margin_mode <= 4) {
                        /* アスペクト維持フィット（中央寄せ） */
                        double sc = bw / (double)iw < bh / (double)ih
                                        ? bw / (double)iw : bh / (double)ih;
                        d.w = (int)lrint(iw * sc);
                        d.h = (int)lrint(ih * sc);
                        d.x = bx + (bw - d.w) / 2;
                        d.y = by + (bh - d.h) / 2;
                    } else {
                        /* モード0（従来）: 領域いっぱいに引き伸ばし */
                        d.x = bx; d.y = by; d.w = bw; d.h = bh;
                    }
                    SDL_RenderCopy(g_ren, t, NULL, &d);
                    SDL_DestroyTexture(t);
                    fit_d = d;
                    have_fit = 1;
                    bga_drawn = 1;
                }
                SDL_FreeSurface(s);
            }
            stbi_image_free(img);
        }
        /* 案4: 本体との境界に柔らかい影を落として馴染ませる */
        if (bga_drawn && margin_mode == 4 && have_fit)
            draw_fit_shadow(fit_d);
        /* 余白ラベル（モード 1..4 のみ、左余白の下隅に小さく） */
        if (bga_drawn && margin_mode >= 1 && margin_mode <= 4) {
            static const char *mlabel[5] = {
                "", "MARGIN A1 - JUICE ORANGE",
                "MARGIN A2 - CITRUS GRADIENT", "MARGIN A3 - BGA AVG TINT",
                "MARGIN A4 - AMBIENT BLUR"
            };
            if (margin_mode == 4)   /* 拡散面は明るさが不定なので下地を敷く */
                fill_rect(bx + 10, by + bh - 34, 252, 24, 0, 0, 0, 110);
            SDL_Color tc = margin_mode == 3
                ? (SDL_Color){ COL_INK } : (SDL_Color){ 255, 255, 255, 255 };
            draw_text(&g_bold, mlabel[margin_mode], bx + 18, by + bh - 18,
                      17, tc);
        }
    }
    if (!bga_drawn) {
        const char *msg = "BGA (no image at this time)";
        int mw = text_width(&g_font, msg, 24);
        draw_text(&g_font, msg, bx + (bw - mw) / 2, by + bh / 2, 24,
                  (SDL_Color){ 200, 195, 190, 255 });
    }
    /* BGA 枠＋アップスケールバッジ */
    {
        SDL_SetRenderDrawColor(g_ren, COL_HAIR);
        SDL_Rect fr = { bx, by, bw, bh };
        SDL_RenderDrawRect(g_ren, &fr);
        fill_rect(bx + bw - 172, by + bh - 44, 156, 30, 26, 21, 18, 220);
        draw_text(&g_bold, "AI UPSCALE x4", bx + bw - 158, by + bh - 22, 17,
                  (SDL_Color){ 255, 255, 255, 255 });
    }
    /* BGA 下: 曲情報 */
    {
        char buf[2048];
        snprintf(buf, sizeof buf, "%s", title_u8);
        draw_text(&g_bold, buf, bx, by + bh + 52, 40,
                  (SDL_Color){ COL_INK });
        snprintf(buf, sizeof buf, "%s  -  %s  -  BPM %.0f", artist_u8,
                 genre_u8, bpm_now);
        draw_text(&g_font, buf, bx, by + bh + 88, 22,
                  (SDL_Color){ COL_MUTED });
        if (bga_name) {
            snprintf(buf, sizeof buf, "BGA: %s", bga_name);
            draw_text(&g_font, buf, bx, by + bh + 118, 17,
                      (SDL_Color){ COL_MUTED });
        }
    }

    /* ---- 下段: スコア帯 ---- */
    const int fy = 972;
    line_h(40, fy - 18, W - 80, COL_HAIR);
    {
        char buf[128];
        draw_text(&g_font, "SCORE", 60, fy + 18, 17,
                  (SDL_Color){ COL_MUTED });
        snprintf(buf, sizeof buf, "%d", score);
        draw_text(&g_bold, buf, 60, fy + 62, 44, (SDL_Color){ COL_INK });
        draw_text(&g_font, "EX", 330, fy + 18, 17,
                  (SDL_Color){ COL_MUTED });
        snprintf(buf, sizeof buf, "%d", passed * 2);
        draw_text(&g_bold, buf, 330, fy + 62, 44, (SDL_Color){ COL_INK });

        /* 判定数 */
        const char *labels[5] = { "PGREAT", "GREAT", "GOOD", "BAD", "POOR" };
        int vals[5] = { passed, 0, 0, 0, 0 };
        int xx = 560;
        for (int i = 0; i < 5; i++) {
            draw_text(&g_font, labels[i], xx, fy + 18, 16,
                      (SDL_Color){ COL_MUTED });
            snprintf(buf, sizeof buf, "%d", vals[i]);
            draw_text(&g_bold, buf, xx, fy + 58, 30, (SDL_Color){ COL_INK });
            xx += 128;
        }
        /* BPM＋進行 */
        snprintf(buf, sizeof buf, "BPM %.0f", bpm_now);
        draw_text(&g_bold, buf, 1250, fy + 58, 30, (SDL_Color){ COL_INK });
        double prog = c->duration_ms > 0 ? T / c->duration_ms : 0.0;
        fill_rect(1420, fy + 34, 440, 8, 238, 237, 236, 255);
        fill_rect(1420, fy + 34, (int)(440 * prog), 8, COL_ORANGE);
        int mm = (int)(T / 60000), ss = (int)(T / 1000) % 60;
        int dm = (int)(c->duration_ms / 60000), ds = (int)(c->duration_ms / 1000) % 60;
        snprintf(buf, sizeof buf, "%d:%02d / %d:%02d", mm, ss, dm, ds);
        draw_text(&g_font, buf, 1420, fy + 72, 19,
                  (SDL_Color){ COL_MUTED });
        snprintf(buf, sizeof buf, "MAX COMBO %d", combo);
        int cw = text_width(&g_font, buf, 19);
        draw_text(&g_font, buf, 1860 - cw, fy + 72, 19,
                  (SDL_Color){ COL_MUTED });
    }

    SDL_RenderPresent(g_ren);

    /* ---- 読み戻して PNG 保存 ---- */
    SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(
        0, W, H, 32, SDL_PIXELFORMAT_RGBA32);
    int rc = 1;
    if (shot && SDL_RenderReadPixels(g_ren, NULL, SDL_PIXELFORMAT_RGBA32,
                                     shot->pixels, shot->pitch) == 0) {
        /* 出力ディレクトリを用意 */
        char dirbuf[1024];
        snprintf(dirbuf, sizeof dirbuf, "%s", out_path);
        char *slash = strrchr(dirbuf, '/');
        if (slash) {
            *slash = 0;
            char cmd[1100];
            snprintf(cmd, sizeof cmd, "mkdir -p \"%s\"", dirbuf);
            if (system(cmd) != 0) fprintf(stderr, "mkdir failed\n");
        }
        if (stbi_write_png(out_path, W, H, 4, shot->pixels, shot->pitch)) {
            printf("wrote %s (T=%.0fms, BGA=%s)\n", out_path, T,
                   bga_drawn ? bga_name : "(placeholder)");
            rc = 0;
        } else {
            fprintf(stderr, "png write failed: %s\n", out_path);
        }
    } else {
        fprintf(stderr, "readpixels failed: %s\n", SDL_GetError());
    }
    if (shot) SDL_FreeSurface(shot);
    bms_free(c);
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return rc;
}
