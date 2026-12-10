/*
 * realtime_test.c - プレイ画面の実時間ループ検証（ヘッドレス）
 *
 * 使い方: realtime_test <chart.bms/.bme> [sim_seconds] [font.ttf]
 *                        [margin_mode]
 *   margin_mode 省略時は設定ファイルの bga_margin_mode（既定 4）を
 *   使う。設定ファイルは環境変数 FUEKEY169_CONFIG、無ければ
 *   カレントの fuekey169.cfg。font.ttf に "-" を渡すと自動解決。
 *   margin_mode を渡した場合はそちらを優先する（0..4）。
 *
 * SDL ダミービデオ/オーディオ＋ sound 手動モードのマスタークロックで
 * 実譜面をオートプレイし、60fps 相当のフレームループで
 * 「レーン描画＋BGA合成（src/render/bga.c）＋テキスト（fontjp）」を
 * 毎フレーム描く。検証すること:
 *   1. フレームが落ちずに最後まで進む（全フレーム描画＋present 完了）
 *   2. 判定・スコアが core_test と同じ流儀のオフライン参照実行
 *      （10ms 刻み sim）と一致する
 *   3. player の発火数が、その時刻までに到来したノート/BGM 数と一致
 *   4. 処理時間の内訳（update / draw / BGA / present の平均・最大）
 * 途中の複数時刻で PNG スナップショットを tests/output/ に残す。
 *
 * 音はダミードライバ＋手動モードで「鳴らないがクロックは進む」。
 * 実音・実ウィンドウの確認は macOS 実機側の範囲。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "bms.h"
#include "bmson.h"
#include "judge.h"
#include "player.h"
#include "sound.h"
#include "sjis.h"
#include "bga.h"
#include "fontjp.h"
#include "fontpath.h"
#include "config.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#define W 1920
#define H 1080
#define FRAMES_PER_SEC 60
#define PUMP_FRAMES (SOUND_RATE / FRAMES_PER_SEC)   /* 735 */

#define COL_INK     26, 21, 18
#define COL_MUTED   122, 118, 113
#define COL_ORANGE  249, 115, 22
#define COL_ORANGE_D 234, 88, 12

static SDL_Renderer *g_ren;
static FontJp *g_font, *g_bold;

static void fill_rect(int x, int y, int w, int h,
                      Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    SDL_SetRenderDrawColor(g_ren, r, g, b, a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderFillRect(g_ren, &rc);
}

/* レーンの物理順（play_prototype と同一） */
static const int LANE_ORDER[8] = {
    BMS_LANE_SCRATCH, BMS_LANE_WHITE1, BMS_LANE_BLACK1, BMS_LANE_WHITE2,
    BMS_LANE_BLACK2, BMS_LANE_WHITE3, BMS_LANE_BLACK3, BMS_LANE_WHITE4
};
static const int LANE_W[8] = { 96, 66, 42, 66, 42, 66, 42, 66 };
static const char *LANE_KEY[8] = { "SCR", "Z", "S", "X", "D", "C", "F", "G" };
static const char *JUDGE_NAME[JUDGE_KIND_COUNT] = {
    "PGREAT", "GREAT", "GOOD", "BAD", "POOR", "POOR"
};
static const int JUDGE_COL[JUDGE_KIND_COUNT][3] = {
    { 234, 88, 12 }, { 249, 115, 22 }, { 26, 21, 18 },
    { 122, 118, 113 }, { 122, 118, 113 }, { 122, 118, 113 }
};

/* ---------------- sim イベント（core_test と同一流儀） ---------------- */
typedef struct { double time; int lane; int is_release; } SimEvent;
static int sim_cmp(const void *a, const void *b)
{
    const SimEvent *x = a, *y = b;
    if (x->time != y->time) return x->time < y->time ? -1 : 1;
    return y->is_release - x->is_release;
}
static SimEvent *sim_build(const BmsChart *c, int *out_count)
{
    SimEvent *ev = malloc(sizeof(SimEvent) * (size_t)(c->note_count * 2 + 1));
    int ec = 0;
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        ev[ec++] = (SimEvent){ n->time_ms, n->lane, 0 };
        double rel = n->is_ln ? n->end_ms + 30.0 : n->time_ms + 30.0;
        for (int k = i + 1; k < c->note_count; k++) {
            if (c->notes[k].lane == n->lane) {
                if (rel > c->notes[k].time_ms) rel = c->notes[k].time_ms;
                break;
            }
        }
        ev[ec++] = (SimEvent){ rel, n->lane, 1 };
    }
    qsort(ev, (size_t)ec, sizeof(SimEvent), sim_cmp);
    *out_count = ec;
    return ev;
}

/* オフライン参照（core_test の judge ループを end_pos まで） */
static void reference_judge(const BmsChart *c, const SimEvent *ev, int ec,
                            double end_pos, Judge *out)
{
    judge_init(out, c);
    int ei = 0;
    for (double pos = 0.0; pos <= end_pos; pos += 10.0) {
        judge_update(out, pos);
        while (ei < ec && ev[ei].time <= pos) {
            judge_update(out, ev[ei].time);
            if (ev[ei].is_release) judge_release(out, ev[ei].lane, ev[ei].time);
            else { JudgeEvent jev; judge_press(out, ev[ei].lane, ev[ei].time, &jev); }
            ei++;
        }
    }
    judge_update(out, end_pos);
}

/* ---------------- 1フレーム描画 ---------------- */
static double g_bga_ms;   /* 直近フレームの bga_render 所要 */
static double g_margin_ms; /* 直近フレームの余白面＋合成 所要 */
static int    g_margin_mode = 4;

/* 設定ファイルから BGA 余白モードを読む（既定 4 は config 側の既定値） */
static int configured_margin_mode(void)
{
    Config cfg;
    const char *path = getenv("FUEKEY169_CONFIG");
    if (!path || !*path) path = "fuekey169.cfg";
    config_load(&cfg, path);
    return cfg.bga_margin_mode;
}

