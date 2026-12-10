/*
 * keyflow_test.c - プレイ中のキー操作経路の通し検証。
 *
 * シェル注入経路（game_key_event）が C 側の操作へ正しく流れる
 * ことを、実セッションで確認する:
 *   1. Esc 注入 → 次の tick で GAME_ABORTED になる
 *   2. P 注入 → ポーズ往復が効く
 *   3. 手動プレイ開始後に Tab 注入 → オートプレイへ切り替わり
 *      最後まで完走する。結果の autoplay フラグが立ち（途中から
 *      オートが入ったプレイはベスト記録対象外）、切替前の
 *      ノートは POOR（手動で無入力）、切替後は自動打鍵される
 *   4. 二重配信の無害化: 同じ down の重複注入では P のポーズが
 *      往復せず、レーンキーの空POORも1回だけ数えられる
 *
 * 使い方: keyflow_test <chart> [chart_for_tab]
 * chart_for_tab は冒頭からノートのある長い譜面（パート3用。
 * 省略時は chart を使う）。パート3は「切替前のノートが
 * POOR になる」ことも見るため、開始直後からノートが降る
 * 譜面が必要（min7k フィクスチャは初ノートが遅く不適）。
 * SDL ダミードライバ＋ダミーオーディオで実行する想定
 * （Makefile の keyflowtest ターゲット）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "game.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static GameSession *start_manual(const char *chart)
{
    GameSession *gs = game_create();
    if (!gs) return NULL;
    char err[256];
    if (!game_start(gs, chart, 0 /* manual */, 4 /* margin */,
                    1 /* header: B */, 1.0 /* hispeed */,
                    100, 0, err, sizeof err)) {
        fprintf(stderr, "game_start failed: %s\n", err);
        game_destroy(gs);
        return NULL;
    }
    return gs;
}

/* 指定ミリ秒（ウォール）だけ tick を回す。終了状態ならそれを返す */
static int run_for(GameSession *gs, double ms)
{
    int state = GAME_RUNNING;
    Uint64 t0 = SDL_GetPerformanceCounter();
    while (state == GAME_RUNNING) {
        state = game_tick(gs);
        double el = (double)(SDL_GetPerformanceCounter() - t0) *
                    1000.0 / (double)SDL_GetPerformanceFrequency();
        if (el >= ms) break;
        SDL_Delay(8);
    }
    return state;
}

