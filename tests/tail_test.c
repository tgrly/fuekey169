/*
 * tail_test.c - BGM テール（リザルトへの鳴り越し）の通し検証。
 *
 * フィクスチャ譜面（tests/fixtures/tail7k/tail7k.bms）は、BPM120
 * で最終小節（#003）の頭に 8 秒の BGM を置く。終了判定は
 * duration(8000ms) + 最終小節(2000ms) = 10000ms で立つため、
 * 終了時点で BGM はあと約 4 秒鳴り続けるはず。
 *
 * 検証すること:
 *   1. GAME_FINISHED の直後も BGM ボイスが生きている
 *   2. 終了後もミックスが進み、実際に音が出続けている
 *      （ミックスタップの RMS で測る。ダミーオーディオの
 *      コールバックが実時間で mixer_render を回す前提）
 *   3. game_stop_tail() で即座に止まる
 *   4. 中断（Esc 経路）では従来どおりテールが残らない
 *
 * 使い方: tail_test <chart>
 * SDL ダミードライバ＋ダミーオーディオで実行する想定
 * （Makefile の tailtest ターゲット）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "game.h"
#include "sound.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

/* ミックスタップ: 出力ブロックの二乗和とフレーム数を貯める */
static SDL_mutex *tap_lock;
static double tap_sumsq;
static long   tap_frames;

static void tap_reset(void)
{
    SDL_LockMutex(tap_lock);
    tap_sumsq = 0.0;
    tap_frames = 0;
    SDL_UnlockMutex(tap_lock);
}

static double tap_rms(void)
{
    SDL_LockMutex(tap_lock);
    double s = tap_sumsq;
    long f = tap_frames;
    SDL_UnlockMutex(tap_lock);
    if (f <= 0) return 0.0;
    return sqrt(s / (double)f / 2.0); /* ステレオ2chで割る */
}

static void tap_fn(void *ud, const float *raw, const float *out,
                   int frames)
{
    (void)ud; (void)raw;
    double s = 0.0;
    for (int i = 0; i < frames * 2; i++) s += (double)out[i] * out[i];
    SDL_LockMutex(tap_lock);
    tap_sumsq += s;
    tap_frames += frames;
    SDL_UnlockMutex(tap_lock);
}

static int run_until(GameSession *gs, int want_state, double timeout_sec)
{
    int state = GAME_RUNNING;
    Uint64 t0 = SDL_GetPerformanceCounter();
    while (state == GAME_RUNNING) {
        state = game_tick(gs);
        double elapsed = (double)(SDL_GetPerformanceCounter() - t0) *
                         1000.0 / (double)SDL_GetPerformanceFrequency();
        if (elapsed > timeout_sec * 1000.0) break;
        SDL_Delay(16);
    }
    (void)want_state;
    return state;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart>\n", argv[0]);
        return 2;
    }
    tap_lock = SDL_CreateMutex();

    GameSession *gs = game_create();
    if (!gs) { fprintf(stderr, "game_create failed\n"); return 1; }

    char err[256];
    if (!game_start(gs, argv[1], 1 /* autoplay */, 4 /* margin */,
                    1 /* header: B */, 1.0 /* hispeed */,
                    100 /* volume */, 0 /* offset */, err, sizeof err)) {
        fprintf(stderr, "game_start failed: %s\n", err);
        game_destroy(gs);
        return 1;
    }
    CHECK(game_audio_is_device(gs),
          "audio is device-driven (dummy driver)");

    int state = run_until(gs, GAME_FINISHED, 40.0);
    CHECK(state == GAME_FINISHED, "reached GAME_FINISHED (%d)", state);

    GameResult r;
    game_result(gs, &r);
    CHECK(r.score == 200000, "score is 200000 (%d)", r.score);
    printf("duration=%.0fms\n", r.duration_ms);

    /* 1. 終了直後も BGM ボイスが生きている */
    int voices = mixer_active_voices();
    CHECK(voices >= 1, "voices still active after finish (%d)", voices);

    /* 2. 終了後もミックスが進み音が出続けている */
    sound_mix_tap_set(tap_fn, NULL);
    tap_reset();
    uint64_t clock0 = sound_clock_frames();
    SDL_Delay(1500);
    uint64_t clock1 = sound_clock_frames();
    double rms = tap_rms();
    sound_mix_tap_set(NULL, NULL);
    CHECK(clock1 > clock0, "mixer clock advances after finish (%llu -> %llu)",
          (unsigned long long)clock0, (unsigned long long)clock1);
    CHECK(rms > 0.05, "tail BGM audible after finish (rms=%.4f)", rms);

    /* 3. game_stop_tail で即座に止まる */
    game_stop_tail();
    SDL_Delay(200);
    CHECK(mixer_active_voices() == 0,
          "voices stopped by game_stop_tail (%d)",
          mixer_active_voices());

    /* 4. 中断ではテールが残らない（従来どおり全停止） */
    if (!game_start(gs, argv[1], 1, 4, 1, 1.0, 100, 0,
                    err, sizeof err)) {
        fprintf(stderr, "game_start (2nd) failed: %s\n", err);
        game_destroy(gs);
        return 1;
    }
    /* BGM 発火（6000ms）より前でも後でもよい: 数秒進めてから中断 */
    Uint64 t0 = SDL_GetPerformanceCounter();
    int st = GAME_RUNNING;
    while (st == GAME_RUNNING) {
        st = game_tick(gs);
        double elapsed = (double)(SDL_GetPerformanceCounter() - t0) *
                         1000.0 / (double)SDL_GetPerformanceFrequency();
        if (elapsed > 7500.0) {
            game_request_abort(gs);
        }
        if (elapsed > 20000.0) break;
        SDL_Delay(16);
    }
    CHECK(st == GAME_ABORTED, "reached GAME_ABORTED (%d)", st);
    SDL_Delay(200);
    CHECK(mixer_active_voices() == 0,
          "no tail after abort (voices=%d)", mixer_active_voices());

    game_destroy(gs);
    printf(failures ? "tail_test: %d FAILURES\n" : "tail_test: all ok\n",
           failures);
    return failures ? 1 : 0;
}