/* ---- BGA 余白（マージン）アクセント: realtime 適用 ----
 * モード 1..4 は余白面を先に敷き、bga_render を「実際に絵がある
 * 矩形（フィット矩形の和集合）」へ向けて呼ぶことで余白を残す。
 * モード 4（ぼかし拡散）は play_prototype と同じ生成方法（88x50 へ
 * アスペクトフィル縮小→半径4ボックスブラー3回→彩度x0.82・明度x0.95）。
 * 動画/アニメーション BGA では毎フレーム再生成せず、表示画像が
 * 変わっても最大で AMBIENT_UPDATE_INTERVAL_FRAMES に 1 回だけにし、
 * 新候補を 35% だけ混ぜる時間方向の平滑化でちらつきを抑える。
 * 静止画 BGA（同一画像が続く間）は初回生成のみで再生成しない。 */
#define AMBIENT_W 88
#define AMBIENT_H 50
#define AMBIENT_UPDATE_INTERVAL_FRAMES 10  /* 60fps で約 167ms */
#define AMBIENT_NEW_WEIGHT 0.35            /* 新候補 35% / 既存 65% */

static SDL_Texture *g_ambient_tex;         /* 拡散面テクスチャ */
static unsigned char g_ambient_px[AMBIENT_W * AMBIENT_H * 4];
static int    g_ambient_valid;
static int    g_ambient_src_id = -1;
static double g_ambient_src_since = -1.0;
static long   g_margin_frame;              /* render 回数（フレーム数） */
static long   g_ambient_next_update;       /* 次に再生成してよいフレーム */
static long   g_ambient_updates;           /* 再生成回数 */
static double g_ambient_update_total_ms;   /* 再生成コスト合計 */
static double g_ambient_update_max_ms;     /* 再生成コスト最大 */

static int g_avg_src_id = -1;              /* モード3 平均色キャッシュ */
static double g_avg_src_since = -1.0;
static int g_avg_r = 128, g_avg_g = 128, g_avg_b = 128;

static int rt_image_ok(const BgaBank *bank, int id)
{
    return id >= 0 && id < BMS_MAX_DEFS && bank->loaded[id] &&
           !bank->images[id].is_movie && bank->images[id].surf != NULL;
}

/* 表示の主役になる画像（土台→レイヤー→ミスの順）。余白生成の元 */
static const BgaImage *rt_primary_image(const BgaBank *bank,
                                        const BgaState *st, int *out_id)
{
    int ids[3];
    ids[0] = st->base_bmp;
    ids[1] = st->layer_bmp;
    ids[2] = st->miss_visible ? st->miss_bmp : -1;
    for (int i = 0; i < 3; i++) {
        if (rt_image_ok(bank, ids[i])) {
            if (out_id) *out_id = ids[i];
            return &bank->images[ids[i]];
        }
    }
    if (out_id) *out_id = -1;
    return NULL;
}

/* bga.c の bga_fit_rect と同式のアスペクト維持フィット矩形 */
static void rt_fit_rect(const BgaImage *img, const SDL_Rect *area,
                        SDL_Rect *dst)
{
    int iw = img->w, ih = img->h;
    if (iw < 1 || ih < 1) { *dst = *area; return; }
    int dw = area->w;
    int dh = (int)((double)dw * ih / iw);
    if (dh > area->h) {
        dh = area->h;
        dw = (int)((double)dh * iw / ih);
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    dst->x = area->x + (area->w - dw) / 2;
    dst->y = area->y + (area->h - dh) / 2;
    dst->w = dw;
    dst->h = dh;
}

/* 表示中画像すべてのフィット矩形の和集合（合成の切り出し範囲） */
static int rt_content_union(const BgaBank *bank, const BgaState *st,
                            const SDL_Rect *area, SDL_Rect *out)
{
    int ids[3];
    ids[0] = st->base_bmp;
    ids[1] = st->layer_bmp;
    ids[2] = st->miss_visible ? st->miss_bmp : -1;
    int have = 0;
    for (int i = 0; i < 3; i++) {
        if (!rt_image_ok(bank, ids[i])) continue;
        SDL_Rect d;
        rt_fit_rect(&bank->images[ids[i]], area, &d);
        if (!have) {
            *out = d;
            have = 1;
        } else {
            int x1 = out->x < d.x ? out->x : d.x;
            int y1 = out->y < d.y ? out->y : d.y;
            int x2 = out->x + out->w > d.x + d.w ? out->x + out->w
                                                 : d.x + d.w;
            int y2 = out->y + out->h > d.y + d.h ? out->y + out->h
                                                 : d.y + d.h;
            out->x = x1; out->y = y1; out->w = x2 - x1; out->h = y2 - y1;
        }
    }
    return have;
}

/* RGBA バッファへの分離型ボックスブラー（play_prototype と同一） */
static void rt_box_blur_rgba(unsigned char *px, int w, int h, int radius)
{
    unsigned char *tmp = malloc((size_t)w * h * 4);
    if (!tmp) return;
    for (int y = 0; y < h; y++) {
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
    for (int y = 0; y < h; y++) {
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

static void rt_sample(const BgaImage *img, int x, int y, int out[4])
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= img->w) x = img->w - 1;
    if (y >= img->h) y = img->h - 1;
    bga_image_pixel(img, x, y, &out[0], &out[1], &out[2], &out[3]);
}

/* 拡散面の新候補を生成する（play_prototype の draw_ambient_fill と同式） */
static void rt_ambient_candidate(const BgaImage *img,
                                 unsigned char *small)
{
    const int sw = AMBIENT_W, sh = AMBIENT_H;
    const int iw = img->w, ih = img->h;
    double sc = (double)sw / iw > (double)sh / ih
                    ? (double)sw / iw : (double)sh / ih;
    double cw = sw / sc, chh = sh / sc;
    double ox = (iw - cw) / 2.0, oy = (ih - chh) / 2.0;
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            double fx = ox + (x + 0.5) / sc - 0.5;
            double fy = oy + (y + 0.5) / sc - 0.5;
            int x0 = (int)floor(fx), y0 = (int)floor(fy);
            double tx = fx - x0, ty = fy - y0;
            int v[4][4];
            rt_sample(img, x0,     y0,     v[0]);
            rt_sample(img, x0 + 1, y0,     v[1]);
            rt_sample(img, x0,     y0 + 1, v[2]);
            rt_sample(img, x0 + 1, y0 + 1, v[3]);
            unsigned char *q = small + ((size_t)y * sw + x) * 4;
            for (int ch = 0; ch < 4; ch++) {
                double val = (v[0][ch] * (1 - tx) + v[1][ch] * tx) * (1 - ty)
                           + (v[2][ch] * (1 - tx) + v[3][ch] * tx) * ty;
                q[ch] = (Uint8)lrint(val < 0 ? 0 : val > 255 ? 255 : val);
            }
        }
    }
    for (int i = 0; i < 3; i++) rt_box_blur_rgba(small, sw, sh, 4);
    for (int i = 0; i < sw * sh; i++) {
        unsigned char *q = small + (size_t)i * 4;
        double lum = 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2];
        for (int ch = 0; ch < 3; ch++) {
            double v = (lum + (q[ch] - lum) * 0.82) * 0.95;
            q[ch] = (Uint8)lrint(v < 0 ? 0 : v > 255 ? 255 : v);
        }
        q[3] = 255;
    }
}

