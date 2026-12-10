/*
 * movie_test.c - 動画BGA 再生統合の検証。
 *
 * 対象: unkosong の実譜面（#BMP01 = 256x256.mpg、MPEG-1 256x256）。
 *   A. キャッシュ解決: アップスケール済みキャッシュの発見と優先、
 *      開けない場合の原素材フォールバック
 *   B. 再生同期: bga_render 経由で 12 秒分を 33.3ms 刻みで進め、
 *      提示フレーム時刻と要求時刻のずれ、distinct フレーム数、
 *      描画コストを実測する
 *   C. 逆方向シーク（リワインド相当）で提示時刻が戻ること
 *
 * 使い方: movie_test <chart>
 *   FUEKEY169_UPSCALE_CACHE にキャッシュディレクトリを指定する
 *   （Makefile の movietest ターゲットが設定する）。
 *   期待値は素材から導く（曲非依存）: アップスケール済みキャッシュが
 *   実在する場合のみ「キャッシュ使用」を要求し、バックエンドは拡張子
 *   （.mp4→AVFoundation / .mpg→pl_mpeg）、distinct フレーム数の下限は
 *   実測 fps から決める。
 *   プラットフォーム差: macOS では .mp4 が AVFoundation で開ける。
 *   Linux では .mp4 バックエンドが無いため、.mp4 素材は「デコーダ
 *   利用不可」が設計どおりの結果として PASS し、再生節は省略する。
 *   .mpg 素材は Linux でも pl_mpeg で開けて原素材フォールバックを
 *   検証する。
 */
#define _POSIX_C_SOURCE 200809L /* mkdtemp / setenv */
#define _DARWIN_C_SOURCE 1      /* macOS: mkdtemp はこちらでも露出させる */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <SDL.h>

