/*
 * sound_test.c - FUEKEY169 サウンド層検証ハーネス（フェーズ1後半の続き）
 *
 * 使い方: sound_test <miyoo_tests_dir> <chart1.bme> [chart2.bms ...]
 *   miyoo_tests_dir: Miyoo版 tests/（s47tone44.ogg / s47tone48.ogg を読む）
 *   chart*: bank_load の対象譜面（実音源は譜面 dir から解決される）
 *
 * 検証範囲（SOUND_PORT_PLAN.md の検証方法 1〜5 に対応）:
 *   1. 手動モードの決定性: beep → pump → stats とタップ波形の一致、
 *      マスタークロック = pump 量
 *   2. QOA / ADPCM 往復: encode → decode_all の誤差（ピーク/RMS）
 *   3. bank_load: 実譜面で loaded/failed/fail_reason 内訳/total_bytes
 *   4. §47 高速路のビット完全性: fastpath ON/OFF でミックス結果が
 *      ビット完全一致すること＋呼び出し粒度（chunk）不変性＋
 *      decode_all 参照との一致（Miyoo版 charttest check_s47_fastpath
 *      の移植。OSS ライター方式 check_s47_writer_modes は出力
 *      バックエンドごと削除したため対象外）
 *   5. マスタークロック暴走ガード: 純粋関数の作動/非作動
 *
 * 終了コード: 0 = 全検証パス、1 = 検証失敗、2 = 使い方/ロード失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#include "bms.h"
#include "sound.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

/* ---- ミックスタップ（Miyoo版 charttest の TapBufSt と同型） ---- */
typedef struct { float *raw, *out; size_t n, cap; } TapBufSt;

static void tap_collect_stereo(void *ud, const float *raw,
                               const float *out, int frames)
{
    TapBufSt *t = (TapBufSt *)ud;
    if (t->n + (size_t)frames > t->cap) {
        size_t nc = t->cap ? t->cap * 2 : (size_t)1 << 16;
        while (nc < t->n + (size_t)frames) nc *= 2;
        t->raw = realloc(t->raw, nc * 2 * sizeof(float));
        t->out = realloc(t->out, nc * 2 * sizeof(float));
        if (!t->raw || !t->out) { fprintf(stderr, "tap: oom\n"); exit(1); }
        t->cap = nc;
    }
    memcpy(t->raw + t->n * 2, raw, sizeof(float) * (size_t)frames * 2);
    memcpy(t->out + t->n * 2, out, sizeof(float) * (size_t)frames * 2);
    t->n += (size_t)frames;
}

static double tap_peak(const float *buf, size_t nframes)
{
    double p = 0.0;
    for (size_t i = 0; i < nframes * 2; i++) {
        double v = fabs((double)buf[i]);
        if (v > p) p = v;
    }
    return p;
}

/* ---- 1. 手動モードの決定性（前段プローブの再現） ---- */
static void check_manual_mixer(void)
{
    printf("-- manual mixer: beep + pump + stats/tap --\n");
    sound_init_manual();
    CHECK(sound_is_manual() == 1, "manual mode");
    mixer_stats_reset();
    TapBufSt tb;
    memset(&tb, 0, sizeof tb);
    sound_mix_tap_set(tap_collect_stereo, &tb);
    mixer_beep(440.0f, 200);
    CHECK(mixer_active_voices() == 1, "beep voice active");
    sound_pump(44100);
    sound_mix_tap_set(NULL, NULL);
    MixerStats st;
    mixer_stats_get(&st);
    printf("  clock=%llu total=%llu peak_in=%.4f peak_out=%.4f over=%llu ceiling=%llu\n",
           (unsigned long long)sound_clock_frames(),
           (unsigned long long)st.total_samples,
           st.peak_in, st.peak_out,
           (unsigned long long)st.over_samples,
           (unsigned long long)st.ceiling_samples);
    CHECK(sound_clock_frames() == 44100, "clock == pumped frames");
    CHECK(st.total_samples == 44100, "stats total == 44100");
    CHECK(tb.n == 44100, "tap frames == 44100 (got %zu)", tb.n);
    double tp = tap_peak(tb.out, tb.n);
    printf("  tap peak_out=%.4f (stats %.4f)\n", tp, st.peak_out);
    CHECK(fabs(tp - st.peak_out) < 1e-6, "tap peak matches stats peak_out");
    CHECK(st.peak_out > 0.30 && st.peak_out < 0.36,
          "peak_out in staging range (0.55 x beep gain)");
    CHECK(st.ceiling_samples == 0, "no hard clipping");
    /* 無音区間を追加で回してもピークは上がらない */
    sound_pump(44100);
    mixer_stats_get(&st);
    CHECK(sound_clock_frames() == 88200, "clock accumulates to 88200");
    CHECK(fabs(st.peak_out - tp) < 1e-6, "silent pump does not raise peak");
    free(tb.raw); free(tb.out);
    mixer_stop_all();
    sound_shutdown();
}