/* 拡散面の低頻度更新＋時間方向平滑化。コストは統計に積む */
static void rt_ambient_update(const BgaImage *img, int src_id,
                              double src_since)
{
    if (!img || !img->surf) { g_ambient_valid = 0; return; }
    int changed = !g_ambient_valid || src_id != g_ambient_src_id ||
                  src_since != g_ambient_src_since;
    if (!changed) return;                       /* 静止画は初回のみ */
    if (g_ambient_valid && g_margin_frame < g_ambient_next_update)
        return;                                 /* 低頻度化: 旧面を保持 */

    Uint64 t0 = SDL_GetPerformanceCounter();
    unsigned char candidate[AMBIENT_W * AMBIENT_H * 4];
    rt_ambient_candidate(img, candidate);
    if (g_ambient_valid) {
        /* 時間方向の平滑化: 新候補 35% / 既存 65% */
        for (int i = 0; i < AMBIENT_W * AMBIENT_H * 4; i++) {
            if ((i & 3) == 3) { g_ambient_px[i] = 255; continue; }
            g_ambient_px[i] = (Uint8)lrint(
                candidate[i] * AMBIENT_NEW_WEIGHT +
                g_ambient_px[i] * (1.0 - AMBIENT_NEW_WEIGHT));
        }
    } else {
        memcpy(g_ambient_px, candidate, sizeof(g_ambient_px));
    }
    if (!g_ambient_tex) {
        g_ambient_tex = SDL_CreateTexture(
            g_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
            AMBIENT_W, AMBIENT_H);
        if (g_ambient_tex)
            SDL_SetTextureScaleMode(g_ambient_tex, SDL_ScaleModeLinear);
    }
    if (g_ambient_tex)
        SDL_UpdateTexture(g_ambient_tex, NULL, g_ambient_px, AMBIENT_W * 4);
    double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                (double)SDL_GetPerformanceFrequency();
    g_ambient_updates++;
    g_ambient_update_total_ms += ms;
    if (ms > g_ambient_update_max_ms) g_ambient_update_max_ms = ms;
    g_ambient_valid = 1;
    g_ambient_src_id = src_id;
    g_ambient_src_since = src_since;
    g_ambient_next_update = g_margin_frame + AMBIENT_UPDATE_INTERVAL_FRAMES;
}

/* 余白面だけを area 全体へ描く（モード 1..4） */
static void rt_draw_margin_background(BgaBank *bank, const BgaState *st,
                                      const SDL_Rect *area)
{
    if (g_margin_mode == 1) {
        fill_rect(area->x, area->y, area->w, area->h, 249, 115, 22, 255);
        return;
    }
    if (g_margin_mode == 2) {
        static const int stops[4][3] = {
            { 255, 159, 213 }, { 165, 122, 237 },
            { 249, 115, 22 },  { 255, 187, 69 }
        };
        for (int x = 0; x < area->w; x++) {
            double t = area->w > 1 ? (double)x / (area->w - 1) : 0.0;
            double seg = t * 3.0;
            int si = (int)seg;
            if (si > 2) si = 2;
            double ft = seg - si;
            int r = (int)lrint(stops[si][0] + (stops[si + 1][0] - stops[si][0]) * ft);
            int g = (int)lrint(stops[si][1] + (stops[si + 1][1] - stops[si][1]) * ft);
            int b = (int)lrint(stops[si][2] + (stops[si + 1][2] - stops[si][2]) * ft);
            fill_rect(area->x + x, area->y, 1, area->h,
                      (Uint8)r, (Uint8)g, (Uint8)b, 255);
        }
        return;
    }
    int src_id = -1;
    const BgaImage *img = rt_primary_image(bank, st, &src_id);
    double src_since = src_id == st->base_bmp ? st->base_since_ms
                                              : st->layer_since_ms;
    if (g_margin_mode == 3) {
        if (!img) {
            fill_rect(area->x, area->y, area->w, area->h, 16, 13, 11, 255);
            return;
        }
        if (src_id != g_avg_src_id || src_since != g_avg_src_since) {
            long sr = 0, sg = 0, sb = 0, sn = 0;
            long total = (long)img->w * img->h;
            for (long i = 0; i < total; i += 16) {
                int px[4];
                rt_sample(img, (int)(i % img->w), (int)(i / img->w), px);
                sr += px[0]; sg += px[1]; sb += px[2]; sn++;
            }
            if (sn > 0) {
                g_avg_r = (int)(sr / sn); g_avg_g = (int)(sg / sn);
                g_avg_b = (int)(sb / sn);
            }
            g_avg_src_id = src_id;
            g_avg_src_since = src_since;
        }
        fill_rect(area->x, area->y, area->w, area->h,
                  (Uint8)lrint(g_avg_r * 0.28 + 255 * 0.72),
                  (Uint8)lrint(g_avg_g * 0.28 + 255 * 0.72),
                  (Uint8)lrint(g_avg_b * 0.28 + 255 * 0.72), 255);
        return;
    }
    /* モード 4: ぼかし拡散 */
    if (img) rt_ambient_update(img, src_id, src_since);
    if (g_ambient_valid && g_ambient_tex) {
        SDL_RenderCopy(g_ren, g_ambient_tex, NULL, area);
    } else {
        fill_rect(area->x, area->y, area->w, area->h, 16, 13, 11, 255);
    }
}

