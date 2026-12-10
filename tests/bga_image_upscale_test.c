/*
 * bga_image_upscale_test.c - 静止画BGA のアップスケール済みキャッシュ
 * 解決の検証。
 *
 * 対象: 静止画BGA（土台＋レイヤー）を持つ実譜面（aurora_7 を想定）。
 *   A. キャッシュ無し: 原素材がそのまま読まれ、upscaled=0
 *   B. キャッシュ有り: テストが自分で「変換済みPNG」（原素材を2倍に
 *      拡大し、識別マーカー色を1ドット打ったもの）を変換側の命名
 *      規則 {stem}__{model}__x{scale}__{sha256先頭16}.png で用意し、
 *      FUEKEY169_UPSCALE_CACHE に置くと、bga_bank_load がそちらを
 *      優先して読み、upscaled=1・寸法2倍・マーカー色が描画
 *      （bga_render）結果にも現れる
 *   C. キャッシュファイルが壊れている場合は原素材へフォールバック
 *
 * 使い方: bga_image_upscale_test <chart>
 *   SDL_VIDEODRIVER=dummy 前提（一時キャッシュは TMPDIR 配下に作る）
 */
#define _POSIX_C_SOURCE 200809L /* mkdtemp / setenv */
#define _DARWIN_C_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

#include <SDL.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#include "bms.h"
#include "bmson.h"
#include "bga.h"
#include "movie.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

/* {stem} を返す（拡張子を除いたベース名） */
static void stem_of(const char *path, char *out, size_t n)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(out, n, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot) *dot = '\0';
}

/* orig をデコード→2倍拡大→マーカー色 (255,0,255) を (3,3) に打って
 * キャッシュ命名で dir へ書き出す。書いたパスを out へ */