static int run_until_done(GameSession *gs, double timeout_ms)
{
    int state = GAME_RUNNING;
    Uint64 t0 = SDL_GetPerformanceCounter();
    while (state == GAME_RUNNING) {
        state = game_tick(gs);
        double el = (double)(SDL_GetPerformanceCounter() - t0) *
                    1000.0 / (double)SDL_GetPerformanceFrequency();
        if (el > timeout_ms) break;
        SDL_Delay(8);
    }
    return state;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart>\n", argv[0]);
        return 2;
    }
    const char *chart = argv[1];

    /* --- 1. Esc で中断できる --- */
    printf("[1] Esc abort via game_key_event\n");
    {
        GameSession *gs = start_manual(chart);
        CHECK(gs != NULL, "manual session started");
        if (gs) {
            int st = run_for(gs, 500);
            CHECK(st == GAME_RUNNING, "still running before Esc (%d)", st);
            game_key_event(gs, "Escape", 1);
            st = run_until_done(gs, 3000);
            CHECK(st == GAME_ABORTED, "aborted after Esc (%d)", st);
            game_destroy(gs);
        }
    }

    /* --- 2. P でポーズ往復 --- */
    printf("[2] P pause toggle via game_key_event\n");
    {
        GameSession *gs = start_manual(chart);
        CHECK(gs != NULL, "manual session started");
        if (gs) {
            run_for(gs, 300);
            game_key_event(gs, "P", 1);
            run_for(gs, 100);
            CHECK(game_is_paused(gs), "paused after P");
            game_key_event(gs, "P", 0);
            game_key_event(gs, "P", 1);
            run_for(gs, 100);
            CHECK(!game_is_paused(gs), "resumed after P again");
            game_key_event(gs, "Escape", 1);
            run_until_done(gs, 3000);
            game_destroy(gs);
        }
    }

    /* --- 3. Tab でオートプレイへ途中切替 --- */
    printf("[3] Tab autoplay toggle mid-play\n");
    {
        GameSession *gs = start_manual(argc >= 3 ? argv[2] : chart);
        CHECK(gs != NULL, "manual session started");
        if (gs) {
            /* 手動モードのクロックは実時間相当で進むため、
             * 初ノートを確実に過ぎてから切り替える（Spaceship
             * beginner の初ノートは約4秒。8秒回せば複数ノートが
             * 無入力で POOR になる）。完走も実時間相当かかる
             * （130秒譜面＋余裕） */
            run_for(gs, 8000);
            game_key_event(gs, "Tab", 1);
            int st = run_until_done(gs, 240000);
            CHECK(st == GAME_FINISHED, "finished after Tab (%d)", st);
            GameResult r;
            game_result(gs, &r);
            printf("result: score=%d max_combo=%d judged=%d/%d "
                   "counts=%d/%d/%d/%d/%d/%d autoplay=%d\n",
                   r.score, r.max_combo, r.judged, r.total_notes,
                   r.count[0], r.count[1], r.count[2], r.count[3],
                   r.count[4], r.count[5], r.autoplay);
            CHECK(r.autoplay == 1,
                  "result autoplay flag set (best-score exclusion)");
            CHECK(r.judged == r.total_notes,
                  "all notes judged (%d/%d)", r.judged, r.total_notes);
            CHECK(r.count[4] > 0,
                  "pre-toggle notes missed as POOR (%d)", r.count[4]);
            CHECK(r.count[0] > 0,
                  "post-toggle notes auto-hit as PGREAT (%d)",
                  r.count[0]);
            game_destroy(gs);
        }
    }

    /* --- 4. 二重配信（同じ down の重複）が無害か ---
     * SDL 経路とシェル注入経路の両方から同じキーが届く環境でも、
     * C 側の押下状態管理で重複が捨てられることを確認する:
     * P の down を up 無しで2回送ってもポーズは1回だけ切り替わり、
     * レーンキーの down 重複では空POORが1回だけ数えられる */
    printf("[4] duplicate key delivery dedup\n");
    {
        GameSession *gs = start_manual(chart);
        CHECK(gs != NULL, "manual session started");
        if (gs) {
            run_for(gs, 300);
            game_key_event(gs, "P", 1);
            game_key_event(gs, "P", 1);
            run_for(gs, 100);
            CHECK(game_is_paused(gs),
                  "paused once after duplicated P down");
            game_key_event(gs, "P", 0);
            game_key_event(gs, "P", 0); /* 対の無い up は捨てられる */
            game_key_event(gs, "P", 1);
            run_for(gs, 100);
            CHECK(!game_is_paused(gs), "resumed after P up + down");
            game_key_event(gs, "P", 0);
            /* レーンキー（Z = lane 0）の down 重複。冒頭は
             * ノートが無いので押下は空POORになる */
            game_key_event(gs, "Z", 1);
            game_key_event(gs, "Z", 1);
            run_for(gs, 100);
            GameResult r;
            game_result(gs, &r);
            CHECK(r.count[5] == 1,
                  "empty poor counted once (%d)", r.count[5]);
            game_key_event(gs, "Z", 0);
            game_key_event(gs, "Escape", 1);
            run_until_done(gs, 3000);
            game_destroy(gs);
        }
    }

    printf(failures ? "keyflow_test: %d FAILURES\n"
                    : "keyflow_test: all ok\n", failures);
    return failures ? 1 : 0;
}