/* 本体 BGA の境界に落とす柔らかい影（play_prototype と同一） */
static void rt_draw_fit_shadow(SDL_Rect d)
{
    const int depth = 20;
    for (int i = depth; i >= 1; i--) {
        Uint8 a = (Uint8)((depth - i + 1) * 3);   /* 最大 60 */
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, a);
        SDL_Rect r = { d.x - i, d.y - i, d.w + 2 * i, d.h + 2 * i };
        SDL_RenderDrawRect(g_ren, &r);
    }
}

/* bga_render ＋余白モードの合成。g_bga_ms / g_margin_ms を更新する。
 * 合成方式: 先に余白面を area 全体へ描き、その後 bga_render を
 * 「表示中画像のフィット矩形の和集合」へ向けて呼ぶ。bga_render は
 * 渡した矩形を黒で塗って画像をフィットさせるため、和集合の内側は
 * 従来どおり、外側は余白面が残る。和集合が土台1枚だけなら結果は
 * 従来と一致する（土台とレイヤーのアスペクトが違う場合のみ、
 * レイヤーのフィット基準が和集合矩形になる差が出る）。
 * オフスクリーン経由の合成も試したが、このVMの SDL ソフトウェア
 * レンダラではレンダーターゲットへの描画だけで平均約14ms/フレーム
 * 増えたため不採用（phase2-log.md に実測を記録） */
static void rt_render_bga(BgaBank *bank, const BgaState *st,
                          const SDL_Rect *area)
{
    g_margin_frame++;
    if (g_margin_mode == 0) {
        Uint64 t0 = SDL_GetPerformanceCounter();
        bga_render(g_ren, bank, st, area);
        g_bga_ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                   (double)SDL_GetPerformanceFrequency();
        g_margin_ms = 0.0;
        return;
    }
    Uint64 m0 = SDL_GetPerformanceCounter();
    rt_draw_margin_background(bank, st, area);
    g_margin_ms = (double)(SDL_GetPerformanceCounter() - m0) * 1000.0 /
                  (double)SDL_GetPerformanceFrequency();

    SDL_Rect content;
    if (rt_content_union(bank, st, area, &content)) {
        Uint64 t0 = SDL_GetPerformanceCounter();
        bga_render(g_ren, bank, st, &content);
        g_bga_ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                   (double)SDL_GetPerformanceFrequency();
        if (g_margin_mode == 4) {
            int pid = -1;
            const BgaImage *primary = rt_primary_image(bank, st, &pid);
            if (primary) {
                SDL_Rect fit;
                rt_fit_rect(primary, area, &fit);
                rt_draw_fit_shadow(fit);
            }
        }
    } else {
        g_bga_ms = 0.0;
    }
}

static void rt_margin_cleanup(void)
{
    if (g_ambient_tex) SDL_DestroyTexture(g_ambient_tex);
    g_ambient_tex = NULL;
}