static int make_cache_png(const char *orig, const char *dir,
                          char *out, size_t out_size, int *ow, int *oh)
{
    BgaImage img;
    if (!bga_decode_file(orig, &img) || !img.surf) return 0;
    int nw = img.w * 2, nh = img.h * 2;
    SDL_Surface *big = SDL_CreateRGBSurfaceWithFormat(
        0, nw, nh, 32, SDL_PIXELFORMAT_RGBA32);
    if (!big) { bga_image_free(&img); return 0; }
    SDL_BlitScaled(img.surf, NULL, big, NULL);
    /* マーカー: 左上 (3,3) をマゼンタに */
    Uint32 *px = (Uint32 *)big->pixels;
    px[3 * (big->pitch / 4) + 3] = 0xFFFF00FFu; /* RGBA32: A<<24|B<<16|G<<8|R */
    char stem[512];
    stem_of(orig, stem, sizeof stem);
    snprintf(out, out_size, "%s/%s__testmodel__x2__0123456789abcdef.png",
             dir, stem);
    int ok = stbi_write_png(out, nw, nh, 4, big->pixels, big->pitch);
    *ow = nw; *oh = nh;
    SDL_FreeSurface(big);
    bga_image_free(&img);
    return ok != 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart>\n", argv[0]);
        return 2;
    }
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    char err[256];
    BmsChart *chart = chart_load(argv[1], err, sizeof err);
    if (!chart) { fprintf(stderr, "chart load failed: %s\n", err); return 1; }

    /* 土台とレイヤーの静止画 #BMP をイベントから特定する */
    int base_id = -1, layer_id = -1;
    double base_t = 0;
    for (int i = 0; i < chart->bga_count; i++) {
        const BmsBgaEvent *e = &chart->bga[i];
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", chart->dir, chart->bmp_name[e->bmp]);
        if (bga_path_is_movie(p)) continue;
        if (e->kind == BMS_BGA_BASE && base_id < 0) {
            base_id = e->bmp; base_t = e->time_ms;
        }
        if (e->kind == BMS_BGA_LAYER && layer_id < 0)
            layer_id = e->bmp;
    }
    CHECK(base_id >= 0, "chart has a still base #BMP (id=%d)", base_id);
    CHECK(layer_id >= 0, "chart has a still layer #BMP (id=%d)", layer_id);
    if (base_id < 0) return 1;

    char base_orig[1400], layer_orig[1400];
    snprintf(base_orig, sizeof base_orig, "%s/%s",
             chart->dir, chart->bmp_name[base_id]);
    if (layer_id >= 0)
        snprintf(layer_orig, sizeof layer_orig, "%s/%s",
                 chart->dir, chart->bmp_name[layer_id]);
    printf("base source:  %s\n", base_orig);
    if (layer_id >= 0) printf("layer source: %s\n", layer_orig);

    /* 一時キャッシュディレクトリ */
    char tmpl[512];
    const char *tmp = getenv("TMPDIR");
    snprintf(tmpl, sizeof tmpl, "%s/f169bgacacheXXXXXX",
             (tmp && *tmp) ? tmp : "/tmp");
    char *cdir = mkdtemp(tmpl);
    if (!cdir) { fprintf(stderr, "mkdtemp failed\n"); return 1; }
    char empty_tmpl[512];
    snprintf(empty_tmpl, sizeof empty_tmpl, "%s/f169bgaemptyXXXXXX",
             (tmp && *tmp) ? tmp : "/tmp");
    char *edir = mkdtemp(empty_tmpl);
    if (!edir) { fprintf(stderr, "mkdtemp failed\n"); return 1; }

    /* --- A. キャッシュ無し（空ディレクトリを指定） --- */
    setenv("FUEKEY169_UPSCALE_CACHE", edir, 1);
    {
        BgaBank bank;
        bga_bank_load(&bank, chart);
        const BgaImage *bi = &bank.images[base_id];
        CHECK(bank.loaded[base_id] && !bi->upscaled && !bi->is_movie,
              "A: no cache -> original loaded (upscaled=%d)", bi->upscaled);
        printf("  A: base dims %dx%d src %dx%d\n",
               bi->w, bi->h, bi->src_w, bi->src_h);
        if (layer_id >= 0) {
            const BgaImage *li = &bank.images[layer_id];
            CHECK(bank.loaded[layer_id] && !li->upscaled,
                  "A: layer original loaded (upscaled=%d)", li->upscaled);
        }
        bga_bank_free(&bank);
    }
    int orig_w = 0, orig_h = 0;
    {
        BgaImage tmp_img;
        if (bga_decode_file(base_orig, &tmp_img)) {
            orig_w = tmp_img.src_w; orig_h = tmp_img.src_h;
            bga_image_free(&tmp_img);
        }
    }
    CHECK(orig_w > 0, "A: original base decoded (%dx%d)", orig_w, orig_h);

    /* --- B. キャッシュ有り --- */
    char base_cache[1600] = "", layer_cache[1600] = "";
    int cw = 0, chh = 0, lw = 0, lh = 0;
    CHECK(make_cache_png(base_orig, cdir, base_cache, sizeof base_cache,
                         &cw, &chh),
          "B: cache png written: %s (%dx%d)", base_cache, cw, chh);
    if (layer_id >= 0)
        CHECK(make_cache_png(layer_orig, cdir, layer_cache,
                             sizeof layer_cache, &lw, &lh),
              "B: layer cache png written: %s (%dx%d)", layer_cache, lw, lh);
    setenv("FUEKEY169_UPSCALE_CACHE", cdir, 1);
    {
        char found[1400];
        CHECK(bga_image_find_upscaled(base_orig, found, sizeof found) &&
              strcmp(found, base_cache) == 0,
              "B: finder resolves base -> %s", found);

        BgaBank bank;
        bga_bank_load(&bank, chart);
        const BgaImage *bi = &bank.images[base_id];
        CHECK(bank.loaded[base_id] && bi->upscaled == 1,
              "B: base uses upscaled cache (upscaled=%d)", bi->upscaled);
        CHECK(bi->src_w == cw && bi->src_h == chh &&
              cw == orig_w * 2 && chh == orig_h * 2,
              "B: base dims are the cache's (%dx%d vs orig %dx%d)",
              bi->src_w, bi->src_h, orig_w, orig_h);
        CHECK(bi->upscaled_path && strcmp(bi->upscaled_path, base_cache) == 0,
              "B: upscaled_path recorded");
        int r, g, b, a;
        bga_image_pixel(bi, 3, 3, &r, &g, &b, &a);
        CHECK(r == 255 && g == 0 && b == 255,
              "B: marker pixel present in loaded surface (%d,%d,%d)",
              r, g, b);
        if (layer_id >= 0) {
            const BgaImage *li = &bank.images[layer_id];
            CHECK(bank.loaded[layer_id] && li->upscaled == 1 &&
                  li->src_w == lw && li->src_h == lh,
                  "B: layer uses upscaled cache (%dx%d)", li->src_w,
                  li->src_h);
            /* BMP 原素材のレイヤーは黒透過仕様を維持する */
            if (strcasestr(layer_orig, ".bmp"))
                CHECK(li->from_bmp == 1,
                      "B: layer from_bmp follows the original (.bmp)");
        }

        /* 描画ピクセル: 土台だけを等倍 area へ描き、マーカーが
         * 読み戻せること（プレイ描画経路がキャッシュ画像を使う） */
        SDL_Window *win = SDL_CreateWindow("bga_image_upscale_test",
                                           0, 0, 64, 64, SDL_WINDOW_HIDDEN);
        SDL_Renderer *ren = win ? SDL_CreateRenderer(
            win, -1, SDL_RENDERER_SOFTWARE) : NULL;
        CHECK(ren != NULL, "B: software renderer created");
        if (ren) {
            BgaState st;
            bga_state_at(chart, base_t, -1.0, &st);
            CHECK(st.base_bmp == base_id, "B: state base matches");
            SDL_Rect area = { 0, 0, bi->w, bi->h };
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            bga_render(ren, &bank, &st, &area);
            SDL_RenderPresent(ren);
            Uint32 v = 0;
            SDL_Rect one = { 3, 3, 1, 1 };
            SDL_RenderReadPixels(ren, &one, SDL_PIXELFORMAT_RGBA32,
                                 &v, 4);
            int rr = (int)(v & 0xFFu), gg = (int)((v >> 8) & 0xFFu),
                bb = (int)((v >> 16) & 0xFFu);
            CHECK(rr == 255 && gg == 0 && bb == 255,
                  "B: rendered pixel at (3,3) is the marker (%d,%d,%d)",
                  rr, gg, bb);
            SDL_DestroyRenderer(ren);
        }
        if (win) SDL_DestroyWindow(win);
        bga_bank_free(&bank);
    }

    /* --- C. 壊れたキャッシュは原素材へフォールバック --- */
    {
        FILE *fp = fopen(base_cache, "wb");
        if (fp) { fputs("not a png", fp); fclose(fp); }
        BgaBank bank;
        bga_bank_load(&bank, chart);
        const BgaImage *bi = &bank.images[base_id];
        CHECK(bank.loaded[base_id] && bi->upscaled == 0 &&
              bi->src_w == orig_w && bi->src_h == orig_h,
              "C: broken cache -> original fallback (%dx%d)",
              bi->src_w, bi->src_h);
        bga_bank_free(&bank);
    }

    /* 後片付け */
    if (base_cache[0]) unlink(base_cache);
    if (layer_cache[0]) unlink(layer_cache);
    rmdir(cdir);
    rmdir(edir);
    bms_free(chart);
    SDL_Quit();
    printf("%s\n", failures ? "RESULT: FAIL" : "RESULT: PASS");
    return failures ? 1 : 0;
}
