/*
 * library_prototype.c - 選曲画面（Library）とタイトル画面の
 * 描画プロトタイプ（ヘッドレス、フェーズ2先行）
 *
 * 使い方: library_prototype <曲フォルダ> [出力フォルダ]
 *
 * SDL ソフトウェアレンダリングで 1920x1080（16:9）を描き、PNG に
 * 書き出す。デザインは Juice B（Editorial）モック準拠:
 *   - 純白基調、細いトップバー、柑橘マーク
 *   - Library: 大きな「Library.」見出し、検索欄、ピル絞り込み、
 *     タイルグリッド（実譜面の BGA サムネイル、タイトル/
 *     アーティスト、右下に演奏時間バッジ、難易度・キー数）
 *   - 列数は Config.tile_columns に従う。本プロトタイプは設定値を
 *     3 / 4 に切り替えて両方の PNG を出す:
 *       library_3col.png / library_4col.png
 *   - Title: 巨大見出し（Charts that taste like citrus.）＋
 *     柑橘モチーフ（同心円の簡易図形）＋白基調
 *     → title_prototype.png
 *
 * データは src/library の実走査（library_scan + library_enrich）を
 * 使い、サムネイルは各譜面の土台 BGA 実画像（src/render の
 * bga_decode_file でデコード）を表示する。フォントは
 * src/platform/fontpath で解決する（直書きしない）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "bms.h"
#include "library.h"
#include "config.h"
#include "bga.h"
#include "fontjp.h"
#include "fontpath.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#define W 1920
#define H 1080
#define MX 96                 /* 左右マージン */

#define RGB_INK     26, 21, 18
#define RGB_MUTED   122, 118, 113
#define RGB_HAIR    224, 224, 224
#define RGB_ORANGE  249, 115, 22
#define RGB_ORANGE_D 234, 88, 12
#define RGB_CHIP    247, 247, 247
#define RGB_WHITE   255, 255, 255

static SDL_Renderer *g_ren;
static FontJp *g_font, *g_bold;