/* ---- 決定的なステレオ素材（Miyoo版 s47_gen_source と同一） ---- */
static void gen_source(int16_t *inter, int n)
{
    uint32_t stl = 0x12345678u, str = 0x9abcdef0u;
    for (int i = 0; i < n; i++) {
        double t = (double)i / 44100.0;
        stl = stl * 1664525u + 1013904223u;
        str = str * 1664525u + 1013904223u;
        double nl = (double)((int)((stl >> 16) & 0x3fff) - 8192) * 0.25;
        double nr = (double)((int)((str >> 16) & 0x3fff) - 8192) * 0.25;
        double l = 14000.0 * sin(2.0 * M_PI * 440.0 * t)
                 + 7000.0 * sin(2.0 * M_PI * 1244.0 * t) + nl;
        double r = 11000.0 * sin(2.0 * M_PI * 330.0 * t)
                 + 6000.0 * sin(2.0 * M_PI * 987.0 * t) + nr;
        inter[(size_t)i * 2] =
            (int16_t)lrint(l < -32768.0 ? -32768.0 :
                           l > 32767.0 ? 32767.0 : l);
        inter[(size_t)i * 2 + 1] =
            (int16_t)lrint(r < -32768.0 ? -32768.0 :
                           r > 32767.0 ? 32767.0 : r);
    }
}

/* ---- 2. QOA / ADPCM 往復誤差 ---- */
static void check_roundtrip(void)
{
    printf("-- qoa/adpcm roundtrip error --\n");
    const int n = 44100;
    int16_t *inter = malloc(sizeof(int16_t) * (size_t)n * 2);
    int16_t *dec = malloc(sizeof(int16_t) * (size_t)n * 2);
    gen_source(inter, n);

    Sample enc;
    memset(&enc, 0, sizeof enc);
    CHECK(sample_qoa_encode(inter, n, &enc) == 1, "qoa encode");
    CHECK(sample_qoa_decode_all(&enc, dec) == 1, "qoa decode_all");
    double peak = 0.0, sq = 0.0;
    for (int i = 0; i < n * 2; i++) {
        double d = fabs((double)dec[i] - (double)inter[i]);
        if (d > peak) peak = d;
        sq += d * d;
    }
    double rms = sqrt(sq / (n * 2));
    printf("  qoa: stored=%zu bytes (%.2f bit/sample) peak_err=%.0f rms_err=%.2f\n",
           enc.data_bytes, (double)enc.data_bytes * 8.0 / n / 2.0, peak, rms);
    CHECK(enc.data_bytes > 0 && enc.data_bytes < (size_t)n * 2,
          "qoa compresses below pcm16 stereo size");
    CHECK(peak < 8192.0, "qoa peak error < 8192 (25%% of full scale)");
    CHECK(rms < 1500.0, "qoa rms error < 1500");
    free(enc.pcm);

    memset(&enc, 0, sizeof enc);
    CHECK(sample_adpcm_encode(inter, n, &enc) == 1, "adpcm encode");
    CHECK(sample_adpcm_decode_all(&enc, dec) == 1, "adpcm decode_all");
    peak = 0.0; sq = 0.0;
    for (int i = 0; i < n * 2; i++) {
        double d = fabs((double)dec[i] - (double)inter[i]);
        if (d > peak) peak = d;
        sq += d * d;
    }
    rms = sqrt(sq / (n * 2));
    printf("  adpcm: peak_err=%.0f rms_err=%.2f\n", peak, rms);
    CHECK(rms < 2500.0, "adpcm rms error < 2500");
    free(enc.pcm);
    free(inter); free(dec);
}

/* ---- 4. §47 高速路ビット完全性（check_s47_fastpath の移植） ---- */
#define S47_N 200000

static void s47_render(const Sample *s, int pump_frames, int chunk,
                       TapBufSt *out)
{
    SoundBank bank;
    memset(&bank, 0, sizeof bank);
    bank.samples[1] = *s;
    bank.loaded[1] = 1;
    sound_init_manual();
    sound_set_master_volume(1.0);
    memset(out, 0, sizeof *out);
    sound_mix_tap_set(tap_collect_stereo, out);
    mixer_play(&bank, 1, 1.0f);
    int left = pump_frames;
    while (left > 0) {
        int nn = left > chunk ? chunk : left;
        sound_pump(nn);
        left -= nn;
    }
    sound_mix_tap_set(NULL, NULL);
    mixer_stop_all();
    sound_shutdown();
}

