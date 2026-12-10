/*
 * slice_test.c - bmson スライス再生の検証（2026-12-07）
 *
 * 本人指示「キー音は他の BMS プレイヤーの仕様に則って修正」の検証:
 *   - 叩いたノートのスライス区間だけが鳴る
 *   - ミスしたノートの区間は無音（前のスライスが境界で打ち切られる）
 *   - オートプレイでは全区間が鳴る（従来どおり綺麗に再生できる）
 *
 * フィクスチャ（tests/fixtures/bmson_slice/）: 1チャンネルのステム
 * （2秒ごとに周波数の違うサイン波×3区間）に対し、区間頭にノートが
 * 3つ（y=0/960/1920 = 0/2000/4000ms、BPM120・resolution240）。
 * 手動シナリオでは 1つ目と3つ目だけを定刻に叩き、2つ目を見逃す。
 * ミックスタップの RMS を区間ごとに測って判定する。
 *
 * 使い方: slice_test <chart.bmson>
 * 終了コード: 0 = 全検証パス、1 = 失敗、2 = 使い方/ロード失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "bms.h"
#include "bmson.h"
#include "sound.h"
#include "judge.h"
#include "player.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

typedef struct { float *out; size_t n, cap; } Tap;

static void tap_collect(void *ud, const float *raw, const float *out,
                        int frames)
{
    (void)raw;
    Tap *t = (Tap *)ud;
    if (t->n + (size_t)frames > t->cap) {
        size_t nc = t->cap ? t->cap * 2 : (size_t)1 << 16;
        while (nc < t->n + (size_t)frames) nc *= 2;
        t->out = realloc(t->out, nc * 2 * sizeof(float));
        if (!t->out) { fprintf(stderr, "tap: oom\n"); exit(1); }
        t->cap = nc;
    }
    memcpy(t->out + t->n * 2, out, sizeof(float) * (size_t)frames * 2);
    t->n += (size_t)frames;
}

/* tap の [t0_ms, t1_ms) 区間の RMS（マスター段を通した後の out） */
static double tap_rms(const Tap *t, double t0_ms, double t1_ms)
{
    size_t f0 = (size_t)(t0_ms * SOUND_RATE / 1000.0);
    size_t f1 = (size_t)(t1_ms * SOUND_RATE / 1000.0);
    if (f1 > t->n) f1 = t->n;
    if (f0 >= f1) return 0.0;
    double sq = 0.0;
    for (size_t i = f0; i < f1; i++) {
        double l = t->out[i * 2], r = t->out[i * 2 + 1];
        sq += l * l + r * r;
    }
    return sqrt(sq / (double)((f1 - f0) * 2));
}

/* 1シナリオ走らせる。autoplay=1 は Player の自動発音、0 は手動で
 * hit_note 番号のノートだけ定刻に叩く（hit_mask ビット）。tap に
 * 「譜面位置 0 = tap の lead_in 分オフセット」を吸収して返すため、
 * 呼び出し側は pos 換算で tap_rms に lead_in を足すこと */