static void draw_frame(const BmsChart *c, Judge *jg, Player *pl,
                       BgaBank *bank, double pos, double last_poor_ms,
                       const char *title_u8, const char *artist_u8,
                       const char *genre_u8)
{
    fill_rect(0, 0, W, H, 255, 255, 255, 255);

    /* 上部バー */
    fill_rect(36, 24, 32, 32, COL_ORANGE, 255);
    if (g_bold) fontjp_draw(g_bold, g_ren, 84, 24, "FUEKEY169", 30, COL_INK);
    {
        char buf[2048];
        snprintf(buf, sizeof buf, "%s  /  %s", title_u8, artist_u8);
        if (g_font) fontjp_draw(g_font, g_ren, 300, 27, buf, 26, COL_INK);
        snprintf(buf, sizeof buf, "%s   7KEYS   SP Lv%d", genre_u8, c->playlevel);
        if (g_font) {
            int wch = fontjp_text_width(g_font, buf, 22);
            fontjp_draw(g_font, g_ren, W - 60 - wch, 29, buf, 22, COL_MUTED);
        }
    }
    fill_rect(40, 76, W - 80, 1, 224, 224, 224, 255);

    /* レーン */
    const int lane_x = 60, lane_y = 96, lane_h = 800, judge_y = lane_y + lane_h;
    int lane_xoff[8], lx = lane_x;
    for (int i = 0; i < 8; i++) { lane_xoff[i] = lx; lx += LANE_W[i]; }
    const int lane_w_total = lx - lane_x;
    for (int i = 0; i < 8; i++) {
        int lane = LANE_ORDER[i];
        if (lane == BMS_LANE_SCRATCH)
            fill_rect(lane_xoff[i], lane_y, LANE_W[i], lane_h, 255, 241, 230, 255);
        else if (lane == BMS_LANE_BLACK1 || lane == BMS_LANE_BLACK2 ||
                 lane == BMS_LANE_BLACK3)
            fill_rect(lane_xoff[i], lane_y, LANE_W[i], lane_h, 242, 242, 244, 255);
        else
            fill_rect(lane_xoff[i], lane_y, LANE_W[i], lane_h, 255, 255, 255, 255);
        fill_rect(lane_xoff[i], lane_y, 1, lane_h, 224, 224, 224, 255);
    }
    fill_rect(lane_x + lane_w_total - 1, lane_y, 1, lane_h, 224, 224, 224, 255);

    const double px_per_ms = 0.42;
    for (int m = 0; m < c->measure_count; m++) {
        double dt = c->measure_start_ms[m] - pos;
        int y = judge_y - (int)(dt * px_per_ms);
        if (y < lane_y - 20 || y > judge_y) continue;
        fill_rect(lane_x, y, lane_w_total, 1, 210, 208, 205, 255);
        char mb[16];
        snprintf(mb, sizeof mb, "%03d", m + 1);
        if (g_font) fontjp_draw(g_font, g_ren, lane_x + 4, y - 18, mb, 15, COL_MUTED);
    }
    /* ノーツ（判定状態で色分け: 済みは描かない） */
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        if (n->time_ms < pos - 50.0) {
            if (!n->is_ln || n->end_ms < pos - 50.0) continue;
        }
        if (n->time_ms - pos > lane_h / px_per_ms + 100.0) break;
        int st = judge_note_state(jg, i);
        if (st == JUDGE_NOTE_DONE) continue;
        int li = -1;
        for (int k = 0; k < 8; k++) if (LANE_ORDER[k] == n->lane) li = k;
        if (li < 0) continue;
        int x = lane_xoff[li] + 3, w = LANE_W[li] - 6;
        int y1 = judge_y - (int)((n->time_ms - pos) * px_per_ms);
        if (n->is_ln) {
            int y2 = judge_y - (int)((n->end_ms - pos) * px_per_ms);
            if (y2 > judge_y || y1 < lane_y) continue;
            int top = y2 < lane_y ? lane_y : y2;
            int bot = y1 > judge_y ? judge_y : y1;
            fill_rect(x, top, w, bot - top, 249, 115, 22, 110);
            fill_rect(x, bot - 8, w, 8, COL_ORANGE, 255);
            fill_rect(x, top, w, 8, COL_ORANGE, 255);
        } else {
            if (y1 < lane_y - 12 || y1 > judge_y) continue;
            if (n->lane == BMS_LANE_SCRATCH)
                fill_rect(x, y1 - 10, w, 10, COL_ORANGE, 255);
            else if (LANE_ORDER[li] == BMS_LANE_BLACK1 ||
                     LANE_ORDER[li] == BMS_LANE_BLACK2 ||
                     LANE_ORDER[li] == BMS_LANE_BLACK3)
                fill_rect(x, y1 - 10, w, 10, 43, 40, 38, 255);
            else {
                fill_rect(x, y1 - 10, w, 10, 255, 255, 255, 255);
                fill_rect(x, y1 - 10, w, 2, COL_INK, 255);
                fill_rect(x, y1 - 2, w, 2, COL_INK, 255);
                fill_rect(x, y1 - 10, 1, 10, COL_INK, 255);
                fill_rect(x + w - 1, y1 - 10, 1, 10, COL_INK, 255);
            }
        }
    }
    /* キービーム（player の flash）＋判定ライン＋キーキャップ */
    for (int i = 0; i < 8; i++) {
        int lane = LANE_ORDER[i];
        if (pl->flash_until[lane] > pos)
            fill_rect(lane_xoff[i] + 3, lane_y, LANE_W[i] - 6, lane_h,
                      249, 115, 22, 40);
    }
    fill_rect(lane_x, judge_y, lane_w_total, 4, COL_ORANGE, 255);
    for (int i = 0; i < 8; i++) {
        fill_rect(lane_xoff[i] + 3, judge_y + 12, LANE_W[i] - 6, 44,
                  247, 247, 247, 255);
        if (g_bold) {
            int kw = fontjp_text_width(g_bold, LANE_KEY[i], 17);
            fontjp_draw(g_bold, g_ren, lane_xoff[i] + (LANE_W[i] - kw) / 2,
                        judge_y + 24, LANE_KEY[i], 17, COL_MUTED);
        }
    }
    /* 判定表示＋コンボ＋FAST/SLOW（実 judge の last_*） */
    if (jg->last_kind >= 0 && pos - jg->last_pos_ms < 500.0) {
        const int *col = JUDGE_COL[jg->last_kind];
        if (g_bold) {
            fontjp_draw(g_bold, g_ren, lane_x + 118, judge_y - 170,
                        JUDGE_NAME[jg->last_kind], 54,
                        (Uint8)col[0], (Uint8)col[1], (Uint8)col[2]);
            char buf[64];
            snprintf(buf, sizeof buf, "%d COMBO", jg->combo);
            fontjp_draw(g_bold, g_ren, lane_x + 120, judge_y - 108, buf, 30,
                        COL_INK);
            if (jg->last_dir == JUDGE_DIR_FAST)
                fontjp_draw(g_bold, g_ren, lane_x + lane_w_total - 78,
                            judge_y - 150, "FAST", 20, 41, 151, 255);
            else if (jg->last_dir == JUDGE_DIR_SLOW)
                fontjp_draw(g_bold, g_ren, lane_x + lane_w_total - 78,
                            judge_y - 150, "SLOW", 20, 234, 88, 12);
        }
    }

    /* グルーヴゲージ */
    const int gx = lane_x + lane_w_total + 28, gw = 34;
    const int gy = lane_y, gh = lane_h;
    fill_rect(gx, gy, gw, gh, 240, 239, 238, 255);
    {
        int filled = (int)(gh * jg->gauge / 100.0);
        for (int yy = 0; yy < filled; yy++) {
            double t = (double)yy / gh;
            fill_rect(gx, judge_y - 1 - yy, gw, 1,
                      249, (Uint8)(115 + 100 * t), 22, 255);
        }
        for (int yy = 0; yy < gh; yy += gh / 50)
            fill_rect(gx, gy + yy, gw, 1, 255, 255, 255, 160);
        int y80 = judge_y - (int)(gh * 0.80);
        for (int xx = gx - 8; xx < gx + gw + 8; xx += 8)
            fill_rect(xx, y80, 5, 2, COL_INK, 255);
        if (g_bold) {
            char buf[32];
            fontjp_draw(g_bold, g_ren, gx + gw + 12, y80 - 6, "80", 17, COL_INK);
            snprintf(buf, sizeof buf, "%.0f%%", jg->gauge);
            int pw = fontjp_text_width(g_bold, buf, 22);
            fontjp_draw(g_bold, g_ren, gx + (gw - pw) / 2, gy - 32, buf, 22,
                        COL_INK);
        }
        if (g_font) fontjp_draw(g_font, g_ren, gx - 6, judge_y + 24, "GROOVE",
                                15, COL_MUTED);
    }

    /* BGA（右・16:9）: 移植版 bga_render ＋余白モードで合成 */
    const SDL_Rect bga_area = { 760, 96, 1100, 619 };
    {
        BgaState st;
        bga_state_at(c, pos, last_poor_ms, &st);
        rt_render_bga(bank, &st, &bga_area);
    }
    {
        SDL_SetRenderDrawColor(g_ren, 224, 224, 224, 255);
        SDL_Rect fr = bga_area;
        SDL_RenderDrawRect(g_ren, &fr);
        fill_rect(760 + 1100 - 172, 96 + 619 - 44, 156, 30, 26, 21, 18, 220);
        if (g_bold) fontjp_draw(g_bold, g_ren, 760 + 1100 - 158, 96 + 619 - 38,
                                "AI UPSCALE x4", 17, 255, 255, 255);
        char buf[2048];
        snprintf(buf, sizeof buf, "%s", title_u8);
        if (g_bold) fontjp_draw(g_bold, g_ren, 760, 96 + 619 + 14, buf, 40,
                                COL_INK);
        snprintf(buf, sizeof buf, "%s  -  %s  -  BPM %.0f", artist_u8,
                 genre_u8, bms_bpm_at(c, pos));
        if (g_font) fontjp_draw(g_font, g_ren, 760, 96 + 619 + 66, buf, 22,
                                COL_MUTED);
    }

    /* 下段: スコア帯（実 judge の集計） */
    const int fy = 972;
    fill_rect(40, fy - 18, W - 80, 1, 224, 224, 224, 255);
    {
        char buf[128];
        if (g_font) fontjp_draw(g_font, g_ren, 60, fy, "SCORE", 17, COL_MUTED);
        snprintf(buf, sizeof buf, "%d", judge_score(jg));
        if (g_bold) fontjp_draw(g_bold, g_ren, 60, fy + 24, buf, 44, COL_INK);
        if (g_font) fontjp_draw(g_font, g_ren, 330, fy, "EX", 17, COL_MUTED);
        snprintf(buf, sizeof buf, "%d", judge_ex_score(jg));
        if (g_bold) fontjp_draw(g_bold, g_ren, 330, fy + 24, buf, 44, COL_INK);
        const char *labels[5] = { "PGREAT", "GREAT", "GOOD", "BAD", "POOR" };
        int xx = 560;
        for (int i = 0; i < 5; i++) {
            if (g_font) fontjp_draw(g_font, g_ren, xx, fy, labels[i], 16,
                                    COL_MUTED);
            snprintf(buf, sizeof buf, "%d", jg->count[i]);
            if (g_bold) fontjp_draw(g_bold, g_ren, xx, fy + 22, buf, 30,
                                    COL_INK);
            xx += 128;
        }
        snprintf(buf, sizeof buf, "BPM %.0f", bms_bpm_at(c, pos));
        if (g_bold) fontjp_draw(g_bold, g_ren, 1250, fy + 22, buf, 30, COL_INK);
        double prog = c->duration_ms > 0 ? pos / c->duration_ms : 0.0;
        if (prog < 0) prog = 0;
        if (prog > 1) prog = 1;
        fill_rect(1420, fy + 30, 440, 8, 238, 237, 236, 255);
        fill_rect(1420, fy + 30, (int)(440 * prog), 8, COL_ORANGE, 255);
        int mm = (int)(pos / 60000), ss = (int)(pos / 1000) % 60;
        int dm = (int)(c->duration_ms / 60000), ds = (int)(c->duration_ms / 1000) % 60;
        if (mm < 0) { mm = 0; ss = 0; }
        snprintf(buf, sizeof buf, "%d:%02d / %d:%02d", mm, ss, dm, ds);
        if (g_font) fontjp_draw(g_font, g_ren, 1420, fy + 48, buf, 19, COL_MUTED);
        snprintf(buf, sizeof buf, "MAX COMBO %d", jg->max_combo);
        if (g_font) {
            int cw = fontjp_text_width(g_font, buf, 19);
            fontjp_draw(g_font, g_ren, 1860 - cw, fy + 48, buf, 19, COL_MUTED);
        }
    }
}

