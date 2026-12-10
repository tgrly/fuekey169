/*
 * resolution_test.c - プレイ画面の実効解像度の実測ハーネス
 *
 * 使い方: resolution_test <chart> <out.png> <out_w> <out_h> <quality>
 *                         [time_ms]
 *   out_w/out_h : レンダラの出力ピクセル数（製品ウィンドウの
 *                 drawable サイズを再現する）
 *   quality     : -1 = SDL_HINT_RENDER_SCALE_QUALITY を設定しない
 *                 （SDL 既定のまま）、0/1/2 = ヒントを設定する
 *   論理サイズは製品と同じ 1920x1080 固定。
 *
 * 製品経路（game.c）の設定を再現して1フレーム描き、出力サイズ・
 * テクスチャのスケールモード・描画時間を実測して PNG を書き出す。
 * sim 部は layout_test.c と同一流儀（全ノート定刻 press/release）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "bms.h"
#include "judge.h"
#include "player.h"
#include "bga.h"
#include "playview.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#define W 1920
#define H 1080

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

static void sim_run(const BmsChart *c, const SimEvent *ev, int ec,
                    double end_pos, Judge *out)
{
    judge_init(out, c);
    int ei = 0;
    for (double pos = 0.0; pos <= end_pos; pos += 10.0) {
        judge_update(out, pos);
        while (ei < ec && ev[ei].time <= pos) {
            judge_update(out, ev[ei].time);
            if (ev[ei].is_release)
                judge_release(out, ev[ei].lane, ev[ei].time);
            else {
                JudgeEvent jev;
                judge_press(out, ev[ei].lane, ev[ei].time, &jev);
            }
            ei++;
        }
    }
    judge_update(out, end_pos);
}

int main(int argc, char **argv)
{
    if (argc < 6) {
        fprintf(stderr, "usage: %s <chart> <out.png> <out_w> <out_h> "
                        "<quality|-1> [time_ms]\n", argv[0]);
        return 2;
    }
    const char *chart_path = argv[1];
    const char *out_path = argv[2];
    int out_w = atoi(argv[3]);
    int out_h = atoi(argv[4]);
    int quality = atoi(argv[5]);
    double T = argc >= 7 ? atof(argv[6]) : 71625.0;

    if (quality >= 0) {
        char qb[2] = { (char)('0' + quality), '\0' };
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, qb);
    }

    char err[256];
    BmsChart *c = bms_load(chart_path, err, sizeof err);
    if (!c) { fprintf(stderr, "load failed: %s\n", err); return 2; }

    int ec = 0;
    SimEvent *ev = sim_build(c, &ec);
    Judge jg;
    sim_run(c, ev, ec, T, &jg);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("resolution_test",
                                       SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       out_w, out_h, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(ren, W, H);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    int rw = 0, rh = 0;
    SDL_GetRendererOutputSize(ren, &rw, &rh);
    printf("renderer output: %dx%d (requested %dx%d, logical %dx%d)\n",
           rw, rh, out_w, out_h, W, H);

    /* テクスチャのスケールモード（ヒント未設定時の SDL 既定を実測） */
    {
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(
            0, 4, 4, 32, SDL_PIXELFORMAT_RGBA32);
        SDL_Texture *t = SDL_CreateTextureFromSurface(ren, s);
        SDL_ScaleMode mode = SDL_ScaleModeNearest;
        if (t && SDL_GetTextureScaleMode(t, &mode) == 0)
            printf("texture scale mode (fresh texture): %s\n",
                   mode == SDL_ScaleModeLinear ? "linear" :
                   mode == SDL_ScaleModeBest ? "best" : "nearest");
        if (t) SDL_DestroyTexture(t);
        if (s) SDL_FreeSurface(s);
    }

    BgaBank *bank = calloc(1, sizeof(BgaBank));
    bga_bank_load(bank, c);
    Player pl;
    memset(&pl, 0, sizeof pl);
    player_init(&pl, c, NULL);

    PlayView *pv = playview_create(ren);
    /* ウォームアップ（テクスチャ初回生成を含まない定常コストを測る） */
    playview_draw(pv, c, &jg, &pl, bank, T, -1.0, 1.0, 0);
    SDL_RenderPresent(ren);

    Uint64 t0 = SDL_GetPerformanceCounter();
    playview_draw(pv, c, &jg, &pl, bank, T, -1.0, 1.0, 0);
    SDL_RenderPresent(ren);
    double draw_ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency();
    printf("draw+present: %.2f ms (software renderer, output %dx%d)\n",
           draw_ms, rw, rh);

    int rc = 1;
    SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(
        0, rw, rh, 32, SDL_PIXELFORMAT_RGBA32);
    if (shot && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32,
                                     shot->pixels, shot->pitch) == 0) {
        if (stbi_write_png(out_path, rw, rh, 4, shot->pixels, shot->pitch)) {
            printf("wrote %s\n", out_path);
            rc = 0;
        }
    } else {
        fprintf(stderr, "readpixels failed: %s\n", SDL_GetError());
    }

    if (shot) SDL_FreeSurface(shot);
    playview_destroy(pv);
    bga_bank_free(bank);
    free(bank);
    judge_free(&jg);
    free(ev);
    bms_free(c);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return rc;
}
