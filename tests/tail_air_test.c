/*
 * tail_air_test.c - BGM テールの実機（macOS）検証ハーネス。
 *
 * 使い方: tail_air_test <chart>
 *
 * 1) 解析: chart_load + bank_load で、終了判定位置（duration +
 *    最終小節）と BGM イベントの鳴り終わり（開始位置＋サンプル長）
 *    の最大値を出し、「本来あと何 ms 鳴るはずか」を算出する。
 * 2) 実走: game API でオートプレイし、GAME_FINISHED の瞬間から
 *    ミックスタップ RMS とアクティブボイス数を 250ms ごとに
 *    記録し、BGM が実際にいつまで鳴り続けたかを測る。
 * 3) 最後に game_stop_tail() を呼び、ボイスが止まることを確認
 *    する（自然に鳴り終わっていた場合は無害なことも含む）。
 *
 * 実オーディオデバイスで駆動する前提（手動モードではテールは
 * 作られない）。SSH セッションから実行する。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "game.h"
#include "sound.h"
#include "bms.h"
#include "bmson.h" /* chart_load */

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

static double tap_take_rms(void)
{
    SDL_LockMutex(tap_lock);
    double s = tap_sumsq;
    long f = tap_frames;
    tap_sumsq = 0.0;
    tap_frames = 0;
    SDL_UnlockMutex(tap_lock);
    if (f <= 0) return 0.0;
    return sqrt(s / (double)f / 2.0);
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

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart>\n", argv[0]);
        return 2;
    }
    tap_lock = SDL_CreateMutex();

    /* ---- 解析 ---- */
    char lerr[256];
    BmsChart *chart = chart_load(argv[1], lerr, sizeof lerr);
    if (!chart) {
        fprintf(stderr, "chart_load failed: %s\n", lerr);
        return 1;
    }
    SoundBank *bank = calloc(1, sizeof(SoundBank));
    if (!bank_load(bank, chart, lerr, sizeof lerr)) {
        fprintf(stderr, "bank_load failed: %s\n", lerr);
        return 1;
    }
    double last_measure_ms = chart->duration_ms;
    if (chart->measure_count > 0)
        last_measure_ms = chart->duration_ms -
                          chart->measure_start_ms[chart->measure_count - 1];
    double finish_pos = chart->duration_ms + last_measure_ms;
    double bgm_end_max = 0.0;
    double last_bgm_time = -1.0;
    int last_bgm_wav = -1;
    for (int i = 0; i < chart->bgm_count; i++) {
        const BmsBgmEvent *e = &chart->bgm[i];
        double len_ms = 0.0;
        if (e->wav >= 0 && bank->loaded[e->wav])
            len_ms = (double)bank->samples[e->wav].frames * 1000.0 /
                     44100.0;
        double end = e->time_ms + len_ms;
        if (end > bgm_end_max) bgm_end_max = end;
        if (e->time_ms >= last_bgm_time) {
            last_bgm_time = e->time_ms;
            last_bgm_wav = e->wav;
        }
    }
    printf("analysis: duration=%.0fms last_measure=%.0fms "
           "finish_pos=%.0fms bgm_events=%d bank loaded=%d failed=%d "
           "streaming=%d\n",
           chart->duration_ms, last_measure_ms, finish_pos,
           chart->bgm_count, bank->loaded_count, bank->failed_count,
           bank->streaming);
    printf("analysis: last_bgm time=%.0fms wav=%d name=%s "
           "bgm_end_max=%.0fms expected_tail=%.0fms\n",
           last_bgm_time, last_bgm_wav,
           last_bgm_wav >= 0 ? chart->wav_name[last_bgm_wav] : "-",
           bgm_end_max, bgm_end_max - finish_pos);
    bank_free(bank);
    free(bank);
    bms_free(chart);

    /* ---- 実走 ---- */
    GameSession *gs = game_create();
    if (!gs) { fprintf(stderr, "game_create failed\n"); return 1; }
    char err[256];
    if (!game_start(gs, argv[1], 1 /* autoplay */, 4, 1, 1.0, 100, 0,
                    err, sizeof err)) {
        fprintf(stderr, "game_start failed: %s\n", err);
        game_destroy(gs);
        return 1;
    }
    printf("audio_device=%d\n", game_audio_is_device(gs));
    if (!game_audio_is_device(gs)) {
        printf("RESULT: manual mode - tail not applicable\n");
        game_destroy(gs);
        return 1;
    }

    int state = GAME_RUNNING;
    Uint64 t0 = SDL_GetPerformanceCounter();
    while (state == GAME_RUNNING) {
        state = game_tick(gs);
        double elapsed = (double)(SDL_GetPerformanceCounter() - t0) *
                         1000.0 / (double)SDL_GetPerformanceFrequency();
        if (elapsed > 600000.0) {
            printf("RESULT: timeout waiting for finish\n");
            game_destroy(gs);
            return 1;
        }
        SDL_Delay(16);
    }
    double finish_wall = (double)(SDL_GetPerformanceCounter() - t0) *
                         1000.0 / (double)SDL_GetPerformanceFrequency();
    printf("finished: state=%d wall=%.0fms voices_at_finish=%d\n",
           state, finish_wall, mixer_active_voices());
    if (state != GAME_FINISHED) {
        game_destroy(gs);
        return 1;
    }

    /* 終了後の観測: 250ms ごとに RMS とボイス数を見る。
     * ボイスが 0 になり RMS も静かになったら、その時点を
     * 「鳴り終わり」とする。最大 30 秒で打ち切る */
    sound_mix_tap_set(tap_fn, NULL);
    tap_reset();
    double last_audible = 0.0;
    double silent_since = -1.0;
    double end_wall = finish_wall;
    for (int i = 0; i < 120; i++) {
        SDL_Delay(250);
        double now = (double)(SDL_GetPerformanceCounter() - t0) *
                     1000.0 / (double)SDL_GetPerformanceFrequency();
        double rms = tap_take_rms();
        int voices = mixer_active_voices();
        printf("tail: +%.0fms voices=%d rms=%.4f\n",
               now - finish_wall, voices, rms);
        if (rms > 0.01) last_audible = now - finish_wall;
        if (voices == 0 && rms <= 0.01) {
            if (silent_since < 0) silent_since = now - finish_wall;
            if (now - finish_wall - silent_since >= 500.0) {
                end_wall = now;
                break;
            }
        } else {
            silent_since = -1.0;
        }
        end_wall = now;
    }
    sound_mix_tap_set(NULL, NULL);
    printf("measured: last_audible=+%.0fms after finish "
           "(observed until +%.0fms)\n",
           last_audible, end_wall - finish_wall);

    /* game_stop_tail の確認（鳴り終わり後でも無害なこと） */
    game_stop_tail();
    SDL_Delay(300);
    printf("after stop_tail: voices=%d\n", mixer_active_voices());

    game_destroy(gs);
    printf("tail_air_test: done\n");
    return 0;
}
