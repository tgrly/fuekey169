/*
 * layout_test.c - キー数別プレイ画面レイアウトの検証＋スクリーンショット
 *
 * 使い方: layout_test <chart> <out.png> [time_ms] [header_mode]
 *         [dark_mode] [scratch_pos]
 *   time_ms を渡すとスクリーンショット時刻を密度最大窓ではなく
 *   その時刻にする（LN 等の特定要素を写すため）。"-" で自動。
 *   header_mode は 0=A（消す）/ 1=B（移す、既定）
 *   scratch_pos は 5/7keys のスクラッチ位置 0=左端（既定）/
 *   1=右端（他のキー数では無効）
 *   1. 譜面をオートプレイ sim（全ノート定刻 press/release）で最後まで
 *      流し、判定・スコアを出力する。core_test の参照値と比較する
 *   2. ノート密度が最大の 2000ms 窓の開始時刻まで sim を進めた状態で
 *      playview を 1 フレーム描き、PNG を書き出す
 *   3. そのキー数モードのキーコンフィグ（既定配置の解決結果）も出す
 *
 * SDL ダミービデオ＋ソフトウェアレンダラでヘッドレスに描く。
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
#include "config.h"
#include "keycfg.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#define W 1920
#define H 1080

/* ---------------- sim イベント（core_test / game.c と同一流儀） -------- */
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

/* sim を end_pos まで進めた Judge を作る（10ms 刻み、参照実行と同一） */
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
    if (argc < 3) {
        fprintf(stderr, "usage: %s <chart> <out.png>\n", argv[0]);
        return 2;
    }
    const char *chart_path = argv[1];
    const char *out_path = argv[2];

    char err[256];
    BmsChart *c = bms_load(chart_path, err, sizeof err);
    if (!c) { fprintf(stderr, "load failed: %s\n", err); return 2; }
    printf("chart: %s key_mode=%d notes=%d lanes=%d duration=%.0fms\n",
           chart_path, c->key_mode, c->note_count, c->lane_count,
           c->duration_ms);

    /* キーコンフィグ（既定）の解決結果 */
    {
        Config cfg;
        config_defaults(&cfg);
        SDL_Keycode map[CONFIG_KEY_LANES];
        keycfg_resolve(&cfg, c->key_mode, map);
        printf("keymap (mode %d):", c->key_mode);
        for (int l = 0; l < CONFIG_KEY_LANES; l++) {
            if (map[l] != SDLK_UNKNOWN)
                printf(" lane%d=%s", l, SDL_GetKeyName(map[l]));
        }
        printf("\n");
    }

    int ec = 0;
    SimEvent *ev = sim_build(c, &ec);

    /* ---- 全体 sim（検証） ---- */
    Judge full;
    sim_run(c, ev, ec, c->duration_ms + 3000.0, &full);
    printf("judge: score=%d ex=%d max_combo=%d judged=%d/%d "
           "counts=%d/%d/%d/%d/%d/%d gauge=%.1f\n",
           judge_score(&full), judge_ex_score(&full), full.max_combo,
           full.judged, c->note_count,
           full.count[0], full.count[1], full.count[2],
           full.count[3], full.count[4], full.count[5], full.gauge);
    judge_free(&full);

    /* ---- スクリーンショット時刻（密度最大の 2000ms 窓） ---- */
    double T = 0.0;
    int best = 0;
    for (int i = 0; i < c->note_count; i++) {
        int cnt = 0;
        for (int j = i; j < c->note_count &&
                        c->notes[j].time_ms < c->notes[i].time_ms + 2000.0;
             j++)
            cnt++;
        if (cnt > best) { best = cnt; T = c->notes[i].time_ms; }
    }
    if (argc >= 4 && strcmp(argv[3], "-") != 0)
        T = atof(argv[3]);   /* 時刻の明示指定が優先 */
    int header_mode = argc >= 5 ? atoi(argv[4]) : 1;
    Judge jg;
    sim_run(c, ev, ec, T, &jg);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("layout_test",
                                       SDL_WINDOWPOS_UNDEFINED,
                                       SDL_WINDOWPOS_UNDEFINED,
                                       W, H, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(ren, W, H);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    BgaBank *bank = calloc(1, sizeof(BgaBank));
    bga_bank_load(bank, c);
    Player pl;
    memset(&pl, 0, sizeof pl);
    player_init(&pl, c, NULL);

    PlayView *pv = playview_create(ren);
    playview_set_header_mode(pv, header_mode);
    printf("header_mode=%d\n", playview_header_mode(pv));
    int dark_mode = argc >= 6 ? atoi(argv[5]) : 0;
    playview_set_dark_mode(pv, dark_mode);
    printf("dark_mode=%d\n", playview_dark_mode(pv));
    if (argc >= 7) {
        int sp = atoi(argv[6]) ? 1 : 0;
        playview_set_scratch_pos(pv, c->key_mode, sp);
        printf("scratch_pos(mode %d)=%d\n", c->key_mode,
               playview_scratch_pos(pv, c->key_mode));
    }
    playview_draw(pv, c, &jg, &pl, bank, T, -1.0, 1.0, 0);
    SDL_RenderPresent(ren);

    int rc = 1;
    SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(
        0, W, H, 32, SDL_PIXELFORMAT_RGBA32);
    if (shot && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32,
                                     shot->pixels, shot->pitch) == 0) {
        if (stbi_write_png(out_path, W, H, 4, shot->pixels, shot->pitch)) {
            printf("wrote %s (T=%.0fms, notes in window=%d)\n",
                   out_path, T, best);
            rc = 0;
        } else {
            fprintf(stderr, "png write failed: %s\n", out_path);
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