static long s47_count_diff(const TapBufSt *a, const TapBufSt *b, long *first)
{
    long n = (long)(a->n < b->n ? a->n : b->n);
    long diff = 0;
    *first = -1;
    for (long i = 0; i < n * 2; i++) {
        float x = a->raw[i], y = b->raw[i];
        if (x != y && !(x == 0.0f && y == 0.0f)) {
            if (*first < 0) *first = i / 2;
            diff++;
        }
    }
    return diff;
}

static void s47_one(const char *name, const Sample *s, int pump_frames,
                    const int16_t *ref, double ref_tol)
{
    TapBufSt on, off;
    sound_fastpath_override(1);
    s47_render(s, pump_frames, 2048, &on);
    sound_fastpath_override(0);
    s47_render(s, pump_frames, 2048, &off);
    long first = -1;
    long diff = s47_count_diff(&on, &off, &first);
    printf("  s47 %s: fastpath on/off diff=%ld (first at frame %ld)\n",
           name, diff, first);
    CHECK(diff == 0, "s47: %s output bit-exact with fastpath on/off", name);
    if (ref) {
        long mism = 0;
        double maxd = 0.0;
        long n = (long)on.n;
        if (n > pump_frames) n = pump_frames;
        for (long i = 0; i < n; i++) {
            for (int ch = 0; ch < 2; ch++) {
                double want = ref[(size_t)i * 2 + ch] * (1.0 / 32768.0);
                double got = on.raw[(size_t)i * 2 + ch];
                double d = fabs(got - want);
                if (d > maxd) maxd = d;
                if (d > ref_tol) mism++;
            }
        }
        printf("  s47 %s: vs decode_all mism=%ld maxdiff=%.7f (tol %.7f)\n",
               name, mism, maxd, ref_tol);
        CHECK(mism == 0, "s47: %s voice output matches decode_all", name);
    }
    free(on.raw); free(on.out);
    free(off.raw); free(off.out);
}

static void s47_chunking(const char *name, const Sample *s, int pump_frames)
{
    static const int chunks[3] = { 128, 997, 2048 };
    TapBufSt base;
    sound_fastpath_override(1);
    s47_render(s, pump_frames, 44100, &base);
    for (int k = 0; k < 3; k++) {
        TapBufSt t;
        s47_render(s, pump_frames, chunks[k], &t);
        long first = -1;
        long diff = s47_count_diff(&base, &t, &first);
        printf("  s47 %s: chunk %d vs coarse diff=%ld (first at frame %ld)\n",
               name, chunks[k], diff, first);
        CHECK(diff == 0, "s47: %s render is chunk-size independent (chunk=%d)",
              name, chunks[k]);
        free(t.raw); free(t.out);
    }
    free(base.raw); free(base.out);
}

static int s47_load_ogg(const char *path, int src_frames, int rate,
                        Sample *out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)sz);
    if (!buf || sz <= 0 || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(buf); return 0;
    }
    fclose(f);
    memset(out, 0, sizeof *out);
    out->pcm = (int16_t *)buf;
    out->data_bytes = (size_t)sz;
    out->format = SAMPLE_FMT_OGG_VORBIS;
    out->src_rate = rate;
    out->src_channels = 2;
    out->frames = (int)((int64_t)src_frames * SOUND_RATE / rate);
    return 1;
}

static void check_s47(const char *tests_dir)
{
    printf("-- s47: fastpath bit-exactness (ported from Miyoo charttest) --\n");
    int16_t *inter = malloc(sizeof(int16_t) * S47_N * 2);
    int16_t *mono = malloc(sizeof(int16_t) * S47_N);
    int16_t *ref = malloc(sizeof(int16_t) * S47_N * 2);
    gen_source(inter, S47_N);
    for (int i = 0; i < S47_N; i++) mono[i] = inter[(size_t)i * 2];

    {
        Sample s; memset(&s, 0, sizeof s);
        s.pcm = mono; s.frames = S47_N; s.format = SAMPLE_FMT_PCM16_MONO;
        for (int i = 0; i < S47_N; i++)
            ref[(size_t)i * 2] = ref[(size_t)i * 2 + 1] = mono[i];
        s47_one("PCM16_MONO", &s, S47_N, ref, 1e-9);
        s47_chunking("PCM16_MONO", &s, S47_N);
    }
    {
        Sample s; memset(&s, 0, sizeof s);
        s.pcm = inter; s.frames = S47_N; s.format = SAMPLE_FMT_PCM16_STEREO;
        s47_one("PCM16_STEREO", &s, S47_N, inter, 1e-9);
        s47_chunking("PCM16_STEREO", &s, S47_N);
    }
    {
        Sample enc; memset(&enc, 0, sizeof enc);
        CHECK(sample_qoa_encode(inter, S47_N, &enc) == 1, "s47: qoa encode");
        CHECK(sample_qoa_decode_all(&enc, ref) == 1, "s47: qoa decode_all");
        s47_one("QOA_STEREO", &enc, S47_N, ref, 1e-9);
        s47_chunking("QOA_STEREO", &enc, S47_N);
        free(enc.pcm);
    }
    {
        char path[1200];
        snprintf(path, sizeof path, "%s/s47tone44.ogg", tests_dir);
        Sample s;
        CHECK(s47_load_ogg(path, 200000, 44100, &s) == 1,
              "s47: fixture s47tone44.ogg loaded");
        if (s.pcm) {
            int16_t *oref = malloc(sizeof(int16_t) * (size_t)s.frames * 2);
            CHECK(oref && sample_ogg_decode_all(&s, oref) == 1,
                  "s47: ogg44 decode_all");
            if (oref) s47_one("OGG_44100", &s, s.frames, oref, 2.0 / 32768.0);
            free(oref); free(s.pcm);
        }
    }
    {
        char path[1200];
        snprintf(path, sizeof path, "%s/s47tone48.ogg", tests_dir);
        Sample s;
        CHECK(s47_load_ogg(path, 217800, 48000, &s) == 1,
              "s47: fixture s47tone48.ogg loaded");
        if (s.pcm) {
            int16_t *oref = malloc(sizeof(int16_t) * (size_t)s.frames * 2);
            CHECK(oref && sample_ogg_decode_all(&s, oref) == 1,
                  "s47: ogg48 decode_all");
            if (oref) s47_one("OGG_48000", &s, s.frames, oref, 2.0 / 32768.0);
            free(oref); free(s.pcm);
        }
    }
    sound_fastpath_override(-1);
    free(inter); free(mono); free(ref);
}

