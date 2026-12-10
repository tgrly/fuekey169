/*
 * overlap_test.c - プレイ画面の数値表示の重なり検証（最悪ケース）
 *
 * 使い方: overlap_test <chart> <out.png>
 *   Judge を最悪ケースの値で捏造して playview を 1 フレーム描く:
 *     SCORE = 200000（money 直入れ）、EX = 9999（PGREAT 4000 +
 *     GREAT 1999）、判定カウントは全種 4 桁、ゲージ = 100.0 →
 *     "100%"、コンボ 9999。
 *   さらに footer / ゲージで使う代表文字列の実測幅（fontjp）を出す。
 *   layout_test と同じく SDL ダミー＋ソフトウェアレンダラで描く。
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
#include "fontjp.h"
#include "fontpath.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#define W 1920
#define H 1080

static void print_widths(void)
{
    char path[1024];
    FontJp *reg = NULL, *bold = NULL;
    if (fontpath_find(0, path, sizeof path)) reg = fontjp_load(path);
    if (fontpath_find(1, path, sizeof path)) bold = fontjp_load(path);
    if (!bold) bold = reg;
    if (!reg || !bold) { printf("widths: fonts unavailable\n"); return; }
    printf("widths (reg/bold): "
           "SCORE200000@44=%d EX9999@44=%d cnt9999@30=%d "
           "PGREAT@16=%d POOR@16=%d 100%%@22=%d 100%%@20=%d "
           "80@17=%d 80@13=%d GROOVE@15=%d EX@17=%d SCORE@17=%d\n",
           fontjp_text_width(bold, "200000", 44),
           fontjp_text_width(bold, "9999", 44),
           fontjp_text_width(bold, "9999", 30),
           fontjp_text_width(reg, "PGREAT", 16),
           fontjp_text_width(reg, "POOR", 16),
           fontjp_text_width(bold, "100%", 22),
           fontjp_text_width(bold, "100%", 20),
           fontjp_text_width(bold, "80", 17),
           fontjp_text_width(bold, "80", 13),
           fontjp_text_width(reg, "GROOVE", 15),
           fontjp_text_width(reg, "EX", 17),
           fontjp_text_width(reg, "SCORE", 17));
    if (bold != reg) fontjp_free(bold);
    fontjp_free(reg);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <chart> <out.png>\n",
                argv[0]);
        return 2;
    }
    const char *chart_path = argv[1];
    const char *out_path = argv[2];

    char err[256];
    BmsChart *c = bms_load(chart_path, err, sizeof err);
    if (!c) { fprintf(stderr, "load failed: %s\n", err); return 2; }
    printf("chart: %s key_mode=%d notes=%d duration=%.0fms\n",
           chart_path, c->key_mode, c->note_count, c->duration_ms);

    print_widths();

    /* 最悪ケースの Judge を捏造する */
    Judge jg;
    judge_init(&jg, c);
    jg.count[JUDGE_PGREAT] = 4000;
    jg.count[JUDGE_GREAT]  = 1999;   /* EX = 2*4000 + 1999 = 9999 */
    jg.count[JUDGE_GOOD]   = 1234;
    jg.count[JUDGE_BAD]    = 1234;
    jg.count[JUDGE_POOR]   = 1234;
    jg.judged = 4000 + 1999 + 1234 + 1234 + 1234;
    jg.money = 200000.0;             /* SCORE = 200000 */
    jg.gauge = 100.0;                /* "100%" */
    jg.combo = 9999;
    jg.max_combo = 9999;
    printf("worst-case: score=%d ex=%d gauge=%.1f counts=%d/%d/%d/%d/%d\n",
           judge_score(&jg), judge_ex_score(&jg), jg.gauge,
           jg.count[0], jg.count[1], jg.count[2], jg.count[3], jg.count[4]);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("overlap_test",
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
    double pos = c->duration_ms * 0.5;
    playview_draw(pv, c, &jg, &pl, bank, pos, -1.0, 1.0, 0);
    SDL_RenderPresent(ren);

    int rc = 1;
    SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(
        0, W, H, 32, SDL_PIXELFORMAT_RGBA32);
    if (shot && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32,
                                     shot->pixels, shot->pitch) == 0) {
        if (stbi_write_png(out_path, W, H, 4, shot->pixels, shot->pitch)) {
            printf("wrote %s\n", out_path);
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
    bms_free(c);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return rc;
}
