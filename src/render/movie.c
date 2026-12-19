/*
 * movie.c - 動画BGA デコーダの実装。方式選定の根拠は movie.h 参照。
 *
 * バックエンド:
 *   - pl_mpeg（MPEG-1）: 全プラットフォーム
 *   - AVFoundation（H.264 等）: __APPLE__ のみ（movie_avf.m）。
 *     非 Apple では .mp4 のオープンが失敗し、movie_open_bga が
 *     原素材へフォールバックする
 */

#define _POSIX_C_SOURCE 200809L /* strdup */
#include "movie.h"
#include "devhooks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <pthread.h>

#include "third_party/pl_mpeg.h"

#ifdef __APPLE__
#include "movie_avf.h"
#endif

typedef enum { MV_PLM, MV_AVF } MvBackend;

struct Movie {
    MvBackend backend;
    int w, h;
    double fps;
    int upscaled;
    char *path;               /* 開いたファイル（pl_mpeg の作り直し用） */
    /* pl_mpeg */
    plm_t *plm;
    plm_frame_t *pending;     /* デコード済み・未提示の次フレーム */
    int eof;
    /* AVFoundation */
#ifdef __APPLE__
    MovieAvf *avf;
#endif
    /* 共通の提示状態 */
    double presented_ms;      /* 最後に提示したフレームの時刻 */
    long frames_presented;
};

/* ------------------------------------------------------------------ */
/* 拡張子判定                                                          */
/* ------------------------------------------------------------------ */

static const char *path_ext(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot ? dot : "";
}

static int is_mpeg1_ext(const char *path)
{
    const char *e = path_ext(path);
    return strcasecmp(e, ".mpg") == 0 || strcasecmp(e, ".mpeg") == 0 ||
           strcasecmp(e, ".m1v") == 0 || strcasecmp(e, ".m2v") == 0;
}

static int is_avf_ext(const char *path)
{
    const char *e = path_ext(path);
    return strcasecmp(e, ".mp4") == 0 || strcasecmp(e, ".m4v") == 0 ||
           strcasecmp(e, ".mov") == 0;
}

/* ------------------------------------------------------------------ */
/* pl_mpeg バックエンド                                                */
/* ------------------------------------------------------------------ */

static Movie *movie_open_plm(const char *path)
{
    plm_t *plm = plm_create_with_filename(path);
    if (!plm) return NULL;
    if (plm_get_width(plm) < 1 || plm_get_height(plm) < 1) {
        plm_destroy(plm);
        return NULL;
    }
    plm_set_audio_enabled(plm, 0);
    plm_set_video_enabled(plm, 1);
    plm_set_loop(plm, 0);
    Movie *mv = calloc(1, sizeof(Movie));
    if (!mv) { plm_destroy(plm); return NULL; }
    mv->backend = MV_PLM;
    mv->plm = plm;
    mv->path = strdup(path);
    mv->w = plm_get_width(plm);
    mv->h = plm_get_height(plm);
    mv->fps = plm_get_framerate(plm);
    mv->presented_ms = -1.0;
    return mv;
}

/* 逆方向シーク: plm_seek はバッファ状態に依存して効かないことが
 * あるため、ハンドルを作り直して先頭からデコードし直す方式にする
 * （ファイルオープンは安く、挙動が決定的）。目標時刻までの
 * フレームは通常の順方向ループが落として追いつく */
static int plm_rewind_to(Movie *mv, double t_sec)
{
    (void)t_sec;
    plm_t *plm = plm_create_with_filename(mv->path);
    if (!plm) return 0;
    plm_destroy(mv->plm);
    mv->plm = plm;
    plm_set_audio_enabled(plm, 0);
    plm_set_video_enabled(plm, 1);
    plm_set_loop(plm, 0);
    mv->pending = NULL;
    mv->eof = 0;
    mv->presented_ms = -1.0;
    return 1;
}