/* ---- 5. 暴走ガード純粋関数 ---- */
static void check_clock_guard(void)
{
    printf("-- clock guard (pure functions) --\n");
    SoundClockGuard g;
    memset(&g, 0, sizeof g);
    sound_clock_guard_arm(&g, 0, 0);
    double ratio = 0.0;
    int tripped = sound_clock_guard_check(&g, 44100, 1000, &ratio);
    CHECK(tripped == 0, "guard: normal rate does not trip (ratio %.2f)", ratio);
    memset(&g, 0, sizeof g);
    sound_clock_guard_arm(&g, 0, 0);
    tripped = sound_clock_guard_check(&g, 44100 * 10, 2000, &ratio);
    CHECK(tripped == 1, "guard: 5x runaway trips (ratio %.2f)", ratio);
    tripped = sound_clock_guard_check(&g, 44100 * 20, 3000, &ratio);
    CHECK(tripped == 0, "guard: trip is latched (reported once)");
}

/* ---- 3. bank_load（実譜面） ---- */
static void check_bank(const char *chart_path)
{
    printf("-- bank_load: %s --\n", chart_path);
    char err[256];
    BmsChart *c = bms_load(chart_path, err, sizeof err);
    CHECK(c != NULL, "chart loads (%s)", c ? "ok" : err);
    if (!c) return;
    SoundBank *bank = calloc(1, sizeof(SoundBank));
    char berr[256] = { 0 };
    int ok = bank_load(bank, c, berr, sizeof berr);
    int reasons[5] = { 0 };
    int defs = 0;
    for (int i = 0; i < BMS_MAX_DEFS; i++) {
        if (c->wav_name[i][0]) {
            defs++;
            if (!bank->loaded[i]) reasons[bank->fail_reason[i]]++;
        }
    }
    printf("  streaming=%d defs=%d loaded=%d failed=%d total=%.2f MB\n",
           bank->streaming, defs, bank->loaded_count, bank->failed_count,
           (double)bank->total_bytes / 1048576.0);
    printf("  fail reasons: open=%d format=%d unsupported=%d decode=%d\n",
           reasons[BANK_FAIL_OPEN], reasons[BANK_FAIL_FORMAT],
           reasons[BANK_FAIL_UNSUPPORTED], reasons[BANK_FAIL_DECODE]);
    if (berr[0]) printf("  bank err: %s\n", berr);
    CHECK(ok == 1, "bank_load returns success");
    CHECK(bank->loaded_count > 0, "some sounds loaded");
    CHECK(bank->total_bytes > 0, "total_bytes > 0");
    bank_free(bank);
    free(bank);
    bms_free(c);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <miyoo_tests_dir> <chart> [chart...]\n",
                argv[0]);
        return 2;
    }
    if (SDL_Init(SDL_INIT_AUDIO) != 0)
        fprintf(stderr, "note: SDL_Init(audio) failed: %s (manual mode only)\n",
                SDL_GetError());
    check_manual_mixer();
    check_roundtrip();
    check_clock_guard();
    check_s47(argv[1]);
    for (int i = 2; i < argc; i++) check_bank(argv[i]);
    printf("sound_test: %s (%d failures)\n",
           failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
