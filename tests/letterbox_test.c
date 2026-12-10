/*
 * letterbox_test.c - レターボックス帯の残像対策の実測検証。
 *
 * ウィンドウのアスペクトが 16:9 と異なる場合、論理サイズ
 * （1920x1080）の外側に出る帯は playview の描画範囲外になる。
 * game_tick が毎フレーム出力全体を黒でクリアするようになった
 * こと（2026-12-08 本人指摘「プレイ画面の上下に動画の描画が
 * 残る」への対応）を、帯へ意図的に赤を塗ってから tick し、
 * 帯のピクセルが黒へ戻ることで確認する。
 *
 * 使い方: letterbox_test <chart>
 * SDL ダミードライバ＋ダミーオーディオで実行する想定
 * （Makefile の letterboxtest ターゲット）。
 */
#include <stdio.h>
#include <stdlib.h>

#include <SDL.h>

#include "game.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static void read_px(SDL_Renderer *ren, int x, int y,
                    Uint8 *r, Uint8 *g, Uint8 *b)
{
    SDL_Rect rc = { x, y, 1, 1 };
    Uint32 px = 0;
    SDL_RenderReadPixels(ren, &rc, SDL_PIXELFORMAT_ARGB8888, &px, 4);
    *r = (Uint8)((px >> 16) & 0xff);
    *g = (Uint8)((px >> 8) & 0xff);
    *b = (Uint8)(px & 0xff);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart>\n", argv[0]);
        return 2;
    }
    GameSession *gs = game_create();
    if (!gs) { fprintf(stderr, "game_create failed\n"); return 1; }
    /* 1:1 のフレームで開始し、上下に大きな帯を作る */
    game_set_window_frame(gs, 0, 0, 1000, 1000);
    char err[256];
    if (!game_start(gs, argv[1], 1 /* autoplay */, 4 /* margin */,
                    1 /* header: B */, 1.0 /* hispeed */,
                    100, 0, err, sizeof err)) {
        fprintf(stderr, "game_start failed: %s\n", err);
        game_destroy(gs);
        return 1;
    }
    /* 数フレーム進める */
    for (int i = 0; i < 10; i++) { game_tick(gs); SDL_Delay(8); }

    SDL_Renderer *ren = game_renderer(gs);
    CHECK(ren != NULL, "renderer accessible");
    int ow = 0, oh = 0;
    SDL_GetRendererOutputSize(ren, &ow, &oh);
    printf("renderer output: %dx%d\n", ow, oh);
    CHECK(ow == 1000 && oh == 1000, "output is 1000x1000 (%dx%d)", ow, oh);

    /* 残像の再現: 論理サイズを外して出力全体を赤で塗りつぶす
     * （読み取りは Present 前のバックバッファに対して行う。
     * Present 後はバッファが入れ替わり未定義になるため） */
    SDL_RenderSetLogicalSize(ren, 0, 0);
    SDL_SetRenderDrawColor(ren, 255, 0, 0, 255);
    SDL_RenderClear(ren);
    Uint8 r, g, b;
    read_px(ren, 500, 20, &r, &g, &b);
    CHECK(r == 255 && g == 0 && b == 0,
          "bar painted red before tick (%d,%d,%d)", r, g, b);
    SDL_RenderPresent(ren);
    SDL_RenderSetLogicalSize(ren, 1920, 1080);

    /* 1 tick で帯が黒へ戻ること（game_tick の全体クリア） */
    game_tick(gs);
    read_px(ren, 500, 20, &r, &g, &b);
    CHECK(r == 0 && g == 0 && b == 0,
          "top bar cleared to black after tick (%d,%d,%d)", r, g, b);
    read_px(ren, 500, 980, &r, &g, &b);
    CHECK(r == 0 && g == 0 && b == 0,
          "bottom bar cleared to black after tick (%d,%d,%d)", r, g, b);
    /* ビューポート内（中央）は赤でないこと（通常描画されている） */
    read_px(ren, 500, 500, &r, &g, &b);
    CHECK(!(r == 255 && g == 0 && b == 0),
          "viewport content drawn (%d,%d,%d)", r, g, b);

    game_key_event(gs, "Escape", 1);
    game_tick(gs);
    game_destroy(gs);
    printf(failures ? "letterbox_test: %d FAILURES\n"
                    : "letterbox_test: all ok\n", failures);
    return failures ? 1 : 0;
}