static int plm_frame_at(Movie *mv, double t_ms, SDL_Surface *target)
{
    double t = t_ms / 1000.0;
    if (t < 0) t = 0;
    if (mv->presented_ms >= 0 && t * 1000.0 < mv->presented_ms - 1.0) {
        /* 逆方向（リワインド）: 作り直して提示状態をリセット */
        if (!plm_rewind_to(mv, t)) return -1;
    }
    int updated = 0;
    for (;;) {
        if (!mv->pending) {
            if (mv->eof) break;
            mv->pending = plm_decode_video(mv->plm);
            if (!mv->pending) { mv->eof = 1; break; }
        }
        if (mv->pending->time <= t + 1e-9) {
            plm_frame_to_rgba(mv->pending, (uint8_t *)target->pixels,
                              target->pitch);
            mv->presented_ms = mv->pending->time * 1000.0;
            mv->frames_presented++;
            mv->pending = NULL;
            updated = 1;
            /* 同じ t 以下に次のフレームもあるなら落として追いつく */
            continue;
        }
        break;
    }
    if (updated) return 1;
    return mv->presented_ms >= 0 ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* オープン                                                            */
/* ------------------------------------------------------------------ */

Movie *movie_open_file(const char *path)
{
    if (!path) return NULL;
    if (is_mpeg1_ext(path)) return movie_open_plm(path);
    if (is_avf_ext(path)) {
#ifdef __APPLE__
        int w = 0, h = 0;
        double fps = 0;
        MovieAvf *avf = movie_avf_open(path, &w, &h, &fps);
        if (!avf) return NULL;
        Movie *mv = calloc(1, sizeof(Movie));
        if (!mv) { movie_avf_close(avf); return NULL; }
        mv->backend = MV_AVF;
        mv->avf = avf;
        mv->w = w;
        mv->h = h;
        mv->fps = fps;
        mv->presented_ms = -1.0;
        return mv;
#else
        return NULL; /* このプラットフォームでは .mp4 バックエンドなし */
#endif
    }
    /* 未知の拡張子は pl_mpeg に一縷の望みを託す（MPEG-PS なら開ける） */
    return movie_open_plm(path);
}

void movie_close(Movie *mv)
{
    if (!mv) return;
    free(mv->path);
    if (mv->plm) plm_destroy(mv->plm);
#ifdef __APPLE__
    if (mv->avf) movie_avf_close(mv->avf);
#endif
    free(mv);
}

int movie_width(const Movie *mv)  { return mv ? mv->w : 0; }
int movie_height(const Movie *mv) { return mv ? mv->h : 0; }
double movie_fps(const Movie *mv) { return mv ? mv->fps : 0.0; }
int movie_upscaled(const Movie *mv) { return mv ? mv->upscaled : 0; }

const char *movie_backend_name(const Movie *mv)
{
    if (!mv) return "(none)";
    return mv->backend == MV_PLM ? "pl_mpeg" : "avfoundation";
}

double movie_presented_ms(const Movie *mv)
{
    return mv ? mv->presented_ms : -1.0;
}

long movie_frames_presented(const Movie *mv)
{
    return mv ? mv->frames_presented : 0;
}

int movie_frame_at(Movie *mv, double t_ms, SDL_Surface *target)
{
    if (!mv || !target) return -1;
    if (target->w != mv->w || target->h != mv->h) return -1;
    if (mv->backend == MV_PLM) return plm_frame_at(mv, t_ms, target);
#ifdef __APPLE__
    if (mv->backend == MV_AVF) {
        int r = movie_avf_frame_at(mv->avf, t_ms, target->pixels,
                                   target->pitch);
        if (r == 1) {
            mv->presented_ms = movie_avf_presented_ms(mv->avf);
            mv->frames_presented++;
        }
        return r;
    }
#endif
    return -1;
}

/* ------------------------------------------------------------------ */
/* アップスケール済みキャッシュの解決                                  */
/* ------------------------------------------------------------------ */

/* アプリ側（Swift）がブリッジ API 経由で知らせるキャッシュ置き場所。
 * 従来は環境変数 FUEKEY169_UPSCALE_CACHE で受け渡していたが、開発用
 * 環境変数フックの配布ビルド無効化に伴い API 化した。設定はプレイ
 * 開始前（loadConfig）に行われ、探索はロード／プリロードの
 * スレッドからも呼ばれるため mutex で直列化する */
static char g_upscale_cache_dir[1600];
static pthread_mutex_t g_upscale_cache_mu = PTHREAD_MUTEX_INITIALIZER;

void movie_set_upscale_cache_dir(const char *dir)
{
    pthread_mutex_lock(&g_upscale_cache_mu);
    if (dir && *dir)
        snprintf(g_upscale_cache_dir, sizeof g_upscale_cache_dir,
                 "%s", dir);
    else
        g_upscale_cache_dir[0] = '\0';
    pthread_mutex_unlock(&g_upscale_cache_mu);
}

/* dir 内で "{stem}__*{ext}" に一致する最初のエントリを探す */
static int find_in_dir(const char *dir, const char *stem, const char *ext,
                       char *out, size_t out_size)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    size_t stem_len = strlen(stem);
    size_t ext_len = strlen(ext);
    struct dirent *ent;
    int found = 0;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        size_t nl = strlen(name);
        if (nl < stem_len + 2 + ext_len) continue;
        if (strncmp(name, stem, stem_len) != 0) continue;
        if (name[stem_len] != '_' || name[stem_len + 1] != '_') continue;
        if (strcasecmp(name + nl - ext_len, ext) != 0) continue;
        snprintf(out, out_size, "%s/%s", dir, name);
        found = 1;
        break;
    }
    closedir(d);
    return found;
}