static void run_scenario(BmsChart *c, SoundBank *bank, int autoplay,
                         unsigned hit_mask, Tap *tap)
{
    Player pl;
    Judge jg;
    player_init(&pl, c, bank);
    pl.autoplay_notes = autoplay ? 1 : 0;
    judge_init(&jg, c);
    sound_init_manual();
    mixer_stats_reset();
    sound_mix_tap_set(tap_collect, tap);
    player_start(&pl, sound_clock_frames());

    int pressed[64] = { 0 };
    /* 曲終端 + 1秒まで 1/60 秒刻みで駆動する */
    double end_ms = c->duration_ms + 1000.0;
    for (;;) {
        sound_pump(SOUND_RATE / 60);
        uint64_t clock = sound_clock_frames();
        double pos = player_pos_ms(&pl, clock);
        player_update(&pl, clock);
        judge_update(&jg, pos);
        if (!autoplay) {
            for (int i = 0; i < c->note_count && i < 64; i++) {
                if (pressed[i] || !(hit_mask & (1u << i))) continue;
                if (pos >= c->notes[i].time_ms) {
                    JudgeEvent ev;
                    judge_press(&jg, c->notes[i].lane,
                                c->notes[i].time_ms, &ev);
                    float gain = (float)(c->volwav > 0 ? c->volwav : 100)
                                 / 100.0f;
                    if (ev.wav >= 0)
                        mixer_play_slice(bank, ev.wav, gain,
                                         ev.wav_offset_ms, ev.wav_cont,
                                         ev.wav_end_ms);
                    pressed[i] = 1;
                }
            }
        }
        if (pos > end_ms) break;
    }
    sound_mix_tap_set(NULL, NULL);
    mixer_stop_all();
    sound_shutdown();
    judge_free(&jg);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: slice_test <chart.bmson>\n");
        return 2;
    }
    char err[256];
    BmsChart *c = chart_load(argv[1], err, sizeof err);
    if (!c) { fprintf(stderr, "chart_load: %s\n", err); return 2; }

    printf("-- parse: slice boundaries --\n");
    CHECK(c->note_count == 3, "note_count == 3 (got %d)", c->note_count);
    if (c->note_count == 3) {
        CHECK(fabs(c->notes[0].wav_offset_ms - 0.0) < 1.0 &&
              fabs(c->notes[0].wav_end_ms - 2000.0) < 1.0,
              "note0 slice [0,2000) (got [%.0f,%.0f))",
              c->notes[0].wav_offset_ms, c->notes[0].wav_end_ms);
        CHECK(fabs(c->notes[1].wav_offset_ms - 2000.0) < 1.0 &&
              fabs(c->notes[1].wav_end_ms - 4000.0) < 1.0,
              "note1 slice [2000,4000) (got [%.0f,%.0f))",
              c->notes[1].wav_offset_ms, c->notes[1].wav_end_ms);
        CHECK(fabs(c->notes[2].wav_offset_ms - 4000.0) < 1.0 &&
              c->notes[2].wav_end_ms == 0.0,
              "note2 slice [4000,end) (got [%.0f,%.0f))",
              c->notes[2].wav_offset_ms, c->notes[2].wav_end_ms);
    }

    SoundBank *bank = calloc(1, sizeof(SoundBank));
    if (!bank_load(bank, c, err, sizeof err)) {
        fprintf(stderr, "bank_load: %s\n", err);
        return 2;
    }

    /* tap の時刻軸は player_start からの実時間。譜面位置 pos は
     * lead_in (1000ms) 分遅れるので、区間 RMS は pos + lead_in で読む */
    const double LEAD = 1000.0;

    printf("-- manual: hit notes 0 and 2, miss note 1 --\n");
    {
        Tap tap; memset(&tap, 0, sizeof tap);
        run_scenario(c, bank, 0, (1u << 0) | (1u << 2), &tap);
        double r0 = tap_rms(&tap, LEAD + 200, LEAD + 1800);
        double r1 = tap_rms(&tap, LEAD + 2200, LEAD + 3800);
        double r2 = tap_rms(&tap, LEAD + 4200, LEAD + 5800);
        printf("  rms: seg0=%.4f seg1(missed)=%.4f seg2=%.4f\n", r0, r1, r2);
        CHECK(r0 > 0.05, "hit segment 0 sounds");
        CHECK(r1 < 0.005, "missed segment 1 is silent");
        CHECK(r2 > 0.05, "hit segment 2 sounds");
        free(tap.out);
    }

    printf("-- autoplay: all segments sound --\n");
    {
        Tap tap; memset(&tap, 0, sizeof tap);
        run_scenario(c, bank, 1, 0, &tap);
        double r0 = tap_rms(&tap, LEAD + 200, LEAD + 1800);
        double r1 = tap_rms(&tap, LEAD + 2200, LEAD + 3800);
        double r2 = tap_rms(&tap, LEAD + 4200, LEAD + 5800);
        printf("  rms: seg0=%.4f seg1=%.4f seg2=%.4f\n", r0, r1, r2);
        CHECK(r0 > 0.05, "autoplay segment 0 sounds");
        CHECK(r1 > 0.05, "autoplay segment 1 sounds");
        CHECK(r2 > 0.05, "autoplay segment 2 sounds");
        free(tap.out);
    }

    bank_free(bank);
    free(bank);
    bms_free(c);
    printf("%s\n", failures ? "SLICE TEST: FAIL" : "SLICE TEST: PASS");
    return failures ? 1 : 0;
}
