/*
 * game_test.c - プレイセッションエンジン（src/platform/game.c）の
 * 通し検証。実譜面をオートプレイで開始し、game_tick を回して
 * GAME_FINISHED まで到達すること、結果（全PGREAT・200000点・
 * フルコンボ）がオフライン参照と一致することを確認する。
 *
 * 使い方: game_test <chart> [max_seconds] [offset_ms] [volume_pct]
 * offset_ms / volume_pct は game_start への引き渡し検証用（既定は
 * オフセット 0・音量 100 で従来どおり。オフセット非ゼロでも
 * オートプレイの判定が全PGREAT のまま崩れないことを確認する）。
 * SDL ダミードライバ＋ダミーオーディオで実行する想定（Makefile の
 * gametest ターゲット）。実ウィンドウ/実音の確認は macOS 実機側。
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

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart> [max_seconds]\n", argv[0]);
        return 2;
    }
    double max_sec = argc >= 3 ? atof(argv[2]) : 600.0;
    int offset_ms = argc >= 4 ? atoi(argv[3]) : 0;
    int volume_pct = argc >= 5 ? atoi(argv[4]) : 100;

    GameSession *gs = game_create();
    if (!gs) { fprintf(stderr, "game_create failed\n"); return 1; }

    char err[256];
    if (!game_start(gs, argv[1], 1 /* autoplay */, 4 /* margin */,
                    1 /* header: B */,
                    1.0 /* hispeed */,
                    volume_pct, offset_ms, err, sizeof err)) {
        fprintf(stderr, "game_start failed: %s\n", err);
        game_destroy(gs);
        return 1;
    }
    CHECK(game_is_playing(gs), "session is playing after start");

    int state = GAME_RUNNING;
    long ticks = 0;
    Uint64 t0 = SDL_GetPerformanceCounter();
    while (state == GAME_RUNNING) {
        state = game_tick(gs);
        ticks++;
        double elapsed = (double)(SDL_GetPerformanceCounter() - t0) *
                         1000.0 / (double)SDL_GetPerformanceFrequency();
        if (elapsed > max_sec * 1000.0) {
            printf("  timeout after %.0f ms (%ld ticks)\n", elapsed, ticks);
            failures++;
            break;
        }
        SDL_Delay(16);
    }
    double wall_ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency();
    printf("ticks=%ld wall=%.0fms final_state=%d\n", ticks, wall_ms, state);
    CHECK(state == GAME_FINISHED, "reached GAME_FINISHED (%d)", state);

    GameResult r;
    game_result(gs, &r);
    printf("result: score=%d ex=%d max_combo=%d judged=%d/%d gauge=%.1f "
           "cleared=%d fc=%d counts=%d/%d/%d/%d/%d/%d\n",
           r.score, r.ex_score, r.max_combo, r.judged, r.total_notes,
           r.gauge, r.cleared, r.full_combo,
           r.count[0], r.count[1], r.count[2], r.count[3], r.count[4],
           r.count[5]);
    CHECK(r.judged == r.total_notes, "all notes judged (%d/%d)",
          r.judged, r.total_notes);
    CHECK(r.count[0] == r.total_notes, "all PGREAT (%d)", r.count[0]);
    CHECK(r.score == 200000, "score is 200000 (%d)", r.score);
    CHECK(r.full_combo == 1, "full combo");
    CHECK(r.cleared == 1, "cleared");

    /* ゲージ履歴（リザルトの推移グラフ用）: 250ms 間隔で記録され、
     * 位置は単調増加、末尾は最終ゲージと一致すること。オートプレイ
     * （フルコンボ）ではコンボ切れマーカーは 0 件のはず */
    printf("gauge history: count=%d breaks=%d\n",
           r.gauge_hist_count, r.combo_break_count);
    CHECK(r.gauge_hist_count > 10, "history recorded (%d samples)",
          r.gauge_hist_count);
    if (r.gauge_hist_count > 0) {
        int mono = 1;
        for (int i = 1; i < r.gauge_hist_count; i++)
            if (r.gauge_hist_pos[i] < r.gauge_hist_pos[i - 1]) mono = 0;
        CHECK(mono, "history positions are non-decreasing");
        CHECK(r.gauge_hist_pos[0] >= 0, "history starts at >= 0 (%.0f)",
              r.gauge_hist_pos[0]);
        double last_g = r.gauge_hist_gauge[r.gauge_hist_count - 1];
        CHECK(last_g - r.gauge < 0.01 && r.gauge - last_g < 0.01,
              "last sample gauge == final gauge (%.2f vs %.2f)",
              last_g, r.gauge);
        /* プレイヤーの終了検出は duration_ms（最終ノート位置）を
         * 数秒過ぎてから立つため、末尾サンプルはその分だけ
         * duration を超え得る（実測で約1.5秒）。グラフの横軸は
         * 実経過時間なので、その範囲なら正常とする */
        CHECK(r.gauge_hist_pos[r.gauge_hist_count - 1] <=
                  r.duration_ms + 5000.0,
              "last sample within duration+tail (%.0f <= %.0f)",
              r.gauge_hist_pos[r.gauge_hist_count - 1], r.duration_ms);
    }
    CHECK(r.combo_break_count == 0,
          "no combo breaks on full combo (%d)", r.combo_break_count);

    /* 描画確認用: 環境変数 F169_HIST_CSV にパスがあれば履歴を
     * CSV（pos_ms,gauge）で書き出す */
    const char *csv_path = getenv("F169_HIST_CSV");
    if (csv_path && csv_path[0]) {
        FILE *fp = fopen(csv_path, "w");
        if (fp) {
            for (int i = 0; i < r.gauge_hist_count; i++)
                fprintf(fp, "%.1f,%.3f\n", r.gauge_hist_pos[i],
                        r.gauge_hist_gauge[i]);
            fclose(fp);
            printf("history csv: %s\n", csv_path);
        }
    }

    game_destroy(gs);
    printf("game_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