/* キャッシュ探索の本体（拡張子で動画 .mp4 / 静止画 .png を切り替える）。
 * 探索順は movie.h の記載どおり */
static int upscale_cache_find_ext(const char *orig_path, const char *ext,
                                  char *out, size_t out_size)
{
    if (!orig_path || !out || out_size == 0) return 0;
    /* stem = 拡張子を除いたベース名 */
    const char *base = strrchr(orig_path, '/');
    base = base ? base + 1 : orig_path;
    char stem[512];
    snprintf(stem, sizeof stem, "%s", base);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = '\0';

    char dir[1600];
    /* 1. アプリ側が API で知らせた置き場所（探索順の最優先） */
    pthread_mutex_lock(&g_upscale_cache_mu);
    snprintf(dir, sizeof dir, "%s", g_upscale_cache_dir);
    pthread_mutex_unlock(&g_upscale_cache_mu);
    if (dir[0]) {
        if (find_in_dir(dir, stem, ext, out, out_size)) return 1;
    }
    /* 2. 開発用環境変数（開発ビルドのみ。テストが使う） */
    const char *env = FUEKEY_DEV_GETENV("FUEKEY169_UPSCALE_CACHE");
    if (env && *env) {
        if (find_in_dir(env, stem, ext, out, out_size)) return 1;
    }
    /* <原素材dir>/cache/upscale と <原素材dir>/../cache/upscale */
    char odir[1000];
    snprintf(odir, sizeof odir, "%s", orig_path);
    char *slash = strrchr(odir, '/');
    if (slash) *slash = '\0'; else snprintf(odir, sizeof odir, ".");
    snprintf(dir, sizeof dir, "%s/cache/upscale", odir);
    if (find_in_dir(dir, stem, ext, out, out_size)) return 1;
    snprintf(dir, sizeof dir, "%s/../cache/upscale", odir);
    if (find_in_dir(dir, stem, ext, out, out_size)) return 1;
    /* カレントディレクトリの cache/upscale */
    if (find_in_dir("cache/upscale", stem, ext, out, out_size)) return 1;
    return 0;
}

int movie_find_upscaled(const char *orig_path, char *out, size_t out_size)
{
    return upscale_cache_find_ext(orig_path, ".mp4", out, out_size);
}

int bga_image_find_upscaled(const char *orig_path, char *out, size_t out_size)
{
    /* 静止画の変換済みキャッシュは常に PNG（変換側の規則:
     * CoreUpscale / upscale_convert.py の image 出力） */
    return upscale_cache_find_ext(orig_path, ".png", out, out_size);
}

Movie *movie_open_bga(const char *orig_path, char *used_path,
                      size_t used_size, int *out_upscaled)
{
    if (out_upscaled) *out_upscaled = 0;
    if (!orig_path) return NULL;
    char cached[1400];
    if (movie_find_upscaled(orig_path, cached, sizeof cached)) {
        Movie *mv = movie_open_file(cached);
        if (mv) {
            mv->upscaled = 1;
            if (out_upscaled) *out_upscaled = 1;
            if (used_path && used_size)
                snprintf(used_path, used_size, "%s", cached);
            return mv;
        }
        SDL_Log("movie: upscaled cache open failed, falling back: %s",
                cached);
    }
    Movie *mv = movie_open_file(orig_path);
    if (mv && used_path && used_size)
        snprintf(used_path, used_size, "%s", orig_path);
    return mv;
}
