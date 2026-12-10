/*
 * hs_test.c - HS（ハイスピード）2方式のスクロール速度実測
 *
 * 使い方: hs_test <workdir>
 *
 * BPM の違う2譜面（BPM100 / BPM200、拍配置は同一でスクラッチ
 * ノート1個のみ）をその場で生成し、playview をオフスクリーンで
 * 描いてスクラッチノート（オレンジ）のピクセル位置を2時刻で
 * 読み、落下速度 px/ms と「レーン高さ 800px を進む時間＝表示
 * 時間」を実測する。
 *
 *   旧式（倍率、hs_mode=0, hispeed=1.0）: 表示時間は両譜面とも
 *     800 / (0.42 × 1.0) = 約1905ms（従来どおり）
 *   新基準（表示時間、hs_mode=1, display_time_ms=500）: 表示時間は
 *     両譜面とも約500ms（BPM によらず指定どおり）
 *   新基準 display_time_ms=1000 でも同様に約1000ms
 *
 * SDL ダミービデオ＋ソフトウェアレンダラでヘッドレスに描く。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "bms.h"
#include "judge.h"
#include "player.h"
#include "bga.h"
#include "playview.h"
#include "config.h"

#define W 1920
#define H 1080
#define LANE_Y 36
#define JUDGE_Y (36 + HS_LANE_HEIGHT_PX)
#define SCAN_X 108   /* スクラッチ列（x=60, w=96）の中心 */

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  PASS "); } \
    else { printf("  FAIL "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static void write_chart(const char *path, int bpm)
{
    FILE *fp = fopen(path, "w");
    fprintf(fp, "#PLAYER 1\n#GENRE hs-test\n#TITLE hs fixture\n"
                "#ARTIST fuekey169\n#BPM %d\n#PLAYLEVEL 7\n"
                "#TOTAL 300\n#LNTYPE 1\n#WAV01 key.wav\n\n"
                "#00416:01\n", bpm);
    fclose(fp);
}

static SDL_Surface *shot;
static SDL_Renderer *ren;

/* pos 時点の1フレームを描き、スクラッチノートの下端 y を返す。
 * 見つからなければ -1 */
static int note_bottom_y(PlayView *pv, const BmsChart *c, Judge *jg,
                         Player *pl, BgaBank *bank, double pos,
                         double eff_hs)
{
    playview_draw(pv, c, jg, pl, bank, pos, -1.0, eff_hs, 0);
    SDL_RenderPresent(ren);
    if (SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32,
                             shot->pixels, shot->pitch) != 0)
        return -1;
    const Uint32 *px = (const Uint32 *)shot->pixels;
    int pitch_px = shot->pitch / 4;
    int best = -1;
    for (int y = LANE_Y; y < JUDGE_Y - 6; y++) {
        Uint32 p = px[y * pitch_px + SCAN_X];
        Uint8 r, g, b, a;
        SDL_GetRGBA(p, shot->format, &r, &g, &b, &a);
        if (r == 249 && g == 115 && b == 22)
            best = y;   /* 最も下のオレンジ行 = ノート下端 */
    }
    return best;
}

/* ノート時刻 note_t に対し dt1/dt2 ms 手前の2フレームから
 * 表示時間（レーン高さを進む時間）を実測する */
static double measure_display_ms(PlayView *pv, const BmsChart *c,
                                 Judge *jg, Player *pl, BgaBank *bank,
                                 double note_t, double eff_hs,
                                 double *out_px_per_ms)
{
    double dt1 = 400.0, dt2 = 300.0;
    judge_update(jg, note_t - dt1);
    int y1 = note_bottom_y(pv, c, jg, pl, bank, note_t - dt1, eff_hs);
    judge_update(jg, note_t - dt2);
    int y2 = note_bottom_y(pv, c, jg, pl, bank, note_t - dt2, eff_hs);
    if (y1 < 0 || y2 < 0 || y2 <= y1) {
        if (out_px_per_ms) *out_px_per_ms = -1;
        return -1;
    }
    double ppm = (double)(y2 - y1) / (dt1 - dt2);
    if (out_px_per_ms) *out_px_per_ms = ppm;
    return HS_LANE_HEIGHT_PX / ppm;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <workdir>\n", argv[0]);
        return 2;
    }
    char p100[1024], p200[1024];
    snprintf(p100, sizeof p100, "%s/hs100.bms", argv[1]);
    snprintf(p200, sizeof p200, "%s/hs200.bms", argv[1]);
    write_chart(p100, 100);
    write_chart(p200, 200);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("hs_test", SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED, W, H,
                                       SDL_WINDOW_HIDDEN);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(ren, W, H);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    shot = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32,
                                          SDL_PIXELFORMAT_RGBA32);

    const char *paths[2] = { p100, p200 };
    const char *names[2] = { "BPM100", "BPM200" };

    struct { const char *label; Config cfg; double expect; double tol; }
    cases[3];
    config_defaults(&cases[0].cfg);
    cases[0].label = "old mode (multiplier x1.00)";
    cases[0].cfg.hs_mode = 0; cases[0].cfg.hispeed = 1.0;
    cases[0].expect = 1905.0; cases[0].tol = 60.0;
    config_defaults(&cases[1].cfg);
    cases[1].label = "new mode (display 500ms)";
    cases[1].cfg.hs_mode = 1; cases[1].cfg.display_time_ms = 500;
    cases[1].expect = 500.0; cases[1].tol = 25.0;
    config_defaults(&cases[2].cfg);
    cases[2].label = "new mode (display 1000ms)";
    cases[2].cfg.hs_mode = 1; cases[2].cfg.display_time_ms = 1000;
    cases[2].expect = 1000.0; cases[2].tol = 40.0;

    for (int ci = 0; ci < 3; ci++) {
        double eff = config_effective_hispeed(&cases[ci].cfg);
        printf("case: %s (effective hispeed=%.4f)\n",
               cases[ci].label, eff);
        for (int i = 0; i < 2; i++) {
            char err[256];
            BmsChart *c = bms_load(paths[i], err, sizeof err);
            if (!c) { fprintf(stderr, "load failed: %s\n", err); return 2; }
            double note_t = c->notes[0].time_ms;
            Judge jg;
            judge_init(&jg, c);
            Player pl;
            memset(&pl, 0, sizeof pl);
            player_init(&pl, c, NULL);
            BgaBank *bank = calloc(1, sizeof(BgaBank));
            bga_bank_load(bank, c);
            PlayView *pv = playview_create(ren);
            double ppm = -1;
            double disp = measure_display_ms(pv, c, &jg, &pl, bank,
                                             note_t, eff, &ppm);
            printf("  %s: note_t=%.0fms px/ms=%.3f display=%.1fms "
                   "(expect %.0f)\n",
                   names[i], note_t, ppm, disp, cases[ci].expect);
            CHECK(disp > 0 && fabs(disp - cases[ci].expect) <= cases[ci].tol,
                  "%s display time within tolerance", names[i]);
            playview_destroy(pv);
            bga_bank_free(bank);
            free(bank);
            judge_free(&jg);
            bms_free(c);
        }
    }

    SDL_FreeSurface(shot);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf(failures ? "hs_test: FAIL (%d)\n" : "hs_test: PASS\n", failures);
    return failures ? 1 : 0;
}