/* ---------------- 図形ヘルパ ---------------- */
static void fill_rect(int x, int y, int w, int h,
                      Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    SDL_SetRenderDrawColor(g_ren, r, g, b, a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderFillRect(g_ren, &rc);
}

/* 走査線方式の塗り円（1行1矩形） */
static void fill_circle(int cx, int cy, int r,
                        Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca)
{
    SDL_SetRenderDrawColor(g_ren, cr, cg, cb, ca);
    for (int yy = -r; yy <= r; yy++) {
        int hw = (int)sqrt((double)(r * r - yy * yy));
        SDL_Rect rc = { cx - hw, cy + yy, hw * 2, 1 };
        SDL_RenderFillRect(g_ren, &rc);
    }
}

static void fill_pill(int x, int y, int w, int h,
                      Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    int rad = h / 2;
    fill_rect(x + rad, y, w - 2 * rad, h, r, g, b, a);
    fill_circle(x + rad, y + rad, rad, r, g, b, a);
    fill_circle(x + w - rad - 1, y + rad, rad, r, g, b, a);
}

static void outline_pill(int x, int y, int w, int h)
{
    fill_pill(x - 1, y - 1, w + 2, h + 2, RGB_HAIR, 255);
    fill_pill(x, y, w, h, RGB_WHITE, 255);
}

/* ---------------- テキストヘルパ（fontjp） ---------------- */
static int tw(FontJp *f, const char *s, int px)
{ return fontjp_text_width(f, s, px); }

static void text(FontJp *f, const char *s, int x, int y_top, int px,
                 Uint8 r, Uint8 g, Uint8 b)
{ fontjp_draw(f, g_ren, x, y_top, s, px, r, g, b); }

static void text_fit(FontJp *f, const char *s, int x, int y_top, int max_w,
                     int px, Uint8 r, Uint8 g, Uint8 b)
{ fontjp_draw_fit(f, g_ren, x, y_top, max_w, s, px, r, g, b); }

/* 中央寄せ（y_top は行ボックス上端） */
static void text_center(FontJp *f, const char *s, int cx, int y_top, int px,
                        Uint8 r, Uint8 g, Uint8 b)
{ text(f, s, cx - tw(f, s, px) / 2, y_top, px, r, g, b); }

/* 大見出し用: fontjp の上限（96px）でテクスチャ化して拡大描画する */
static void text_big(FontJp *f, const char *s, int x, int y_top,
                     int target_px, Uint8 r, Uint8 g, Uint8 b)
{
    int base = target_px > 96 ? 96 : target_px;
    int w = 0, h = 0;
    SDL_Texture *t = fontjp_texture(f, g_ren, s, base, &w, &h);
    if (!t) return;
    double scale = (double)target_px / base;
    SDL_SetTextureColorMod(t, r, g, b);
    SDL_Rect d = { x, y_top, (int)(w * scale + 0.5), (int)(h * scale + 0.5) };
    SDL_RenderCopy(g_ren, t, NULL, &d);
    SDL_SetTextureColorMod(t, 255, 255, 255);
}

static int big_line_h(int target_px)
{
    int base = target_px > 96 ? 96 : target_px;
    return (int)(fontjp_line_height(g_font, base) *
                 ((double)target_px / base) + 0.5);
}

/* ---------------- 共通: トップバー ---------------- */
static void draw_topbar(int active_library)
{
    /* 柑橘マーク */
    fill_circle(MX + 14, 32, 14, RGB_ORANGE, 255);
    fill_rect(MX, 31, 28, 2, RGB_WHITE, 255);
    fill_rect(MX + 13, 18, 2, 28, RGB_WHITE, 255);
    text(g_bold, "FUEKEY169", MX + 38, 32 - fontjp_line_height(g_bold, 23) / 2,
         23, RGB_INK);
    /* 右リンク */
    const char *links[4] = { "Library", "Favorites", "Playlists", "Settings" };
    int x = W - MX;
    /* Open Folder ピル（右端） */
    const char *cta = "Open Folder";
    int cta_w = tw(g_font, cta, 17) + 36;
    x -= cta_w;
    outline_pill(x, 14, cta_w, 36);
    text_center(g_font, cta, x + cta_w / 2,
                14 + 18 - fontjp_line_height(g_font, 17) / 2, 17, RGB_INK);
    x -= 36;
    for (int i = 3; i >= 0; i--) {
        int active = (i == 0 && active_library);
        FontJp *f = active ? g_bold : g_font;
        int w = tw(f, links[i], 18);
        x -= w;
        if (active)
            text(f, links[i], x, 32 - fontjp_line_height(f, 18) / 2, 18,
                 RGB_ORANGE_D);
        else
            text(f, links[i], x, 32 - fontjp_line_height(f, 18) / 2, 18,
                 RGB_MUTED);
        x -= 30;
    }
    fill_rect(0, 64, W, 1, RGB_HAIR, 255);
}

/* ---------------- サムネイル ---------------- */
typedef struct {
    SDL_Texture *tex;
    int w, h;
} Thumb;

static Thumb load_thumb(const SongEntry *e)
{
    Thumb th = { NULL, 0, 0 };
    char err[128];
    BmsChart *c = bms_load(e->path, err, sizeof err);
    if (!c) return th;
    /* 土台 BGA の候補（静止画のみ）を集める。先頭フレームは黒画像の
     * ことが多いため、サムネイルは候補列の約40%位置から探し、
     * ダメなら前後→先頭の順にフォールバックする */
    int cand[64], nc = 0;
    for (int i = 0; i < c->bga_count && nc < 64; i++) {
        if (c->bga[i].kind != BMS_BGA_BASE) continue;
        const char *name = c->bmp_name[c->bga[i].bmp];
        if (!name || !name[0] || bga_path_is_movie(name)) continue;
        cand[nc++] = i;
    }
    int start = nc > 0 ? (int)(nc * 0.4) : 0;
    for (int k = 0; k < nc && !th.tex; k++) {
        int idx = k == 0 ? start
                : (k % 2 == 1 ? start + (k + 1) / 2 : start - k / 2);
        if (idx < 0 || idx >= nc) continue;
        const char *name = c->bmp_name[c->bga[cand[idx]].bmp];
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        BgaImage img;
        memset(&img, 0, sizeof img);
        if (bga_decode_file(path, &img) && img.surf) {
            th.tex = SDL_CreateTextureFromSurface(g_ren, img.surf);
            th.w = img.w;
            th.h = img.h;
            bga_image_free(&img);
        }
    }
    bms_free(c);
    return th;
}

/* dst 矩形を cover（中央クロップ）で埋める */
static void draw_cover(SDL_Texture *t, int tw_, int th_, SDL_Rect dst)
{
    double scale = (double)dst.w / tw_;
    double sy = (double)dst.h / th_;
    if (sy > scale) scale = sy;
    int sw = (int)(dst.w / scale), sh = (int)(dst.h / scale);
    SDL_Rect src = { (tw_ - sw) / 2, (th_ - sh) / 2, sw, sh };
    SDL_RenderCopy(g_ren, t, &src, &dst);
}

static void fmt_time(double ms, char *out, size_t n)
{
    int sec = (int)(ms / 1000.0 + 0.5);
    snprintf(out, n, "%d:%02d", sec / 60, sec % 60);
}

/* ---------------- Library 画面 ---------------- */
static void draw_library(const Library *lib, const Thumb *thumbs,
                         const Config *cfg)
{
    fill_rect(0, 0, W, H, RGB_WHITE, 255);
    draw_topbar(1);

    /* 見出し */
    int head_px = 92;
    int y = 88;
    text(g_bold, "Library.", MX, y, head_px, RGB_INK);
    y += fontjp_line_height(g_bold, head_px) + 2;
    {
        char buf[256];
        snprintf(buf, sizeof buf, "%d charts  ·  BMS / bmson  ·  sorted by Artist",
                 lib->count);
        text(g_font, buf, MX, y, 20, RGB_MUTED);
    }

    /* 検索＋フィルタ＋列数切替 */
    int cy = y + 52;
    int ch = 46;
    /* 検索欄 */
    outline_pill(MX, cy, 520, ch);
    text(g_font, "Search the library...", MX + 24,
         cy + ch / 2 - fontjp_line_height(g_font, 19) / 2, 19, RGB_MUTED);
    {
        int kw = tw(g_bold, "/", 17) + 16;
        fill_pill(MX + 520 - kw - 8, cy + 7, kw, ch - 14, RGB_CHIP, 255);
        text_center(g_bold, "/", MX + 520 - kw / 2 - 8,
                    cy + 7 + (ch - 14) / 2 - fontjp_line_height(g_bold, 17) / 2,
                    17, RGB_MUTED);
    }
    /* フィルタピル */
    const char *filters[8] = { "All", "5K", "7K", "10K", "14K",
                               "BMS", "bmson", "Favorites" };
    int fx = MX + 520 + 24;
    for (int i = 0; i < 8; i++) {
        int w = tw(g_font, filters[i], 17) + 30;
        if (fx + w > W - MX - 240) break;   /* 列数切替の場所を空ける */
        if (i == 0) {
            fill_pill(fx, cy, w, ch, RGB_INK, 255);
            text_center(g_font, filters[i], fx + w / 2,
                        cy + ch / 2 - fontjp_line_height(g_font, 17) / 2,
                        17, RGB_WHITE);
        } else {
            outline_pill(fx, cy, w, ch);
            text_center(g_font, filters[i], fx + w / 2,
                        cy + ch / 2 - fontjp_line_height(g_font, 17) / 2,
                        17, RGB_INK);
        }
        fx += w + 10;
    }
    /* 列数セグメント（右端）: 設定 tile_columns がアクティブ側 */
    {
        int seg_w = 150, seg_h = ch;
        int sx = W - MX - seg_w;
        outline_pill(sx, cy, seg_w, seg_h);
        const char *lbl[2] = { "3列", "4列" };
        for (int i = 0; i < 2; i++) {
            int active = (cfg->tile_columns == 3 + i);
            int sw = seg_w / 2;
            if (active)
                fill_pill(sx + 4 + i * (sw - 4), cy + 4, sw - 4, seg_h - 8,
                          RGB_ORANGE, 255);
            if (active)
                text_center(g_bold, lbl[i], sx + sw * i + sw / 2,
                            cy + seg_h / 2 -
                                fontjp_line_height(g_bold, 17) / 2,
                            17, RGB_WHITE);
            else
                text_center(g_bold, lbl[i], sx + sw * i + sw / 2,
                            cy + seg_h / 2 -
                                fontjp_line_height(g_bold, 17) / 2,
                            17, RGB_MUTED);
        }
        const char *cap = "COLUMNS";
        text(g_bold, cap, sx - tw(g_bold, cap, 14) - 14,
             cy + seg_h / 2 - fontjp_line_height(g_bold, 14) / 2, 14,
             RGB_MUTED);
    }

    /* タイルグリッド（この領域だけスクロールする想定でクリップ） */
    int cols = cfg->tile_columns;
    int gap = cols == 3 ? 28 : 22;
    int tile_w = (W - 2 * MX - (cols - 1) * gap) / cols;
    int thumb_h = tile_w * 9 / 16;
    int title_px = cols == 3 ? 25 : 21;
    int artist_px = cols == 3 ? 19 : 16;
    int meta_px = cols == 3 ? 16 : 14;
    int text_h = (int)(title_px * 1.45 + artist_px * 1.4 + meta_px * 1.4) + 12;
    int row_h = thumb_h + text_h;
    int grid_y = cy + ch + 30;
    int grid_bottom = H - 24;
    int rows_total = (lib->count + cols - 1) / cols;

    SDL_Rect clip = { 0, grid_y, W, grid_bottom - grid_y };
    SDL_RenderSetClipRect(g_ren, &clip);
    for (int i = 0; i < lib->count; i++) {
        const SongEntry *e = &lib->entries[i];
        int row = i / cols, col = i % cols;
        int x = MX + col * (tile_w + gap);
        int yy = grid_y + row * (row_h + gap);
        if (yy > grid_bottom) break;
        /* サムネイル */
        SDL_Rect dst = { x, yy, tile_w, thumb_h };
        if (thumbs[i].tex) {
            draw_cover(thumbs[i].tex, thumbs[i].w, thumbs[i].h, dst);
        } else {
            fill_rect(x, yy, tile_w, thumb_h, RGB_CHIP, 255);
            char init[2] = { e->title[0] ? e->title[0] : '?', 0 };
            text_center(g_bold, init, x + tile_w / 2,
                        yy + thumb_h / 2 - fontjp_line_height(g_bold, 64) / 2,
                        64, RGB_MUTED);
        }
        SDL_SetRenderDrawColor(g_ren, RGB_HAIR, 255);
        SDL_RenderDrawRect(g_ren, &dst);
        /* キー数バッジ（左上） */
        if (e->parsed) {
            char kb[24];
            snprintf(kb, sizeof kb, "%dKEYS", e->key_mode);
            int kw = tw(g_bold, kb, 14) + 20;
            fill_pill(x + 10, yy + 10, kw, 26, RGB_WHITE, 235);
            text_center(g_bold, kb, x + 10 + kw / 2,
                        yy + 10 + 13 - fontjp_line_height(g_bold, 14) / 2,
                        14, RGB_INK);
        }
        /* 演奏時間バッジ（右下） */
        if (e->parsed && e->duration_ms > 0) {
            char tb[24];
            fmt_time(e->duration_ms, tb, sizeof tb);
            int bw = tw(g_bold, tb, 15) + 18;
            fill_rect(x + tile_w - bw - 10, yy + thumb_h - 36, bw, 26,
                      20, 16, 14, 220);
            text_center(g_bold, tb, x + tile_w - bw / 2 - 10,
                        yy + thumb_h - 36 + 13 -
                            fontjp_line_height(g_bold, 15) / 2,
                        15, RGB_WHITE);
        }
        /* テキスト部 */
        int ty = yy + thumb_h + 8;
        text_fit(g_bold, e->title[0] ? e->title : e->name, x, ty,
                 tile_w - 30, title_px, RGB_INK);
        /* ⋯ メニュー（右端） */
        text(g_bold, "⋯", x + tile_w - 24, ty, title_px, RGB_MUTED);
        ty += (int)(title_px * 1.45);
        text_fit(g_font, e->artist[0] ? e->artist : "-", x, ty,
                 tile_w, artist_px, RGB_MUTED);
        ty += (int)(artist_px * 1.4);
        {
            char mb[256];
            if (e->parsed)
                snprintf(mb, sizeof mb, "SP Lv%d  ·  %d notes  ·  BPM %.0f",
                         e->playlevel, e->total_notes, e->bpm);
            else
                snprintf(mb, sizeof mb, "SP Lv%d  ·  not parsed",
                         e->playlevel);
            text_fit(g_font, mb, x, ty, tile_w, meta_px, RGB_MUTED);
        }
    }
    SDL_RenderSetClipRect(g_ren, NULL);

    /* スクロールバー（グリッド領域の右端） */
    {
        int total_h = rows_total * (row_h + gap);
        int view_h = grid_bottom - grid_y;
        if (total_h > view_h) {
            int sx = W - 28;
            fill_rect(sx, grid_y, 5, view_h, RGB_HAIR, 255);
            int th_h = view_h * view_h / total_h;
            if (th_h < 40) th_h = 40;
            fill_rect(sx, grid_y, 5, th_h, RGB_ORANGE, 255);
        }
    }
}

/* ---------------- タイトル画面 ---------------- */
static void draw_title(const Library *lib)
{
    fill_rect(0, 0, W, H, RGB_WHITE, 255);
    draw_topbar(0);

    /* 柑橘モチーフ（同心円スライス、右下） */
    {
        int cx = 1480, cy = 656;
        fill_circle(cx, cy, 272, RGB_ORANGE, 255);
        fill_circle(cx, cy, 246, RGB_WHITE, 255);
        fill_circle(cx, cy, 226, 255, 159, 213, 255);      /* pink */
        fill_circle(cx, cy, 168, 255, 187, 69, 255);       /* yellow */
        fill_circle(cx, cy, 106, RGB_ORANGE, 255);
        fill_circle(cx, cy, 40, RGB_WHITE, 255);
        /* スライス線 */
        SDL_SetRenderDrawColor(g_ren, RGB_WHITE, 255);
        for (int k = 0; k < 6; k++) {
            double a = k * 3.14159265 / 3.0;
            int x2 = cx + (int)(226 * cos(a)), y2 = cy + (int)(226 * sin(a));
            SDL_RenderDrawLine(g_ren, cx, cy, x2, y2);
        }
    }

    /* 巨大見出し */
    int px = 148;
    int y = 168;
    text_big(g_bold, "Charts that", MX, y, px, RGB_INK);
    y += big_line_h(px);
    text_big(g_bold, "taste like", MX, y, px, RGB_INK);
    y += big_line_h(px);
    text_big(g_bold, "citrus.", MX, y, px, RGB_ORANGE_D);

    /* 導入文 */
    y += big_line_h(px) + 26;
    text(g_font, "FUEKEY169 — BMS, reimagined for Apple Silicon.",
         MX, y, 26, RGB_MUTED);
    y += 40;
    text(g_font, "M1以降専用 · 5/7/10/14 KEYS · BMSON · AI UPSCALED BGA",
         MX, y, 20, RGB_MUTED);

    /* CTA */
    y += 58;
    {
        const char *cta = "Press Enter — Start";
        int w = tw(g_bold, cta, 22) + 52;
        fill_pill(MX, y, w, 54, RGB_ORANGE, 255);
        text_center(g_bold, cta, MX + w / 2,
                    y + 27 - fontjp_line_height(g_bold, 22) / 2, 22,
                    RGB_WHITE);
        text(g_bold, "See the library →", MX + w + 34,
             y + 27 - fontjp_line_height(g_bold, 22) / 2, 22, RGB_ORANGE_D);
    }

    /* 下段キャプション */
    fill_rect(MX, H - 84, W - 2 * MX, 1, RGB_HAIR, 255);
    {
        char buf[256];
        snprintf(buf, sizeof buf,
                 "APPLE SILICON ONLY     5 / 7 / 10 / 14 KEYS     BMSON"
                 "     AI UPSCALE     %d CHARTS IN LIBRARY", lib->count);
        text(g_font, buf, MX, H - 84 + 18, 16, RGB_MUTED);
        const char *rt = "FUEKEY169 — PROTOTYPE";
        text(g_font, rt, W - MX - tw(g_font, rt, 16), H - 84 + 18, 16,
             RGB_MUTED);
    }
}

/* ---------------- PNG 保存 ---------------- */
static int save_png(const char *path)
{
    SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(
        0, W, H, 32, SDL_PIXELFORMAT_RGBA32);
    if (!shot) return 0;
    int ok = 0;
    if (SDL_RenderReadPixels(g_ren, NULL, SDL_PIXELFORMAT_RGBA32,
                             shot->pixels, shot->pitch) == 0 &&
        stbi_write_png(path, W, H, 4, shot->pixels, shot->pitch))
        ok = 1;
    SDL_FreeSurface(shot);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <song-root> [out-dir]\n", argv[0]);
        return 2;
    }
    const char *root = argv[1];
    const char *outdir = argc >= 3 ? argv[2] : "tests/output";

    Library lib;
    if (!library_scan(&lib, root)) {
        fprintf(stderr, "scan failed: %s\n", root);
        return 2;
    }
    int parsed = library_enrich(&lib);
    printf("library: charts=%d parsed=%d/%d\n", lib.count, parsed, lib.count);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("library_prototype",
                                       SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       W, H, SDL_WINDOW_HIDDEN);
    g_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);

    /* フォントはプラットフォーム解決（直書きしない） */
    char fr[1024], fb[1024];
    if (!fontpath_find(0, fr, sizeof fr) || !fontpath_find(1, fb, sizeof fb)) {
        fprintf(stderr, "no usable font found\n");
        return 1;
    }
    g_font = fontjp_load(fr);
    g_bold = fontjp_load(fb);
    if (!g_font || !g_bold) {
        fprintf(stderr, "font load failed: %s / %s\n", fr, fb);
        return 1;
    }
    printf("fonts: regular=%s bold=%s\n", fr, fb);

    /* サムネイル（土台 BGA 実画像） */
    Thumb *thumbs = calloc((size_t)(lib.count > 0 ? lib.count : 1),
                            sizeof(Thumb));
    int nth = 0;
    for (int i = 0; i < lib.count; i++) {
        thumbs[i] = load_thumb(&lib.entries[i]);
        if (thumbs[i].tex) nth++;
    }
    printf("thumbs: %d/%d charts have a base BGA image\n", nth, lib.count);

    {
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "mkdir -p \"%s\"", outdir);
        if (system(cmd) != 0) { fprintf(stderr, "mkdir failed\n"); return 1; }
    }

    Config cfg;
    config_defaults(&cfg);
    int rc = 0;
    const int cols_list[2] = { 3, 4 };
    for (int k = 0; k < 2; k++) {
        cfg.tile_columns = cols_list[k];   /* 設定値に従って描く */
        draw_library(&lib, thumbs, &cfg);
        SDL_RenderPresent(g_ren);
        char path[1200];
        snprintf(path, sizeof path, "%s/library_%dcol.png", outdir,
                 cols_list[k]);
        if (save_png(path)) printf("wrote %s\n", path);
        else { fprintf(stderr, "png write failed: %s\n", path); rc = 1; }
    }
    draw_title(&lib);
    SDL_RenderPresent(g_ren);
    {
        char path[1200];
        snprintf(path, sizeof path, "%s/title_prototype.png", outdir);
        if (save_png(path)) printf("wrote %s\n", path);
        else { fprintf(stderr, "png write failed: %s\n", path); rc = 1; }
    }

    for (int i = 0; i < lib.count; i++)
        if (thumbs[i].tex) SDL_DestroyTexture(thumbs[i].tex);
    free(thumbs);
    fontjp_free(g_font);
    fontjp_free(g_bold);
    library_free(&lib);
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return rc;
}