#include "bms.h"
#include "bmson.h"
#include "bga.h"
#include "movie.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static unsigned long surf_hash(const BgaImage *img)
{
    unsigned long h = 5381;
    if (!img->surf) return 0;
    const unsigned char *p = (const unsigned char *)img->surf->pixels;
    long n = (long)img->w * img->h * 4;
    for (long i = 0; i < n; i += 997) h = h * 33 + p[i];
    return h;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart>\n", argv[0]);
        return 2;
    }
    char err[256];
    BmsChart *chart = chart_load(argv[1], err, sizeof err);
    if (!chart) { fprintf(stderr, "chart load failed: %s\n", err); return 1; }

    /* 動画 #BMP を1つ特定する */
    int movie_id = -1;
    char orig[1400] = "";
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (!chart->bmp_defined[id]) continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", chart->dir, chart->bmp_name[id]);
        if (bga_path_is_movie(p)) {
            movie_id = id;
            snprintf(orig, sizeof orig, "%s", p);
            break;
        }
    }
    CHECK(movie_id >= 0, "chart has a movie #BMP (id=%d)", movie_id);
    if (movie_id < 0) return 1;
    printf("movie source: %s\n", orig);
    /* 素材が H.264 系 (.mp4) か MPEG-1 (.mpg) かで期待バックエンドが変わる */
    const char *odot = strrchr(orig, '.');
    int is_mp4 = odot && (strcasecmp(odot, ".mp4") == 0 ||
                          strcasecmp(odot, ".mov") == 0 ||
                          strcasecmp(odot, ".m4v") == 0);
    const char *expect_backend = is_mp4 ? "avfoundation" : "pl_mpeg";
    int no_backend = 0;   /* この環境では素材を開けない（設計どおり） */

    /* ---------- A. キャッシュ解決 ---------- */
    printf("[A] cache resolution\n");
    char found[1400] = "";
    int has_cache = movie_find_upscaled(orig, found, sizeof found);
    const char *env = getenv("FUEKEY169_UPSCALE_CACHE");
    if (env && *env)
        CHECK(has_cache, "upscaled cache found: %s", found);
    {
        char used[1400] = "";
        int up = -1;
        Movie *mv = movie_open_bga(orig, used, sizeof used, &up);
#ifndef __APPLE__
        if (!mv && is_mp4) {
            /* .mp4 バックエンドは macOS (AVFoundation) のみ。Linux で
             * 開けないのは設計どおりなので、ここで PASS として切り上げる */
            CHECK(1, "non-macOS: mp4 decoder unavailable as designed");
            no_backend = 1;
        }
#endif
        if (!no_backend)
            CHECK(mv != NULL, "movie_open_bga opened: %s", used);
        if (mv) {
#ifdef __APPLE__
            if (has_cache)
                CHECK(up == 1, "macOS: upscaled cache used (up=%d)", up);
            else
                CHECK(up == 0, "macOS: original used, no cache (up=%d)", up);
            CHECK(strcmp(movie_backend_name(mv), expect_backend) == 0,
                  "macOS: backend=%s", movie_backend_name(mv));
#else
            CHECK(up == 0, "non-macOS: fell back to original (up=%d)", up);
            CHECK(strcmp(movie_backend_name(mv), "pl_mpeg") == 0,
                  "non-macOS: backend=%s", movie_backend_name(mv));
            CHECK(strcmp(used, orig) == 0, "non-macOS: used original path");
#endif
            printf("  dims=%dx%d fps=%.2f\n", movie_width(mv),
                   movie_height(mv), movie_fps(mv));
            CHECK(movie_width(mv) > 0 && movie_height(mv) > 0,
                  "movie dimensions valid");
            movie_close(mv);
        }
    }
    if (no_backend) {
        printf("movie_test: %s\n", failures ? "FAIL" : "PASS");
        return failures ? 1 : 0;
    }
    /* フォールバック: キャッシュの無い場所では原素材が直接開く */
    {
        /* /tmp は小さな tmpfs のため TMPDIR（ディスク側）を使う */
        const char *tmpbase = getenv("TMPDIR");
        if (!tmpbase || !*tmpbase) tmpbase = "/tmp";
        char tmppath[1200];
        snprintf(tmppath, sizeof tmppath, "%s/f169mvXXXXXX", tmpbase);
        char *td = mkdtemp(tmppath);
        CHECK(td != NULL, "temp dir for fallback test");
        if (td) {
            char dst[1500];
            const char *base = strrchr(orig, '/');
            snprintf(dst, sizeof dst, "%s/%s", td, base ? base + 1 : "movie");
            char cmd[3200];
            snprintf(cmd, sizeof cmd, "cp \"%s\" \"%s\"", orig, dst);
            int rc = system(cmd);
            CHECK(rc == 0, "copied source to temp dir");
            char cwd[1200];
            char *gc = getcwd(cwd, sizeof cwd);
            (void)gc;
            setenv("FUEKEY169_UPSCALE_CACHE", "", 1);
            if (chdir("/tmp") != 0) printf("  (chdir /tmp failed)\n");
            char f2[1400] = "";
            CHECK(!movie_find_upscaled(dst, f2, sizeof f2),
                  "no cache found for isolated copy");
            char used[1400] = "";
            int up = -1;
            Movie *mv = movie_open_bga(dst, used, sizeof used, &up);
            CHECK(mv != NULL && up == 0,
                  "isolated copy opens original directly (up=%d)", up);
            if (mv) {
                CHECK(strcmp(movie_backend_name(mv), expect_backend) == 0,
                      "isolated copy backend=%s", movie_backend_name(mv));
                movie_close(mv);
            }
            if (chdir(cwd) != 0) printf("  (chdir back failed)\n");
            if (env) setenv("FUEKEY169_UPSCALE_CACHE", env, 1);
        }
    }

    /* ---------- B/C. 再生同期（bga_render 経由） ---------- */
    printf("[B] playback sync via bga_render\n");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("movie_test", 0, 0, 320, 240,
                                       SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }

    BgaBank *bank = calloc(1, sizeof(BgaBank));
    bga_bank_load(bank, chart);
    const BgaImage *mimg = &bank->images[movie_id];
    CHECK(mimg->is_movie && mimg->movie != NULL,
          "bank: movie decoder open (backend via log, %dx%d upscaled=%d)",
          mimg->w, mimg->h, mimg->movie_upscaled);
    CHECK(bank->movie_count >= 1, "bank: movie_count=%d", bank->movie_count);

    /* 土台に動画が出る最初のイベント時刻 */
    double since = -1;
    for (int i = 0; i < chart->bga_count; i++) {
        if (chart->bga[i].kind == BMS_BGA_BASE &&
            chart->bga[i].bmp == movie_id) {
            since = chart->bga[i].time_ms;
            break;
        }
    }
    CHECK(since >= 0, "movie is used as base BGA (since=%.0fms)", since);

    const SDL_Rect area = { 0, 0, 1100, 619 };
    double max_lag = 0, sum_ms = 0, max_ms = 0;
    long distinct = 0;
    double last_presented = -1;
    unsigned long hash_early = 0, hash_late = 0;
    const double span = 12000.0, step = 1000.0 / 30.0;
    int steps = 0;
    for (double rel = 0; rel <= span; rel += step) {
        BgaState st;
        bga_state_at(chart, since + rel, -1.0, &st);
        Uint64 t0 = SDL_GetPerformanceCounter();
        bga_render(ren, bank, &st, &area);
        double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                    (double)SDL_GetPerformanceFrequency();
        sum_ms += ms;
        if (ms > max_ms) max_ms = ms;
        steps++;
        double presented = bank->images[movie_id].movie_presented_ms;
        if (presented >= 0) {
            double lag = rel - presented;
            if (lag > max_lag) max_lag = lag;
            if (presented != last_presented) {
                distinct++;
                last_presented = presented;
            }
        }
        if (rel >= 1000 && hash_early == 0)
            hash_early = surf_hash(&bank->images[movie_id]);
        if (rel >= 9000 && hash_late == 0)
            hash_late = surf_hash(&bank->images[movie_id]);
    }
    printf("  steps=%d distinct_frames=%ld max_lag=%.1fms "
           "render_avg=%.2fms render_max=%.2fms\n",
           steps, distinct, max_lag, sum_ms / steps, max_ms);
    /* distinct の下限は素材の実 fps から導く（12秒で fps*12 の8割） */
    double src_fps = mimg->movie ? movie_fps(mimg->movie) : 0.0;
    long distinct_min = src_fps > 0 ? (long)(src_fps * 12.0 * 0.8) : 300;
    CHECK(distinct >= distinct_min,
          "frames advance (distinct=%ld over 12s, min=%ld @fps=%.2f)",
          distinct, distinct_min, src_fps);
    CHECK(max_lag <= 100.0, "sync lag within 100ms (max=%.1f)", max_lag);
    CHECK(hash_early != 0 && hash_late != 0 && hash_early != hash_late,
          "frame content changes over time");
    CHECK(sum_ms / steps < 16.0, "avg bga_render < 16ms (%.2f)",
          sum_ms / steps);
    /* 余白モード4が参照する surf が生きていること */
    {
        int r, g, b, a;
        bga_image_pixel(&bank->images[movie_id],
                        bank->images[movie_id].w / 2,
                        bank->images[movie_id].h / 2, &r, &g, &b, &a);
        CHECK(a == 255, "movie surf readable for ambient (a=%d)", a);
    }

    /* ---------- C. 逆方向シーク ---------- */
    printf("[C] backward seek\n");
    {
        BgaState st;
        bga_state_at(chart, since + 2000.0, -1.0, &st);
        bga_render(ren, bank, &st, &area);
        double presented = bank->images[movie_id].movie_presented_ms;
        printf("  presented after seek back: %.0fms (target 2000ms)\n",
               presented);
        CHECK(presented >= 1900.0 && presented <= 2200.0,
              "presented time rewound (%.0fms)", presented);
    }

    bga_bank_free(bank);
    free(bank);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    bms_free(chart);
    printf("movie_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
