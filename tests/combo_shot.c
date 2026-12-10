/*
 * combo_shot.c - 判定ポップアップ＋コンボ表示の描画確認用ツール。
 * オートプレイで譜面を進め、判定文字（PGREAT のオレンジ）が
 * 判定エリアに出ているフレームを検出して PNG に保存する。
 * 使い方: combo_shot <chart> <out.png> [max_ticks]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "game.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <chart> <out.png>\n", argv[0]);
        return 2;
    }
    GameSession *gs = game_create();
    if (!gs) return 1;
    char err[256];
    if (!game_start(gs, argv[1], 1 /* autoplay */, 4 /* margin */,
                    1 /* header: B */, 1.0 /* hispeed */,
                    100, 0, err, sizeof err)) {
        fprintf(stderr, "game_start failed: %s\n", err);
        game_destroy(gs);
        return 1;
    }
    SDL_Renderer *ren = game_renderer(gs);
    int ow = 0, oh = 0;
    SDL_GetRendererOutputSize(ren, &ow, &oh);
    printf("output: %dx%d\n", ow, oh);
    unsigned char *px = malloc((size_t)ow * oh * 4);
    if (!px) return 1;

    /* 判定文字エリア（論理座標 x 150..500, y 650..770）を
     * 出力座標へ。スクラッチレーン（x<156）の地色やノートを
     * 拾わないよう、判定文字が出る範囲だけに絞る */
    int ax0 = (int)(150.0 * ow / 1920.0), ax1 = (int)(500.0 * ow / 1920.0);
    int ay0 = (int)(650.0 * oh / 1080.0), ay1 = (int)(770.0 * oh / 1080.0);
    long min_tick = argc >= 4 ? atol(argv[3]) : 0;

    int saved = 0;
    for (long tick = 0; tick < 40000 && !saved; tick++) {
        int st = game_tick(gs);
        if (st != GAME_RUNNING) break;
        if (tick < min_tick || tick % 3) continue;
        SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32,
                             px, ow * 4);
        /* PGREAT のオレンジ（高 R・中 G・低 B）を探す */
        int hits = 0;
        for (int y = ay0; y < ay1 && hits < 120; y += 2)
            for (int x = ax0; x < ax1; x += 2) {
                const unsigned char *p =
                    px + ((size_t)y * ow + x) * 4;
                if (p[0] > 200 && p[1] > 70 && p[1] < 180 && p[2] < 70)
                    hits++;
            }
        if (hits >= 120) {
            if (stbi_write_png(argv[2], ow, oh, 4, px, ow * 4)) {
                printf("saved %s at tick %ld\n", argv[2], tick);
                saved = 1;
            }
        }
        SDL_Delay(4);
    }
    if (!saved) printf("no judge popup frame captured\n");
    game_key_event(gs, "Escape", 1);
    game_tick(gs);
    game_destroy(gs);
    free(px);
    return saved ? 0 : 1;
}