static int save_shot(const char *path)
{
    SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(
        0, W, H, 32, SDL_PIXELFORMAT_RGBA32);
    if (!shot) return 0;
    int ok = 0;
    if (SDL_RenderReadPixels(g_ren, NULL, SDL_PIXELFORMAT_RGBA32,
                             shot->pixels, shot->pitch) == 0)
        ok = stbi_write_png(path, W, H, 4, shot->pixels, shot->pitch) != 0;
    SDL_FreeSurface(shot);
    return ok;
}

/* ---------------- main ---------------- */
static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart> [sim_seconds] [font.ttf] "
                        "[margin_mode]\n", argv[0]);
        return 2;
    }
    double sim_ms = 30000.0;
    if (argc >= 3) sim_ms = atof(argv[2]) * 1000.0;
    const char *font_arg = argc >= 4 ? argv[3] : NULL;
    if (font_arg && strcmp(font_arg, "-") == 0) font_arg = NULL;
    g_margin_mode = configured_margin_mode();
    const char *margin_src = "config";
    if (argc >= 5) {
        int v = atoi(argv[4]);
        if (v >= 0 && v <= 4) {
            g_margin_mode = v;
            margin_src = "arg";
        }
    }
    printf("bga_margin_mode=%d (from %s)\n", g_margin_mode, margin_src);

    char err[256];
    BmsChart *c = chart_load(argv[1], err, sizeof err);
    if (!c) { fprintf(stderr, "load failed: %s\n", err); return 2; }
    printf("chart: %s (notes=%d bgm=%d bga_events=%d duration=%.0fms)\n",
           argv[1], c->note_count, c->bgm_count, c->bga_count, c->duration_ms);
    if (sim_ms > c->duration_ms) sim_ms = c->duration_ms;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("realtime_test",
                                       SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       W, H, SDL_WINDOW_HIDDEN);
    g_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);

    /* フォント（fontjp 移植版）: 引数指定があればそれを、無ければ
     * プラットフォーム解決（src/platform/fontpath: env → assets/fonts
     * 同梱 → OS 標準候補）に任せる。OS 固有パスの直書きはしない */
    const char *used_font = NULL;
    if (font_arg) { g_font = fontjp_load(font_arg); used_font = font_arg; }
    if (!g_font) {
        static char resolved[1024];
        if (fontpath_find(0, resolved, sizeof resolved)) {
            g_font = fontjp_load(resolved);
            if (g_font) used_font = resolved;
        }
    }
    if (used_font) {
        g_bold = fontjp_load(used_font);
        printf("font: %s\n", used_font);
    } else {
        printf("font: (none, text skipped)\n");
    }

    /* BGA バンク（移植版） */
    static BgaBank bank;
    Uint64 load_t0 = SDL_GetPerformanceCounter();
    bga_bank_load(&bank, c);
    double load_ms = (double)(SDL_GetPerformanceCounter() - load_t0) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency();
    printf("bga: loaded=%d movies=%d total=%.1fMB load=%.1fms\n",
           bank.loaded_count, bank.movie_count,
           bank.total_bytes / 1048576.0, load_ms);

    char title_u8[BMS_TEXT_LEN * 3], artist_u8[BMS_TEXT_LEN * 3],
         genre_u8[BMS_TEXT_LEN * 3];
    sjis_to_utf8(c->title, title_u8, sizeof title_u8);
    sjis_to_utf8(c->artist, artist_u8, sizeof artist_u8);
    sjis_to_utf8(c->genre, genre_u8, sizeof genre_u8);

    /* sim イベントとオフライン参照 */
    int ec = 0;
    SimEvent *ev = sim_build(c, &ec);
    Judge ref;
    reference_judge(c, ev, ec, sim_ms, &ref);

    /* 実時間ループ側の judge / player / sound 手動クロック */
    Judge jg;
    judge_init(&jg, c);
    static SoundBank empty_bank;
    Player pl;
    player_init(&pl, c, &empty_bank);
    pl.autoplay_notes = 1;
    sound_init_manual();
    player_start(&pl, sound_clock_frames());

    int expected_frames = (int)((sim_ms + pl.lead_in_ms) * FRAMES_PER_SEC /
                                1000.0) + 1;
    double shot_at[3] = { sim_ms * 0.30, sim_ms * 0.62, sim_ms * 0.94 };
    int shot_done[3] = { 0, 0, 0 };
    const char *shot_path[3] = {
        "tests/output/realtime_t1.png",
        "tests/output/realtime_t2.png",
        "tests/output/realtime_t3.png"
    };

    double sum_update = 0, sum_draw = 0, sum_bga = 0, sum_present = 0;
    double sum_margin = 0;
    double max_frame = 0, max_draw = 0, max_bga = 0, max_margin = 0;
    long frames = 0, over_budget = 0;
    long bga_base_frames = 0, bga_layer_frames = 0, bga_miss_frames = 0;
    double last_poor_ms = -1.0;
    int prev_poor = 0;
    int ei = 0;
    double pos = -pl.lead_in_ms;
    Uint64 wall_t0 = SDL_GetPerformanceCounter();

    while (pos < sim_ms) {
        Uint64 f_t0 = SDL_GetPerformanceCounter();
        /* --- update: クロック→player→judge --- */
        sound_pump(PUMP_FRAMES);
        uint64_t clock = sound_clock_frames();
        player_update(&pl, clock);
        pos = player_pos_ms(&pl, clock);
        judge_update(&jg, pos);
        while (ei < ec && ev[ei].time <= pos) {
            judge_update(&jg, ev[ei].time);
            if (ev[ei].is_release) judge_release(&jg, ev[ei].lane, ev[ei].time);
            else { JudgeEvent jev; judge_press(&jg, ev[ei].lane, ev[ei].time, &jev); }
            ei++;
        }
        judge_update(&jg, pos);
        if (jg.count[JUDGE_POOR] != prev_poor) {
            prev_poor = jg.count[JUDGE_POOR];
            last_poor_ms = pos;
        }
        Uint64 u_t1 = SDL_GetPerformanceCounter();

        /* --- draw --- */
        BgaState bst;
        bga_state_at(c, pos, last_poor_ms, &bst);
        /* 動画の土台/レイヤーも、デコーダが開いていれば描画済みとして数える
         * （旧条件は静止画前提で動画を一律除外していた） */
        if (bst.base_bmp >= 0 && bank.loaded[bst.base_bmp] &&
            (!bank.images[bst.base_bmp].is_movie ||
             bank.images[bst.base_bmp].movie != NULL)) bga_base_frames++;
        if (bst.layer_bmp >= 0 && bank.loaded[bst.layer_bmp] &&
            (!bank.images[bst.layer_bmp].is_movie ||
             bank.images[bst.layer_bmp].movie != NULL)) bga_layer_frames++;
        if (bst.miss_visible) bga_miss_frames++;
        draw_frame(c, &jg, &pl, &bank, pos, last_poor_ms,
                   title_u8, artist_u8, genre_u8);
        Uint64 d_t1 = SDL_GetPerformanceCounter();

        /* --- present --- */
        SDL_RenderPresent(g_ren);
        Uint64 p_t1 = SDL_GetPerformanceCounter();

        double freq = (double)SDL_GetPerformanceFrequency();
        double upd = (double)(u_t1 - f_t0) * 1000.0 / freq;
        double drw = (double)(d_t1 - u_t1) * 1000.0 / freq;
        double prs = (double)(p_t1 - d_t1) * 1000.0 / freq;
        double frm = (double)(p_t1 - f_t0) * 1000.0 / freq;
        sum_update += upd; sum_draw += drw; sum_present += prs;
        sum_bga += g_bga_ms;
        sum_margin += g_margin_ms;
        if (frm > max_frame) max_frame = frm;
        if (drw > max_draw) max_draw = drw;
        if (g_bga_ms > max_bga) max_bga = g_bga_ms;
        if (g_margin_ms > max_margin) max_margin = g_margin_ms;
        if (frm > 1000.0 / FRAMES_PER_SEC) over_budget++;
        frames++;

        for (int s = 0; s < 3; s++) {
            if (!shot_done[s] && pos >= shot_at[s]) {
                shot_done[s] = 1;
                if (save_shot(shot_path[s]))
                    printf("shot: %s (pos=%.0fms)\n", shot_path[s], pos);
                else
                    printf("shot FAILED: %s\n", shot_path[s]);
            }
        }
    }
    double wall_ms = (double)(SDL_GetPerformanceCounter() - wall_t0) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency();

    /* 到来到達分の期待値 */
    int due_notes = 0, due_bgm = 0;
    for (int i = 0; i < c->note_count; i++)
        if (c->notes[i].time_ms <= pos) due_notes++;
    for (int i = 0; i < c->bgm_count; i++)
        if (c->bgm[i].time_ms <= pos) due_bgm++;

    printf("\n=== realtime loop (sim %.0f ms of chart) ===\n", sim_ms);
    printf("frames=%ld (expected ~%d) wall=%.0fms -> %.1f fps equivalent\n",
           frames, expected_frames, wall_ms,
           frames > 0 ? frames * 1000.0 / wall_ms : 0.0);
    printf("per-frame ms: update avg=%.3f | draw avg=%.3f max=%.3f "
           "(of which BGA avg=%.3f max=%.3f) | present avg=%.3f | "
           "frame max=%.3f | frames over 16.7ms: %ld/%ld\n",
           frames ? sum_update / frames : 0, frames ? sum_draw / frames : 0,
           max_draw, frames ? sum_bga / frames : 0, max_bga,
           frames ? sum_present / frames : 0, max_frame, over_budget, frames);
    printf("margin: mode=%d avg=%.3fms max=%.3fms | ambient updates=%ld "
           "regen avg=%.3fms max=%.3fms (interval=%d frames, blend new=%.0f%%)\n",
           g_margin_mode, frames ? sum_margin / frames : 0, max_margin,
           g_ambient_updates,
           g_ambient_updates ? g_ambient_update_total_ms / g_ambient_updates
                             : 0,
           g_ambient_update_max_ms, AMBIENT_UPDATE_INTERVAL_FRAMES,
           AMBIENT_NEW_WEIGHT * 100.0);
    printf("bga frames: base=%ld layer=%ld miss=%ld (of %ld frames)\n",
           bga_base_frames, bga_layer_frames, bga_miss_frames, frames);
    printf("player: fired_notes=%ld (due %d) fired_bgm=%ld (due %d)\n",
           pl.fired_notes, due_notes, pl.fired_bgm, due_bgm);
    printf("judge: PGREAT=%d GREAT=%d GOOD=%d BAD=%d POOR=%d EMPTY=%d "
           "score=%d ex=%d max_combo=%d gauge=%.1f\n",
           jg.count[JUDGE_PGREAT], jg.count[JUDGE_GREAT], jg.count[JUDGE_GOOD],
           jg.count[JUDGE_BAD], jg.count[JUDGE_POOR],
           jg.count[JUDGE_EMPTY_POOR], judge_score(&jg), judge_ex_score(&jg),
           jg.max_combo, jg.gauge);
    printf("ref  : PGREAT=%d GREAT=%d GOOD=%d BAD=%d POOR=%d EMPTY=%d "
           "score=%d ex=%d max_combo=%d gauge=%.1f\n",
           ref.count[JUDGE_PGREAT], ref.count[JUDGE_GREAT],
           ref.count[JUDGE_GOOD], ref.count[JUDGE_BAD], ref.count[JUDGE_POOR],
           ref.count[JUDGE_EMPTY_POOR], judge_score(&ref),
           judge_ex_score(&ref), ref.max_combo, ref.gauge);

    CHECK(frames >= expected_frames - 2, "loop completed all frames (%ld)",
          frames);
    CHECK(pl.fired_notes == due_notes, "player fired all due notes");
    CHECK(pl.fired_bgm == due_bgm, "player fired all due bgm");
    int judge_match = 1;
    for (int k = 0; k < JUDGE_KIND_COUNT; k++)
        if (jg.count[k] != ref.count[k]) judge_match = 0;
    CHECK(judge_match, "judge counts match core_test-style reference");
    CHECK(judge_score(&jg) == judge_score(&ref),
          "score matches reference (%d)", judge_score(&jg));
    CHECK(judge_ex_score(&jg) == judge_ex_score(&ref),
          "EX matches reference (%d)", judge_ex_score(&jg));
    CHECK(jg.max_combo == ref.max_combo,
          "max_combo matches reference (%d)", jg.max_combo);
    CHECK(bga_base_frames > 0, "BGA base drawn on %ld frames", bga_base_frames);
    CHECK(shot_done[0] && shot_done[1] && shot_done[2],
          "3 snapshots written");

    judge_free(&ref);
    judge_free(&jg);
    free(ev);
    bga_bank_free(&bank);
    if (g_font) fontjp_free(g_font);
    if (g_bold) fontjp_free(g_bold);
    bms_free(c);
    rt_margin_cleanup();
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("realtime_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
