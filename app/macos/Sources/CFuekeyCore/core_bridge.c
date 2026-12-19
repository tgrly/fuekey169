/*
 * core_bridge.c - SwiftUI シェル向け C ブリッジの実装
 *
 * コア本体（src/core, src/library, src/render, src/platform）は
 * プロジェクト共通の正本なので、コピーせずビルド時に生成コピー
 * （build_app.sh が Sources/CFuekeyCore/src_gen/ と headers_gen/ を
 * 作る）して別々の翻訳単位としてリンクする。本ファイルは正本の
 * ヘッダだけを見て、Swift 向けの薄い API を実装する。
 */
#define _DEFAULT_SOURCE /* strdup (POSIX) を -std=c99 でも宣言させる */
#include "core_bridge.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <math.h>
#include <pthread.h>

#include "bms.h"
#include "bmson.h"
#include "judge.h"
#include "sjis.h"
#include "library.h"
#include "config.h"
#include "i18n.h"
#include "favorites.h"
#include "playlist.h"
#include "score.h"
#include "game.h"
#include "bga.h"
#include "sound.h"
#include "movie.h"
#include "pathutil.h"

#include <time.h>

const char *fuekey169_core_version(void)
{
    return "FUEKEY169 core 0.3.0 (phase2 play)";
}

int fuekey169_core_lane_count(void)
{
    return BMS_LANE_COUNT;
}

int fuekey169_core_lane_count_max(void)
{
    return BMS_LANE_COUNT_MAX;
}

/* ------------------------------------------------------------------ */
/* ライブラリ                                                          */
/* ------------------------------------------------------------------ */

static Library        g_lib;
static int            g_lib_loaded = 0;
static FuekeySongInfo *g_infos = NULL;
static char          **g_thumbs = NULL;   /* エントリごとの strdup */
static FuekeyGroupInfo *g_groups = NULL;

static int name_is_movie(const char *name)
{
    static const char *exts[] = {
        ".mpg", ".mpeg", ".m1v", ".m2v", ".mp4",
        ".avi", ".wmv", ".mov", ".webm", NULL
    };
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    for (int i = 0; exts[i]; i++)
        if (strcasecmp(dot, exts[i]) == 0) return 1;
    return 0;
}

static int file_exists(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fclose(fp);
    return 1;
}

/* サムネイル候補を探す。SDL版 library_prototype と同じ流儀:
 * 土台 BGA（静止画のみ）の候補列の約40%位置から探し、前後へ
 * フォールバックする。実在するファイルのパスを strdup で返す */
static char *find_thumbnail(const char *chart_path)
{
    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) return NULL;

    int cand[64], nc = 0;
    for (int i = 0; i < c->bga_count && nc < 64; i++) {
        if (c->bga[i].kind != BMS_BGA_BASE) continue;
        const char *name = c->bmp_name[c->bga[i].bmp];
        if (!name || !name[0] || name_is_movie(name)) continue;
        cand[nc++] = i;
    }

    char *result = NULL;
    int start = nc > 0 ? (int)(nc * 0.4) : 0;
    for (int k = 0; k < nc && !result; k++) {
        int idx = k == 0 ? start
                : (k % 2 == 1 ? start + (k + 1) / 2 : start - k / 2);
        if (idx < 0 || idx >= nc) continue;
        const char *name = c->bmp_name[c->bga[cand[idx]].bmp];
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        if (file_exists(path)) result = strdup(path);
    }
    /* 土台 BGA が無ければ #STAGEFILE を代替にする */
    if (!result && c->stagefile[0]) {
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, c->stagefile);
        if (file_exists(path)) result = strdup(path);
    }
    bms_free(c);
    return result;
}

/* ライブラリのディスクキャッシュ置き場所（アプリの cacheDir）。
 * load の前に呼ばれていれば、library 層がメタデータをキャッシュ
 * して再走査時の全件パースを省略する */
void fuekey169_library_set_cache_dir(const char *dir)
{
    if (!dir || !dir[0]) {
        library_set_cache_file(NULL);
        return;
    }
    char p[1400];
    snprintf(p, sizeof p, "%s/library_cache.tsv", dir);
    library_set_cache_file(p);
}

int fuekey169_library_load(const char *root)
{
    fuekey169_library_release();
    if (!root || !library_scan(&g_lib, root)) return -1;
    library_enrich(&g_lib);

    int n = g_lib.count;
    g_infos  = calloc((size_t)(n > 0 ? n : 1), sizeof(FuekeySongInfo));
    g_thumbs = calloc((size_t)(n > 0 ? n : 1), sizeof(char *));
    if (!g_infos || !g_thumbs) return -1;
    for (int i = 0; i < n; i++) {
        const SongEntry *e = &g_lib.entries[i];
        FuekeySongInfo *s = &g_infos[i];
        s->path         = e->path;
        s->title        = e->title;
        s->artist       = e->artist;
        s->genre        = e->genre;
        s->playlevel    = e->playlevel;
        s->difficulty   = e->difficulty;
        s->chart_name   = e->chart_name;
        s->bpm          = e->bpm;
        s->parsed       = e->parsed;
        s->key_mode     = e->key_mode;
        s->total_notes  = e->total_notes;
        s->duration_ms  = e->duration_ms;
        /* enrich がパース時に計算済みの候補を使う（全件の
         * 再パース＝実測約8.6秒を避ける）。enrich 済み（parsed）
         * で候補が空なら「候補なし」が確定しているので再探索
         * しない。パースできなかった曲だけ従来探索に落とす */
        g_thumbs[i]     = e->thumb_path[0] ? strdup(e->thumb_path)
                        : e->parsed ? NULL
                        : find_thumbnail(e->path);
        s->thumbnail_path = g_thumbs[i];
        s->folder       = e->folder;
        s->has_base_bga = e->has_base_bga;
    }

    int ng = g_lib.group_count;
    g_groups = calloc((size_t)(ng > 0 ? ng : 1), sizeof(FuekeyGroupInfo));
    if (!g_groups) return -1;
    for (int i = 0; i < ng; i++) {
        const LibGroup *g = &g_lib.groups[i];
        FuekeyGroupInfo *d = &g_groups[i];
        d->rel             = g->rel;
        d->name            = g->name;
        d->depth           = g->depth;
        d->chart_count     = g->chart_count;
        d->total_charts    = g->total_charts;
        d->subfolder_count = g->subfolder_count;
    }
    g_lib_loaded = 1;
    return n;
}

int fuekey169_library_group_count(void)
{
    return g_lib_loaded ? g_lib.group_count : 0;
}

const FuekeyGroupInfo *fuekey169_library_group_at(int idx)
{
    if (!g_lib_loaded || idx < 0 || idx >= g_lib.group_count) return NULL;
    return &g_groups[idx];
}

int fuekey169_library_count(void)
{
    return g_lib_loaded ? g_lib.count : 0;
}

const FuekeySongInfo *fuekey169_library_at(int idx)
{
    if (!g_lib_loaded || idx < 0 || idx >= g_lib.count) return NULL;
    return &g_infos[idx];
}

void fuekey169_library_release(void)
{
    if (g_thumbs) {
        for (int i = 0; i < g_lib.count; i++) free(g_thumbs[i]);
        free(g_thumbs);
        g_thumbs = NULL;
    }
    free(g_infos);
    g_infos = NULL;
    free(g_groups);
    g_groups = NULL;
    if (g_lib_loaded) library_free(&g_lib);
    g_lib_loaded = 0;
    memset(&g_lib, 0, sizeof g_lib);
}

/* ------------------------------------------------------------------ */
/* 設定                                                                */
/* ------------------------------------------------------------------ */

static Config g_cfg;
static char   g_cfg_path[1024] = "";
static int    g_cfg_ready = 0;

int fuekey169_config_load(const char *path)
{
    if (!path) return 0;
    snprintf(g_cfg_path, sizeof g_cfg_path, "%s", path);
    int ok = config_load(&g_cfg, path);
    g_cfg_ready = 1;
    /* 表示言語を i18n へ流す（C 側のロード工程名と、シェルが
     * fuekey169_tr 経由で引く翻訳の両方に効く） */
    i18n_set_language(g_cfg.language);
    return ok;
}

static void ensure_cfg(void)
{
    if (!g_cfg_ready) {
        config_defaults(&g_cfg);
        g_cfg_ready = 1;
    }
}

static void save_cfg(void)
{
    if (g_cfg_path[0]) config_save(&g_cfg, g_cfg_path);
}

int fuekey169_config_tile_columns(void)
{
    ensure_cfg();
    return g_cfg.tile_columns;
}

void fuekey169_config_set_tile_columns(int cols)
{
    ensure_cfg();
    if (cols != 3 && cols != 4) return;
    g_cfg.tile_columns = cols;
    save_cfg();
}

const char *fuekey169_config_library_path(void)
{
    ensure_cfg();
    return g_cfg.library_path;
}

void fuekey169_config_set_library_path(const char *path)
{
    ensure_cfg();
    if (!path) return;
    snprintf(g_cfg.library_path, sizeof g_cfg.library_path, "%s", path);
    save_cfg();
}

int fuekey169_config_bga_margin_mode(void)
{
    ensure_cfg();
    return g_cfg.bga_margin_mode;
}

double fuekey169_config_hispeed(void)
{
    ensure_cfg();
    return g_cfg.hispeed;
}

void fuekey169_config_set_bga_margin_mode(int mode)
{
    ensure_cfg();
    if (mode < 0 || mode > 4) return;
    g_cfg.bga_margin_mode = mode;
    save_cfg();
}

int fuekey169_config_header_mode(void)
{
    ensure_cfg();
    return g_cfg.header_mode;
}

void fuekey169_config_set_header_mode(int mode)
{
    ensure_cfg();
    g_cfg.header_mode = mode == 0 ? 0 : 1;
    save_cfg();
}

int fuekey169_config_autoplay(void)
{
    ensure_cfg();
    return g_cfg.autoplay;
}

void fuekey169_config_set_autoplay(int on)
{
    ensure_cfg();
    g_cfg.autoplay = on ? 1 : 0;
    save_cfg();
}

int fuekey169_config_gen_bga(void)
{
    ensure_cfg();
    return g_cfg.gen_bga;
}

void fuekey169_config_gen_bga_set(int on)
{
    ensure_cfg();
    g_cfg.gen_bga = on ? 1 : 0;
    save_cfg();
}

int fuekey169_config_play_movie(void)
{
    ensure_cfg();
    return g_cfg.play_movie;
}

void fuekey169_config_set_play_movie(int on)
{
    ensure_cfg();
    g_cfg.play_movie = on ? 1 : 0;
    save_cfg();
}

int fuekey169_config_show_fast_slow(void)
{
    ensure_cfg();
    return g_cfg.show_fast_slow;
}

void fuekey169_config_set_show_fast_slow(int on)
{
    ensure_cfg();
    g_cfg.show_fast_slow = on ? 1 : 0;
    save_cfg();
}

int fuekey169_config_dark_mode(void)
{
    ensure_cfg();
    return g_cfg.dark_mode;
}

void fuekey169_config_set_dark_mode(int on)
{
    ensure_cfg();
    g_cfg.dark_mode = on ? 1 : 0;
    save_cfg();
}

int fuekey169_config_auto_open_library(void)
{
    ensure_cfg();
    return g_cfg.auto_open_library;
}

void fuekey169_config_set_auto_open_library(int on)
{
    ensure_cfg();
    g_cfg.auto_open_library = on ? 1 : 0;
    save_cfg();
}

int fuekey169_config_language(void)
{
    ensure_cfg();
    return g_cfg.language;
}

void fuekey169_config_set_language(int lang)
{
    ensure_cfg();
    if (lang < 0 || lang >= LANG_COUNT) lang = LANG_JP;
    g_cfg.language = lang;
    /* Miyoo版と同じく、切り替えたその場で表示へ反映する */
    i18n_set_language(lang);
    save_cfg();
}

const char *fuekey169_language_name(int lang)
{
    return i18n_language_name(lang);
}

const char *fuekey169_tr(const char *jp)
{
    return tr(jp);
}

int fuekey169_config_master_volume(void)
{
    ensure_cfg();
    return g_cfg.master_volume;
}

void fuekey169_config_set_master_volume(int pct)
{
    ensure_cfg();
    if (pct < 10) pct = 10;
    if (pct > 100) pct = 100;
    g_cfg.master_volume = pct;
    save_cfg();
}

int fuekey169_config_offset_ms(void)
{
    ensure_cfg();
    return g_cfg.offset_ms;
}

void fuekey169_config_set_offset_ms(int ms)
{
    ensure_cfg();
    if (ms < -200) ms = -200;
    if (ms > 200) ms = 200;
    g_cfg.offset_ms = ms;
    save_cfg();
}

int fuekey169_config_judge_y_offset(void)
{
    ensure_cfg();
    return g_cfg.judge_y_offset;
}

void fuekey169_config_set_judge_y_offset(int px)
{
    ensure_cfg();
    if (px < -120) px = -120;
    if (px > 120) px = 120;
    g_cfg.judge_y_offset = px;
    save_cfg();
}

int fuekey169_config_scratch_pos(int key_mode)
{
    ensure_cfg();
    return config_scratch_right(&g_cfg, key_mode);
}

void fuekey169_config_set_scratch_pos(int key_mode, int pos)
{
    ensure_cfg();
    if (key_mode == 5)
        g_cfg.scratch_pos_5 = pos ? 1 : 0;
    else if (key_mode == 7)
        g_cfg.scratch_pos_7 = pos ? 1 : 0;
    else
        return;   /* 対象は 5/7keys のみ */
    save_cfg();
}

void fuekey169_config_set_hispeed(double hs)
{
    ensure_cfg();
    if (hs < 0.25) hs = 0.25;
    if (hs > 4.0) hs = 4.0;
    g_cfg.hispeed = hs;
    save_cfg();
}

int fuekey169_config_hs_mode(void)
{
    ensure_cfg();
    return g_cfg.hs_mode;
}

void fuekey169_config_set_hs_mode(int mode)
{
    ensure_cfg();
    g_cfg.hs_mode = mode == 1 ? 1 : 0;
    save_cfg();
}

int fuekey169_config_display_time_ms(void)
{
    ensure_cfg();
    return g_cfg.display_time_ms;
}

void fuekey169_config_set_display_time_ms(int ms)
{
    ensure_cfg();
    if (ms < HS_DISPLAY_MS_MIN) ms = HS_DISPLAY_MS_MIN;
    if (ms > HS_DISPLAY_MS_MAX) ms = HS_DISPLAY_MS_MAX;
    g_cfg.display_time_ms = ms;
    save_cfg();
}

/* 設定画面の換算表示用（倍率 ⇔ 表示時間） */
int fuekey169_hs_display_ms_for_hispeed(double hs)
{
    return config_display_ms_for_hispeed(hs);
}

double fuekey169_hs_hispeed_for_display_ms(int ms)
{
    return config_hispeed_for_display_ms(ms);
}

int fuekey169_config_upscale_mode(void)
{
    ensure_cfg();
    return g_cfg.upscale_mode;
}

void fuekey169_config_set_upscale_mode(int mode)
{
    ensure_cfg();
    /* 0=OFF / 1=ON。旧値 2/4 が来ても ON へ寄せる */
    g_cfg.upscale_mode = mode > 0 ? 1 : 0;
    save_cfg();
}

int fuekey169_config_upscale_model(void)
{
    ensure_cfg();
    return g_cfg.upscale_model;
}

void fuekey169_config_set_upscale_model(int model)
{
    ensure_cfg();
    if (model < 0 || model > 2) return;
    g_cfg.upscale_model = model;
    save_cfg();
}

/* ---- キーコンフィグ（key_bind の読み書き。setter は即保存） ---- */

int fuekey169_config_key_mode_count(void)
{
    return CONFIG_KEY_MODE_COUNT;
}

int fuekey169_config_key_mode_at(int index)
{
    return config_key_mode_at(index);
}

int fuekey169_config_key_lane_used(int key_mode, int lane)
{
    const char *def = config_key_default_name(key_mode, lane);
    return def[0] != '\0';
}

const char *fuekey169_config_key_bind(int key_mode, int lane)
{
    ensure_cfg();
    int mi = config_key_mode_index(key_mode);
    if (mi < 0 || lane < 0 || lane >= CONFIG_KEY_LANES) return "";
    return g_cfg.key_bind[mi][lane];
}

const char *fuekey169_config_key_default_name(int key_mode, int lane)
{
    return config_key_default_name(key_mode, lane);
}

void fuekey169_config_set_key_bind(int key_mode, int lane,
                                   const char *name)
{
    ensure_cfg();
    int mi = config_key_mode_index(key_mode);
    if (mi < 0 || lane < 0 || lane >= CONFIG_KEY_LANES) return;
    if (!name || !name[0]) return;
    if (strlen(name) >= CONFIG_KEY_NAME_LEN) return;
    /* 未使用レーン（既定名が空）には書かない（config_load 側でも
     * 弾かれるため、UI から触れるのは使用レーンだけに揃える） */
    if (!config_key_default_name(key_mode, lane)[0]) return;
    snprintf(g_cfg.key_bind[mi][lane], CONFIG_KEY_NAME_LEN, "%s", name);
    save_cfg();
}

void fuekey169_config_reset_key_binds(int key_mode)
{
    ensure_cfg();
    int mi = config_key_mode_index(key_mode);
    if (mi < 0) return;
    for (int l = 0; l < CONFIG_KEY_LANES; l++)
        snprintf(g_cfg.key_bind[mi][l], CONFIG_KEY_NAME_LEN, "%s",
                 config_key_default_name(key_mode, l));
    save_cfg();
}

/* ------------------------------------------------------------------ */
/* プレイセッション                                                    */
/* ------------------------------------------------------------------ */

/* 生成映像（gen_bga）の受け渡し状態。fuekey169_game_set_
 * genbga_live はセッション引数を持たない契約のため、次ロード
 * 用のライブ注入設定をブリッジ側で保持し、begin/start の入口
 * でセッションへ渡す。あわせて直近のセッションも覚えておき、
 * begin 後 finish 前に呼ばれた場合でもそのセッションへ直接
 * 届ける。フレーム push と位置取得も現行セッションへ転送
 * する。設定は1回分のロードで消費する（finish 完了／
 * セッション破棄で解除し、次の曲へ持ち越さない） */
static void *g_game_session = NULL;
/* g_game_session とライブ注入設定の保護。push/pos/set_live は
 * 生成映像スレッドから、create/destroy はメインから呼ばれる
 * ため、破棄中のセッションへ push が入る窓を塞ぐ。destroy は
 * このロック保持中に game_destroy まで行う */
static pthread_mutex_t g_game_session_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_genbga_live_enable = 0;  /* 次ロード用 */
static int g_genbga_live_w = 0;
static int g_genbga_live_h = 0;

static void genbga_live_clear(void)
{
    g_genbga_live_enable = 0;
    g_genbga_live_w = 0;
    g_genbga_live_h = 0;
}

void fuekey169_game_set_genbga_live(int enable, int w, int h)
{
    pthread_mutex_lock(&g_game_session_mu);
    if (enable && w >= 1 && h >= 1) {
        g_genbga_live_enable = 1;
        g_genbga_live_w = w;
        g_genbga_live_h = h;
    } else {
        genbga_live_clear();
    }
    if (g_game_session)
        game_set_genbga_live((GameSession *)g_game_session,
                             g_genbga_live_enable,
                             g_genbga_live_w, g_genbga_live_h);
    pthread_mutex_unlock(&g_game_session_mu);
}

void fuekey169_game_genbga_push_frame(const unsigned char *rgba,
                                      int w, int h, int pitch,
                                      double target_ms)
{
    pthread_mutex_lock(&g_game_session_mu);
    if (g_game_session)
        game_genbga_push_frame((GameSession *)g_game_session,
                               rgba, w, h, pitch, target_ms);
    pthread_mutex_unlock(&g_game_session_mu);
}

void fuekey169_game_genbga_clear_frames(void)
{
    pthread_mutex_lock(&g_game_session_mu);
    if (g_game_session)
        game_genbga_clear_frames((GameSession *)g_game_session);
    pthread_mutex_unlock(&g_game_session_mu);
}

double fuekey169_game_pos_ms(void)
{
    pthread_mutex_lock(&g_game_session_mu);
    double pos = g_game_session
        ? game_pos_ms((GameSession *)g_game_session) : -1.0;
    pthread_mutex_unlock(&g_game_session_mu);
    return pos;
}

void *fuekey169_game_create(void)
{
    void *s = game_create();
    if (s) {
        pthread_mutex_lock(&g_game_session_mu);
        g_game_session = s;
        pthread_mutex_unlock(&g_game_session_mu);
    }
    return s;
}

void fuekey169_game_destroy(void *session)
{
    pthread_mutex_lock(&g_game_session_mu);
    if (g_game_session == session) {
        g_game_session = NULL;
        genbga_live_clear();
    }
    game_destroy((GameSession *)session);
    pthread_mutex_unlock(&g_game_session_mu);
}

void fuekey169_game_set_window_frame(void *session,
                                     int x, int y, int w, int h)
{
    game_set_window_frame((GameSession *)session, x, y, w, h);
}

/* 開始入口で読み込み済み設定をセッションへ渡す（start/begin 共通） */
static void apply_cfg_to_session(void *session)
{
    ensure_cfg();
    game_set_key_config((GameSession *)session, &g_cfg);
    game_set_dark_mode((GameSession *)session, g_cfg.dark_mode);
    game_set_judge_y_offset((GameSession *)session,
                            g_cfg.judge_y_offset);
    game_set_hs_config((GameSession *)session, g_cfg.hs_mode,
                       g_cfg.display_time_ms);
    /* 生成映像: ON/OFF と次ロード用ライブ注入設定（未設定なら
     * 解除を渡し、前曲の設定を持ち越さない） */
    game_set_gen_bga((GameSession *)session, g_cfg.gen_bga);
    game_set_play_movie((GameSession *)session, g_cfg.play_movie);
    game_set_show_fast_slow((GameSession *)session,
                            g_cfg.show_fast_slow);
    game_set_genbga_live((GameSession *)session,
                         g_genbga_live_enable,
                         g_genbga_live_w, g_genbga_live_h);
}

int fuekey169_game_start(void *session, const char *chart_path,
                         int autoplay, char *err, int err_size)
{
    apply_cfg_to_session(session);
    int ok = game_start((GameSession *)session, chart_path, autoplay,
                        g_cfg.bga_margin_mode, g_cfg.header_mode,
                        g_cfg.hispeed, g_cfg.master_volume,
                        g_cfg.offset_ms, err, err_size);
    /* ライブ注入設定は1回分のロードで消費する */
    genbga_live_clear();
    return ok;
}

int fuekey169_game_begin_load(void *session, const char *chart_path,
                              int autoplay, char *err, int err_size)
{
    apply_cfg_to_session(session);
    /* begin が失敗した場合は設定を保持し、リトライで使える
     * ようにする（消費は finish 完了時） */
    return game_begin_load((GameSession *)session, chart_path, autoplay,
                           g_cfg.bga_margin_mode, g_cfg.header_mode,
                           g_cfg.hispeed, g_cfg.master_volume,
                           g_cfg.offset_ms, err, err_size);
}

int fuekey169_game_finish_load(void *session, char *err, int err_size)
{
    int ok = game_finish_load((GameSession *)session, err, err_size);
    /* ライブ注入設定は1回分のロードで消費する */
    genbga_live_clear();
    return ok;
}

void fuekey169_game_set_load_shell_ui(void *session, int on)
{
    game_set_load_shell_ui((GameSession *)session, on);
}

int fuekey169_game_load_progress(void *session, char *stage,
                                 int stage_size, int *done, int *total,
                                 double *fraction)
{
    GameLoadProgress p;
    game_get_load_progress((const GameSession *)session, &p);
    if (stage && stage_size > 0)
        snprintf(stage, (size_t)stage_size, "%s", p.stage);
    if (done) *done = p.done;
    if (total) *total = p.total;
    if (fraction) *fraction = p.fraction;
    return p.active || p.finished;
}

void fuekey169_game_present_window(void *session)
{
    game_present_window((GameSession *)session);
}

int fuekey169_game_tick(void *session)
{
    return game_tick((GameSession *)session);
}

void fuekey169_game_request_abort(void *session)
{
    game_request_abort((GameSession *)session);
}

void fuekey169_game_stop_tail(void)
{
    game_stop_tail();
}

void fuekey169_game_key_event(void *session, const char *sdl_key_name,
                              int down)
{
    game_key_event((GameSession *)session, sdl_key_name, down);
}

int fuekey169_game_sdl_has_focus(void *session)
{
    return game_sdl_has_keyboard_focus((const GameSession *)session);
}

void fuekey169_shell_log(const char *msg)
{
    game_shell_log(msg);
}

void fuekey169_game_result(void *session, FuekeyPlayResult *out)
{
    GameResult r;
    game_result((const GameSession *)session, &r);
    memset(out, 0, sizeof *out);
    out->score       = r.score;
    out->ex_score    = r.ex_score;
    for (int k = 0; k < 6; k++) out->count[k] = r.count[k];
    out->max_combo   = r.max_combo;
    out->judged      = r.judged;
    out->total_notes = r.total_notes;
    out->gauge       = r.gauge;
    out->cleared     = r.cleared;
    out->full_combo  = r.full_combo;
    out->rewind_used = r.rewind_used;
    out->autoplay    = r.autoplay;
    out->key_mode    = r.key_mode;
    out->duration_ms = r.duration_ms;
    out->gauge_hist_count   = r.gauge_hist_count;
    out->gauge_hist_pos     = r.gauge_hist_pos;
    out->gauge_hist_gauge   = r.gauge_hist_gauge;
    out->combo_break_count  = r.combo_break_count;
    out->combo_break_pos    = r.combo_break_pos;
}

/* ------------------------------------------------------------------ */
/* お気に入り／プレイリスト                                            */
/* ------------------------------------------------------------------ */

static Favorites   g_fav;
static int         g_fav_ready = 0;
static PlaylistSet g_plset;
static Playlist    g_pl;              /* 現在ロード中のプレイリスト */
static char        g_pl_name[PLAYLIST_NAME_LEN] = "";
static int         g_pl_loaded = 0;
static char        g_col_dir[1024] = "";   /* collections の基点 dir */
static char        g_pl_dir[1200] = "";    /* dir/playlists */

int fuekey169_collections_init(const char *dir)
{
    if (!dir || !dir[0]) return 0;
    snprintf(g_col_dir, sizeof g_col_dir, "%s", dir);
    snprintf(g_pl_dir, sizeof g_pl_dir, "%s/playlists", dir);

    char favfile[1200];
    snprintf(favfile, sizeof favfile, "%s/favorites.txt", dir);
    if (g_fav_ready) fav_free(&g_fav);
    memset(&g_fav, 0, sizeof g_fav);
    fav_load(&g_fav, favfile);
    g_fav_ready = 1;

    playlist_set_scan(&g_plset, g_pl_dir);
    return 1;
}

int fuekey169_fav_is(const char *path)
{
    if (!g_fav_ready || !path) return 0;
    return fav_is(&g_fav, path);
}

int fuekey169_fav_toggle(const char *path)
{
    if (!g_fav_ready || !path) return 0;
    return fav_toggle(&g_fav, path);
}

int fuekey169_fav_count(void)
{
    return g_fav_ready ? fav_count(&g_fav) : 0;
}

const char *fuekey169_fav_at(int idx)
{
    if (!g_fav_ready) return NULL;
    return fav_path_at(&g_fav, idx);
}

int fuekey169_playlists_reload(void)
{
    if (!g_col_dir[0]) return 0;
    playlist_set_scan(&g_plset, g_pl_dir);
    return g_plset.count;
}

int fuekey169_playlist_count(void)
{
    return g_plset.count;
}

const char *fuekey169_playlist_name_at(int idx)
{
    if (idx < 0 || idx >= g_plset.count) return NULL;
    return g_plset.names[idx];
}

int fuekey169_playlist_load(const char *name)
{
    if (!g_col_dir[0] || !name) return -1;
    if (g_pl_loaded && strcmp(g_pl_name, name) == 0) return g_pl.count;
    if (g_pl_loaded) playlist_free(&g_pl);
    g_pl_loaded = 0;
    memset(&g_pl, 0, sizeof g_pl);
    if (!playlist_load(&g_pl, g_pl_dir, name)) return -1;
    snprintf(g_pl_name, sizeof g_pl_name, "%s", name);
    g_pl_loaded = 1;
    return g_pl.count;
}

const char *fuekey169_playlist_entry_path(int idx)
{
    if (!g_pl_loaded || idx < 0 || idx >= g_pl.count) return NULL;
    return g_pl.entries[idx].path;
}

const char *fuekey169_playlist_entry_title(int idx)
{
    if (!g_pl_loaded || idx < 0 || idx >= g_pl.count) return NULL;
    return g_pl.entries[idx].title;
}

int fuekey169_playlist_entry_level(int idx)
{
    if (!g_pl_loaded || idx < 0 || idx >= g_pl.count) return -1;
    return g_pl.entries[idx].playlevel;
}

int fuekey169_playlist_contains(const char *name, const char *path)
{
    if (!name || !path) return 0;
    if (fuekey169_playlist_load(name) < 0) return 0;
    for (int i = 0; i < g_pl.count; i++)
        if (strcmp(g_pl.entries[i].path, path) == 0) return 1;
    return 0;
}

int fuekey169_playlist_add(const char *name, const char *path)
{
    if (!name || !path) return 0;
    if (fuekey169_playlist_load(name) < 0) return 0;
    if (!playlist_add(&g_pl, path)) return 0;
    return playlist_save(&g_pl, g_pl_dir);
}

int fuekey169_playlist_remove_entry(const char *name, int idx)
{
    if (!name) return 0;
    if (fuekey169_playlist_load(name) < 0) return 0;
    if (!playlist_remove(&g_pl, idx)) return 0;
    return playlist_save(&g_pl, g_pl_dir);
}

int fuekey169_playlist_move_entry(const char *name, int idx, int delta)
{
    if (!name) return -1;
    if (fuekey169_playlist_load(name) < 0) return -1;
    int moved = playlist_move(&g_pl, idx, delta);
    if (moved < 0) return -1;
    if (moved != idx) playlist_save(&g_pl, g_pl_dir);
    return moved;
}

int fuekey169_playlist_create(char *out_name, int out_size)
{
    if (!g_col_dir[0]) return 0;
    /* playlists/ フォルダが無いと空ファイルを作れないので先に作る */
    mkdir(g_pl_dir, 0777);
    char name[PLAYLIST_NAME_LEN];
    if (!playlist_create(&g_plset, g_pl_dir, name, sizeof name)) return 0;
    if (out_name && out_size > 0)
        snprintf(out_name, (size_t)out_size, "%s", name);
    return 1;
}

int fuekey169_playlist_delete(const char *name)
{
    if (!g_col_dir[0] || !name || !playlist_name_valid(name)) return 0;
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", g_pl_dir, name);
    if (remove(path) != 0) return 0;
    if (g_pl_loaded && strcmp(g_pl_name, name) == 0) {
        playlist_free(&g_pl);
        g_pl_loaded = 0;
        g_pl_name[0] = '\0';
    }
    playlist_set_scan(&g_plset, g_pl_dir);
    return 1;
}

int fuekey169_playlist_rename(const char *old_name, const char *new_name)
{
    if (!g_col_dir[0] || !old_name || !new_name) return 0;
    if (!playlist_rename(&g_plset, g_pl_dir, old_name, new_name))
        return 0;
    /* 現在ロード中が改名対象なら、名前だけ追随させる（エントリは
     * そのまま。playlist_load のキャッシュ判定も新しい名前で当たる
     * ようになる。次回保存も新しいファイルへ書かれる） */
    if (g_pl_loaded && strcmp(g_pl_name, old_name) == 0) {
        snprintf(g_pl_name, sizeof g_pl_name, "%s", new_name);
        snprintf(g_pl.name, sizeof g_pl.name, "%s", new_name);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* 次曲プリロード（プレイリスト連続再生用。契約は core_bridge.h）      */
/* ------------------------------------------------------------------ */

static double preload_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* ファイルを先頭から読み切ってページキャッシュを温める（デコードは
 * しない）。読めたバイト数を返し、開けなければ -1。limit バイトで
 * 打ち切る（巨大な動画 BGA で演奏中曲のキャッシュを押し出さない
 * ための上限。打ち切った場合は *truncated に 1 を書く） */
static long long preload_warm_file(const char *path, long long limit,
                                   int *truncated)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    char buf[64 * 1024];
    long long total = 0;
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, fp)) > 0) {
        total += (long long)r;
        if (total >= limit) {
            /* まだ続きがあるかだけ確認して打ち切る */
            if (fread(buf, 1, 1, fp) > 0 && truncated) *truncated = 1;
            break;
        }
    }
    fclose(fp);
    return total;
}

void fuekey169_preload_cancel(void)
{
    bank_preload_cancel();
}

int fuekey169_preload_chart(const char *chart_path)
{
    if (!chart_path || !chart_path[0]) return -1;
    const double t0 = preload_now_ms();

    char err[256];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) {
        char line[1400];
        snprintf(line, sizeof line, "preload: %s failed (%s)",
                 chart_path, err);
        game_log_line(line);
        return -1;
    }

    /* 音源: 全件デコードして破棄（QOA ディスクキャッシュ温め）。
     * 演奏中セッションのグローバルには触れない専用経路 */
    int defined = 0, failed = 0;
    int warmed = bank_load_preload(c, &defined, &failed);

    /* BGA 素材: #BMP 定義の実ファイルを読んでページキャッシュを
     * 温める。同じファイルを指す定義は1回だけ読む。合計上限は
     * 256MB（動画 BGA の全読みで演奏中曲側を押し出さないため） */
    const long long bga_limit = 256LL * 1024 * 1024;
    long long bga_bytes = 0;
    int bga_files = 0, bga_truncated = 0;
    ensure_cfg();
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (bank_preload_cancelled()) break;
        if (!c->bmp_defined[id] || !c->bmp_name[id][0]) continue;
        /* プレイ動画 OFF では動画素材を温めない（再生されない） */
        if (!g_cfg.play_movie && bga_path_is_movie(c->bmp_name[id]))
            continue;
        int dup = 0;
        for (int j = 0; j < id; j++) {
            if (c->bmp_defined[j] &&
                strcmp(c->bmp_name[j], c->bmp_name[id]) == 0) {
                dup = 1;
                break;
            }
        }
        if (dup) continue;
        if (bga_bytes >= bga_limit) { bga_truncated = 1; break; }
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, c->bmp_name[id]);
        for (char *q = path; *q; q++) if (*q == '\\') *q = '/';
        long long n = preload_warm_file(path, bga_limit - bga_bytes,
                                        &bga_truncated);
        if (n >= 0) {
            bga_files++;
            bga_bytes += n;
        }
    }
    bms_free(c);

    int ms = (int)(preload_now_ms() - t0 + 0.5);
    if (ms < 0) ms = 0;
    char line[1600];
    snprintf(line, sizeof line,
             "preload: %s %dms (sounds %d/%d, failed %d, "
             "bga %d files %.1fMB%s)",
             chart_path, ms, warmed, defined, failed,
             bga_files, bga_bytes / 1048576.0,
             bga_truncated ? ", truncated" : "");
    game_log_line(line);
    return ms;
}

/* ------------------------------------------------------------------ */
/* サムネイルキャッシュ／ホバープレビュー GIF                          */
/* ------------------------------------------------------------------ */

/* stb_image の実装本体は render/bga.c 側の翻訳単位にあるので、
 * ここでは宣言だけを取り込む。stb_image_write は使うのが
 * ここだけなので実装もここで有効化する */
#include "../../../../src/core/third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../../../src/core/third_party/stb_image_write.h"

#define PV_W 320   /* プレビュー GIF の幅 */
#define PV_H 180   /* プレビュー GIF の高さ */
#define TH_W 480   /* サムネイルキャッシュの幅 */
#define TH_H 270   /* サムネイルキャッシュの高さ */

/* FNV-1a 64bit。キャッシュキーの材料（パス＋mtime＋サイズ）を混ぜる */
static unsigned long long fnv_mix(unsigned long long h,
                                  const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static unsigned long long cache_key(const char *path)
{
    struct stat st;
    unsigned long long h = 1469598103934665603ULL;
    h = fnv_mix(h, path, strlen(path));
    if (stat(path, &st) == 0) {
        long long mt = (long long)st.st_mtime;
        long long sz = (long long)st.st_size;
        h = fnv_mix(h, &mt, sizeof mt);
        h = fnv_mix(h, &sz, sizeof sz);
    }
    return h;
}

static void make_subdir(const char *cache_dir, const char *sub,
                        char *out, size_t out_size)
{
    mkdir(cache_dir, 0777);
    snprintf(out, out_size, "%s/%s", cache_dir, sub);
    mkdir(out, 0777);
}

/* src（RGB, sw x sh）を dw x dh へ「埋める」クロップ＋バイリニア拡大縮小。
 * dst は dw*dh*3 バイト。タイル表示（16:9・scaledToFill）と同じ見え方 */
static void resize_fill(const unsigned char *src, int sw, int sh,
                        unsigned char *dst, int dw, int dh)
{
    double scale = (double)dw / sw;
    double sy_scale = (double)dh / sh;
    if (sy_scale > scale) scale = sy_scale;
    double ox = (sw - dw / scale) / 2.0;   /* クロップ原点（元画像座標） */
    double oy = (sh - dh / scale) / 2.0;
    for (int y = 0; y < dh; y++) {
        double fy = oy + (y + 0.5) / scale - 0.5;
        int y0 = (int)fy; if (y0 < 0) y0 = 0; if (y0 > sh - 1) y0 = sh - 1;
        int y1 = y0 + 1; if (y1 > sh - 1) y1 = sh - 1;
        double ty = fy - (int)fy; if (ty < 0) ty = 0;
        for (int x = 0; x < dw; x++) {
            double fx = ox + (x + 0.5) / scale - 0.5;
            int x0 = (int)fx; if (x0 < 0) x0 = 0; if (x0 > sw - 1) x0 = sw - 1;
            int x1 = x0 + 1; if (x1 > sw - 1) x1 = sw - 1;
            double tx = fx - (int)fx; if (tx < 0) tx = 0;
            unsigned char *d = dst + ((size_t)y * dw + x) * 3;
            for (int c = 0; c < 3; c++) {
                double v00 = src[((size_t)y0 * sw + x0) * 3 + c];
                double v01 = src[((size_t)y0 * sw + x1) * 3 + c];
                double v10 = src[((size_t)y1 * sw + x0) * 3 + c];
                double v11 = src[((size_t)y1 * sw + x1) * 3 + c];
                double v = (v00 * (1 - tx) + v01 * tx) * (1 - ty)
                         + (v10 * (1 - tx) + v11 * tx) * ty;
                d[c] = (unsigned char)(v + 0.5);
            }
        }
    }
}

/* SDL サーフェスを RGB 化して dw x dh に整形し dst へ。成功で 1 */
static int surface_to_frame_rgb(SDL_Surface *s, unsigned char *dst,
                                int dw, int dh)
{
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32,
                                                 0);
    if (!rgba) return 0;
    int w = rgba->w, h = rgba->h;
    unsigned char *rgb = malloc((size_t)w * h * 3);
    if (!rgb) { SDL_FreeSurface(rgba); return 0; }
    const unsigned char *px = (const unsigned char *)rgba->pixels;
    for (int y = 0; y < h; y++) {
        const unsigned char *row = px + (size_t)y * rgba->pitch;
        unsigned char *out = rgb + (size_t)y * w * 3;
        for (int x = 0; x < w; x++) {
            out[x * 3 + 0] = row[x * 4 + 0];
            out[x * 3 + 1] = row[x * 4 + 1];
            out[x * 3 + 2] = row[x * 4 + 2];
        }
    }
    SDL_FreeSurface(rgba);
    resize_fill(rgb, w, h, dst, dw, dh);
    free(rgb);
    return 1;
}

static int path_has_ext(const char *path, const char *ext)
{
    const char *dot = strrchr(path, '.');
    return dot && strcasecmp(dot, ext) == 0;
}

/* 画像ファイルを RGB で読み、dw x dh に整形して dst へ。成功で 1。
 * デコード方針は bga.c の bga_decode_file と同じ: BMP は
 * SDL_LoadBMP（RLE 圧縮 BMP に対応。stb_image は非対応で、
 * BM98 期の連番 BMP は RLE4/8 が多い）を第一選択にし、
 * stb_image と相互にフォールバックする */
static int load_frame_rgb(const char *path, unsigned char *dst, int dw, int dh)
{
    if (path_has_ext(path, ".bmp")) {
        SDL_Surface *s = SDL_LoadBMP(path);
        if (s) {
            int ok = surface_to_frame_rgb(s, dst, dw, dh);
            SDL_FreeSurface(s);
            if (ok) return 1;
        }
    }
    int w = 0, h = 0, comp = 0;
    unsigned char *img = stbi_load(path, &w, &h, &comp, 3);
    if (img) {
        resize_fill(img, w, h, dst, dw, dh);
        stbi_image_free(img);
        return 1;
    }
    if (!path_has_ext(path, ".bmp")) {
        SDL_Surface *s = SDL_LoadBMP(path);
        if (s) {
            int ok = surface_to_frame_rgb(s, dst, dw, dh);
            SDL_FreeSurface(s);
            if (ok) return 1;
        }
    }
    return 0;
}

static __thread char g_out_path[1400];   /* 戻り値バッファ（スレッドごと・次の呼び出しまで有効） */

const char *fuekey169_thumbnail_cached(const char *chart_path,
                                       const char *cache_dir)
{
    if (!chart_path || !cache_dir) return NULL;
    char *src = find_thumbnail(chart_path);
    if (!src) return NULL;

    char dir[1200];
    make_subdir(cache_dir, "thumbs", dir, sizeof dir);
    snprintf(g_out_path, sizeof g_out_path, "%s/%016llx.png",
             dir, cache_key(src));
    if (file_exists(g_out_path)) { free(src); return g_out_path; }

    unsigned char *buf = malloc((size_t)TH_W * TH_H * 3);
    if (!buf) { free(src); return NULL; }
    int ok = load_frame_rgb(src, buf, TH_W, TH_H);
    free(src);
    if (ok) ok = stbi_write_png(g_out_path, TH_W, TH_H, 3, buf,
                                TH_W * 3) != 0;
    free(buf);
    return ok ? g_out_path : NULL;
}

/* ---- GIF89a 書き出し（メディアンカット量子化＋LZW） ---- */

typedef struct { unsigned char r, g, b; } Rgb;

typedef struct {
    Rgb *px;
    int n, cap;
} SampleSet;

static void sample_add(SampleSet *s, Rgb c)
{
    if (s->n >= s->cap) {
        s->cap = s->cap ? s->cap * 2 : 4096;
        s->px = realloc(s->px, (size_t)s->cap * sizeof(Rgb));
        if (!s->px) { fprintf(stderr, "bridge: out of memory\n"); exit(1); }
    }
    s->px[s->n++] = c;
}

typedef struct {
    Rgb *px;
    int n;
    int rmin, rmax, gmin, gmax, bmin, bmax;
} ColorBox;

static void box_bounds(ColorBox *b)
{
    b->rmin = b->gmin = b->bmin = 255;
    b->rmax = b->gmax = b->bmax = 0;
    for (int i = 0; i < b->n; i++) {
        if (b->px[i].r < b->rmin) b->rmin = b->px[i].r;
        if (b->px[i].r > b->rmax) b->rmax = b->px[i].r;
        if (b->px[i].g < b->gmin) b->gmin = b->px[i].g;
        if (b->px[i].g > b->gmax) b->gmax = b->px[i].g;
        if (b->px[i].b < b->bmin) b->bmin = b->px[i].b;
        if (b->px[i].b > b->bmax) b->bmax = b->px[i].b;
    }
}

static int rgb_cmp_r(const void *a, const void *b)
{ return (int)((const Rgb *)a)->r - (int)((const Rgb *)b)->r; }
static int rgb_cmp_g(const void *a, const void *b)
{ return (int)((const Rgb *)a)->g - (int)((const Rgb *)b)->g; }
static int rgb_cmp_b(const void *a, const void *b)
{ return (int)((const Rgb *)a)->b - (int)((const Rgb *)b)->b; }

/* サンプル群から最大 256 色のパレットを作る。色数を返す */
static int median_cut(Rgb *samples, int ns, Rgb palette[256])
{
    ColorBox boxes[256];
    int nbox = 1;
    boxes[0].px = samples;
    boxes[0].n = ns;
    box_bounds(&boxes[0]);

    while (nbox < 256) {
        /* 最も広いレンジを持つ分割可能なボックスを選ぶ */
        int bi = -1, brange = 0;
        for (int i = 0; i < nbox; i++) {
            if (boxes[i].n < 2) continue;
            int r = boxes[i].rmax - boxes[i].rmin;
            int g = boxes[i].gmax - boxes[i].gmin;
            int b = boxes[i].bmax - boxes[i].bmin;
            int m = r > g ? (r > b ? r : b) : (g > b ? g : b);
            if (m > brange) { brange = m; bi = i; }
        }
        if (bi < 0 || brange == 0) break;
        ColorBox *box = &boxes[bi];
        int dr = box->rmax - box->rmin;
        int dg = box->gmax - box->gmin;
        int db = box->bmax - box->bmin;
        if (dr >= dg && dr >= db) qsort(box->px, box->n, sizeof(Rgb), rgb_cmp_r);
        else if (dg >= db)        qsort(box->px, box->n, sizeof(Rgb), rgb_cmp_g);
        else                      qsort(box->px, box->n, sizeof(Rgb), rgb_cmp_b);
        int half = box->n / 2;
        boxes[nbox].px = box->px + half;
        boxes[nbox].n = box->n - half;
        box->n = half;
        box_bounds(box);
        box_bounds(&boxes[nbox]);
        nbox++;
    }
    for (int i = 0; i < nbox; i++) {
        long r = 0, g = 0, b = 0;
        for (int j = 0; j < boxes[i].n; j++) {
            r += boxes[i].px[j].r;
            g += boxes[i].px[j].g;
            b += boxes[i].px[j].b;
        }
        int n = boxes[i].n > 0 ? boxes[i].n : 1;
        palette[i].r = (unsigned char)(r / n);
        palette[i].g = (unsigned char)(g / n);
        palette[i].b = (unsigned char)(b / n);
    }
    return nbox;
}

/* LZW（GIF 方式）。辞書は (prefix,suffix) → code の直引き表 */
typedef struct {
    FILE *fp;
    int min_code;          /* = 8 */
    int clear, eoi;
    int next;              /* 次に割り当てるコード */
    int code_size;
    unsigned int bitbuf;
    int bitcnt;
    unsigned char block[255];
    int blocklen;
    int *dict;             /* 1<<20 エントリ、-1 = 空 */
} GifWriter;

static void gif_put_code(GifWriter *w, int code)
{
    w->bitbuf |= (unsigned int)code << w->bitcnt;
    w->bitcnt += w->code_size;
    while (w->bitcnt >= 8) {
        w->block[w->blocklen++] = (unsigned char)(w->bitbuf & 0xFF);
        w->bitbuf >>= 8;
        w->bitcnt -= 8;
        if (w->blocklen == 255) {
            fputc(255, w->fp);
            fwrite(w->block, 1, 255, w->fp);
            w->blocklen = 0;
        }
    }
}

static void gif_flush_bits(GifWriter *w)
{
    if (w->bitcnt > 0) {
        w->block[w->blocklen++] =
            (unsigned char)(w->bitbuf & ((1u << w->bitcnt) - 1));
        w->bitbuf = 0;
        w->bitcnt = 0;
    }
    if (w->blocklen > 0) {
        fputc(w->blocklen, w->fp);
        fwrite(w->block, 1, (size_t)w->blocklen, w->fp);
        w->blocklen = 0;
    }
    fputc(0, w->fp);   /* ブロック終端 */
}

static int gif_write_frame(GifWriter *w, const unsigned char *idx, int npix)
{
    for (int i = 0; i < (1 << 20); i++) w->dict[i] = -1;
    w->next = w->eoi + 1;
    w->code_size = w->min_code + 1;
    gif_put_code(w, w->clear);
    if (npix == 0) { gif_put_code(w, w->eoi); return 1; }
    int prefix = idx[0];
    for (int i = 1; i < npix; i++) {
        int suffix = idx[i];
        int key = (prefix << 8) | suffix;
        int found = w->dict[key];
        if (found >= 0) { prefix = found; continue; }
        gif_put_code(w, prefix);
        if (w->next < 4096) {
            w->dict[key] = w->next++;
            if (w->next - 1 >= (1 << w->code_size) && w->code_size < 12)
                w->code_size++;
        } else {
            gif_put_code(w, w->clear);
            for (int j = 0; j < (1 << 20); j++) w->dict[j] = -1;
            w->next = w->eoi + 1;
            w->code_size = w->min_code + 1;
        }
        prefix = suffix;
    }
    gif_put_code(w, prefix);
    gif_put_code(w, w->eoi);
    return 1;
}

/* ------------------------------------------------------------------ */
/* ホバープレビュー: GIF と音声で共有する「同期ウィンドウ」           */
/*                                                                    */
/* 本人指示（2026-12-07）:                                            */
/*  - GIF と preview 音声は同じ箇所で同期させる                       */
/*  - preview ファイルがある曲は、そのファイルの長さがそのまま        */
/*    ウィンドウ長。曲中の開始位置はフルミックス（BGM ミックス）と    */
/*    の波形照合（100ms RMS 包絡の正規化相互相関）で特定する          */
/*  - preview が無い曲は「要所」を自動判定して音声を生成し、GIF も    */
/*    同じ区間を使う。要所判定はサビ検出の標準手法（pychorus 等が     */
/*    使う自己類似＝繰り返し検出＋エネルギー。Goto のクロマグラム     */
/*    自己類似行列の考え方を、実装可能な RMS 包絡の繰り返し相関へ     */
/*    落としたもの）に、エネルギー最大の原則を組み合わせる            */
/*  - 生成ウィンドウの長さは 15 秒。根拠: pychorus の最小クリップ     */
/*    長の既定が 15 秒で、BMS の preview も「短いハイライト            */
/*    クリップ」が慣例（beatoraja の #PREVIEW / preview* 自動発見、   */
/*    BMS Production Checklist の "short highlight clip"）             */
/* ------------------------------------------------------------------ */

#define PV_WIN_MS 15000.0   /* 生成プレビューの長さ */
#define PV_FPS 15           /* GIF のフレームレート */

typedef struct {
    int    valid;
    int    source;          /* 1 = 既存 preview / 2 = 自動生成 */
    double start_ms;        /* 曲中でのウィンドウ開始位置 */
    double len_ms;          /* ウィンドウ長 */
    char   audio_path[1400];/* 再生する音声ファイル */
    double match_corr;      /* 既存 preview 照合時の相関係数（診断） */
} PvWindow;

/* プレビュー用ミックスの素材パス解決。本編の bank ローダ
 * （sound.c の snd_full_path）と同じ規則に揃える: 定義名の
 * バックスラッシュを / に直し、大文字小文字・SJIS 名の
 * ゆれを path_resolve_ci で吸収し、譜面フォルダで見つから
 * なければ親・祖父フォルダ（sabun 形式）を探す。
 * 以前は「フォルダ＋定義名」の素のパスでしか開いておらず、
 * 親フォルダ参照の譜面ではミックスが無音になっていた
 * （2026-12-08 colorbar／sabun のプレビュー未生成の一因）。
 * 解決できなければ従来どおり素のパスを返す */
static void pv_sound_path(const BmsChart *c, const char *name,
                          char *out, size_t out_size)
{
    snprintf(out, out_size, "%s/%s", c->dir, name);
    for (char *q = out; *q; q++) if (*q == '\\') *q = '/';
    char resolved[1400];
    if (path_resolve_ci(out, resolved, sizeof(resolved))) {
        snprintf(out, out_size, "%s", resolved);
        return;
    }
    if (path_resolve_parent(out, c->dir, resolved, sizeof(resolved)))
        snprintf(out, out_size, "%s", resolved);
}

/* ミックスへ1イベント分のスライスを加える（デコード結果は
 * wav 定義ごとにキャッシュする。失敗は frames=-1） */
static void pv_mix_add(float *mix, int frames, BmsChart *c,
                       int16_t **cache, int *cache_frames,
                       int wav, double time_ms, double off_ms,
                       double end_ms, float gain)
{
    if (wav < 0 || wav >= BMS_MAX_DEFS) return;
    if (cache_frames[wav] == 0) {
        cache_frames[wav] = -1;
        const char *name = c->wav_name[wav];
        if (name && name[0]) {
            char path[1400];
            pv_sound_path(c, name, path, sizeof path);
            int nf = 0;
            int16_t *pcm = NULL;
            if (sound_decode_file(path, &pcm, &nf) && nf > 0) {
                cache[wav] = pcm;
                cache_frames[wav] = nf;
            } else {
                free(pcm);
            }
        }
    }
    if (cache_frames[wav] <= 0) return;
    const int16_t *pcm = cache[wav];
    int total = cache_frames[wav];
    int startf = (int)(time_ms * SOUND_RATE / 1000.0);
    int off_f = (int)(off_ms * SOUND_RATE / 1000.0);
    int len_f = total - off_f;
    if (end_ms > off_ms) {
        int slice = (int)((end_ms - off_ms) * SOUND_RATE / 1000.0);
        if (slice < len_f) len_f = slice;
    }
    if (startf < 0) { off_f -= startf; len_f += startf; startf = 0; }
    if (off_f < 0 || len_f <= 0) return;
    for (int f = 0; f < len_f; f++) {
        int dst = startf + f;
        if (dst >= frames) break;
        const int16_t *srcp = pcm + (size_t)(off_f + f) * 2;
        mix[dst] += (srcp[0] + srcp[1]) * (0.5f / 32768.0f) * gain;
    }
}

/* 曲の「フルミックス相当」の PCM を float（モノラル合算）で作る。
 * 既存 preview は通常フルミックスの書き出しなので、照合・要所
 * 判定の対象は BGM だけでなくキー音ノートも全て鳴らした
 * （オートプレイ相当の）ミックスにする。サンプルはバンク経由
 * ではなくファイルを直接デコードする（バンクが分割読み込みの
 * 譜面でも生成できる） */
static float *pv_build_bgm_mix(BmsChart *c, int *out_frames)
{
    *out_frames = 0;
    if (c->duration_ms <= 0.0) return NULL;
    if (c->bgm_count <= 0 && c->note_count <= 0) return NULL;
    int frames = (int)(c->duration_ms * SOUND_RATE / 1000.0) + SOUND_RATE;
    float *mix = calloc((size_t)frames, sizeof(float));
    if (!mix) return NULL;
    int16_t **cache = calloc(BMS_MAX_DEFS, sizeof(int16_t *));
    int *cache_frames = calloc(BMS_MAX_DEFS, sizeof(int));
    if (!cache || !cache_frames) {
        free(cache); free(cache_frames); free(mix);
        return NULL;
    }
    float gain = (float)(c->volwav > 0 ? c->volwav : 100) / 100.0f;
    for (int i = 0; i < c->bgm_count; i++) {
        const BmsBgmEvent *e = &c->bgm[i];
        pv_mix_add(mix, frames, c, cache, cache_frames, e->wav,
                   e->time_ms, e->wav_offset_ms, e->wav_end_ms, gain);
    }
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        pv_mix_add(mix, frames, c, cache, cache_frames, n->wav,
                   n->time_ms, n->wav_offset_ms, n->wav_end_ms, gain);
    }
    for (int i = 0; i < BMS_MAX_DEFS; i++) free(cache[i]);
    free(cache);
    free(cache_frames);
    *out_frames = frames;
    return mix;
}

/* hop ごとの RMS 包絡（モノラル float 前提） */
static double *pv_envelope(const float *mix, int frames, int hop, int *out_n)
{
    int n = frames / hop;
    if (n <= 0) { *out_n = 0; return NULL; }
    double *env = malloc(sizeof(double) * (size_t)n);
    if (!env) { *out_n = 0; return NULL; }
    for (int i = 0; i < n; i++) {
        double sq = 0.0;
        const float *p = mix + (size_t)i * hop;
        for (int f = 0; f < hop; f++) sq += (double)p[f] * p[f];
        env[i] = sqrt(sq / hop);
    }
    *out_n = n;
    return env;
}

/* 既存 preview ファイルを探す: #PREVIEW / bmson preview_music を
 * 優先し、無ければフォルダ内の preview* ファイル（beatoraja の
 * 自動発見と同じ規則）。見つかれば out にフルパスを書いて 1 */
static int pv_find_preview_file(BmsChart *c, char *out, size_t out_size)
{
    if (c->preview[0]) {
        snprintf(out, out_size, "%s/%s", c->dir, c->preview);
        if (file_exists(out)) return 1;
    }
    DIR *dp = opendir(c->dir);
    if (!dp) return 0;
    struct dirent *de;
    int found = 0;
    while ((de = readdir(dp)) != NULL) {
        const char *name = de->d_name;
        if (strncasecmp(name, "preview", 7) != 0) continue;
        const char *dot = strrchr(name, '.');
        if (!dot) continue;
        if (strcasecmp(dot, ".wav") != 0 && strcasecmp(dot, ".ogg") != 0 &&
            strcasecmp(dot, ".mp3") != 0)
            continue;
        snprintf(out, out_size, "%s/%s", c->dir, name);
        found = 1;
        break;
    }
    closedir(dp);
    return found;
}

/* 2つの包絡の Pearson 相関（a の [off, off+len) と b の [0, len)） */
static double pv_corr(const double *a, int off, const double *b, int len)
{
    double ma = 0.0, mb = 0.0;
    for (int i = 0; i < len; i++) { ma += a[off + i]; mb += b[i]; }
    ma /= len; mb /= len;
    double sa = 0.0, sb = 0.0, sab = 0.0;
    for (int i = 0; i < len; i++) {
        double da = a[off + i] - ma, db = b[i] - mb;
        sa += da * da; sb += db * db; sab += da * db;
    }
    if (sa <= 1e-12 || sb <= 1e-12) return 0.0;
    return sab / sqrt(sa * sb);
}

/* 要所判定: 1秒包絡で「エネルギー × 繰り返し」を最大化する
 * PV_WIN_MS の窓を選ぶ。繰り返しは pychorus 流の自己類似
 * （時間遅延類似）の簡易版で、窓の包絡と 10〜90 秒ずらした位置の
 * 包絡とのコサイン類似度の最大値。最後に最寄りの小節頭へ吸着
 * させる（音楽的な切れ目に寄せる） */
static double pv_highlight_start(BmsChart *c, const double *env100,
                                 int n100)
{
    int n1 = n100 / 10;                    /* 1秒包絡の個数 */
    int win = (int)(PV_WIN_MS / 1000.0);   /* 15 */
    if (n1 <= win) return 0.0;
    double *e1 = malloc(sizeof(double) * (size_t)n1);
    if (!e1) return 0.0;
    for (int i = 0; i < n1; i++) {
        double sq = 0.0;
        for (int k = 0; k < 10; k++) sq += env100[i * 10 + k] * env100[i * 10 + k];
        e1[i] = sqrt(sq / 10.0);
    }
    double best = -1.0;
    int best_i = 0;
    for (int i = 0; i + win <= n1; i++) {
        double energy = 0.0;
        for (int k = 0; k < win; k++) energy += e1[i + k];
        /* 繰り返し: 前後の位置との包絡コサイン類似度 */
        double rep = 0.0;
        for (int lag = 10; lag <= 90; lag++) {
            int j = i + lag;
            if (j + win > n1) break;
            double da = 0.0, db = 0.0, dab = 0.0;
            for (int k = 0; k < win; k++) {
                da += e1[i + k] * e1[i + k];
                db += e1[j + k] * e1[j + k];
                dab += e1[i + k] * e1[j + k];
            }
            if (da > 1e-12 && db > 1e-12) {
                double cs = dab / sqrt(da * db);
                if (cs > rep) rep = cs;
            }
        }
        double score = energy * (0.65 + 0.35 * rep);
        if (score > best) { best = score; best_i = i; }
    }
    free(e1);
    double start = best_i * 1000.0;
    /* 小節頭へ吸着（窓が曲内に収まる範囲で最寄り） */
    if (c->measure_start_ms && c->measure_count > 0) {
        double limit = c->duration_ms - PV_WIN_MS;
        double bd = 1e18;
        for (int m = 0; m < c->measure_count; m++) {
            double ms = c->measure_start_ms[m];
            if (limit >= 0.0 && ms > limit) continue;
            double d = fabs(ms - start);
            if (d < bd) { bd = d; start = ms; }
        }
    }
    if (start < 0.0) start = 0.0;
    if (start + PV_WIN_MS > c->duration_ms)
        start = c->duration_ms > PV_WIN_MS ? c->duration_ms - PV_WIN_MS : 0.0;
    return start;
}

/* PCM16 ステレオ WAV の書き出し */
static int pv_write_wav(const char *path, const float *mix, int frames)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return 0;
    unsigned char hdr[44];
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, "RIFF", 4);
    unsigned int data_bytes = (unsigned int)frames * 4u;
    unsigned int riff = data_bytes + 36u;
    memcpy(hdr + 4, &riff, 4);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    unsigned int fmt_len = 16, fmt_tag = 1, ch = 2, rate = SOUND_RATE;
    unsigned int byterate = SOUND_RATE * 4, block = 4, bits = 16;
    memcpy(hdr + 16, &fmt_len, 4);
    memcpy(hdr + 20, &fmt_tag, 2);
    memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &rate, 4);
    memcpy(hdr + 28, &byterate, 4);
    memcpy(hdr + 32, &block, 2);
    memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &data_bytes, 4);
    fwrite(hdr, 1, 44, fp);
    for (int i = 0; i < frames; i++) {
        double v = mix[i];
        if (v > 1.0) v = 1.0;
        if (v < -1.0) v = -1.0;
        short s = (short)(v * 32767.0);
        fwrite(&s, 2, 1, fp);
        fwrite(&s, 2, 1, fp);   /* モノラル合算を両 ch へ */
    }
    fclose(fp);
    return 1;
}

static __thread char g_pv_audio_path[1400];

/* 同期ウィンドウを計算する（結果は previews/<key>.meta に
 * キャッシュする）。成功で 1 */
/* 負キャッシュ（source=0 のメタ）の再検証用プローブ。
 * メタのキーは譜面ファイルの mtime/サイズだけで、参照サウンドの
 * 有無は入っていない。そのため、音源ファイルの補完や親フォルダ
 * 解決の改善が後から入っても負キャッシュが残り続け、プレビューが
 * 永久に作られなかった（2026-12-08 実測: extracted 配下12譜面と
 * sabun 18譜面）。ここでは「BGM／ノートが参照するサウンドのうち
 * 1つでも、ミックスと同じ解決規則で実ファイルに届くか」だけを
 * 軽く確認し、届くなら負キャッシュを信用せず再計算させる。
 * 既存 preview ファイルがある場合も再計算に倒す（ピーク判定は
 * 再計算側が担う） */
static int pv_sounds_available_uncached(const char *chart_path)
{
    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) return 0;
    char pv_file[1400];
    int avail = pv_find_preview_file(c, pv_file, sizeof pv_file);
    if (!avail) {
        unsigned char seen[BMS_MAX_DEFS];
        memset(seen, 0, sizeof seen);
        for (int k = 0; k < 2 && !avail; k++) {
            int n = (k == 0) ? c->bgm_count : c->note_count;
            for (int i = 0; i < n && !avail; i++) {
                int id = (k == 0) ? c->bgm[i].wav : c->notes[i].wav;
                if (id < 0 || id >= BMS_MAX_DEFS || seen[id]) continue;
                seen[id] = 1;
                const char *name = c->wav_name[id];
                if (!name || !name[0]) continue;
                char path[1400];
                pv_sound_path(c, name, path, sizeof path);
                if (file_exists(path)) { avail = 1; break; }
                /* デコーダ側の .wav/.ogg 差し替えも存在扱いにする */
                char alt[1400];
                snprintf(alt, sizeof alt, "%s", path);
                char *dot = strrchr(alt, '.');
                if (dot) {
                    if (strcasecmp(dot, ".wav") == 0)
                        strcpy(dot, ".ogg");
                    else if (strcasecmp(dot, ".ogg") == 0)
                        strcpy(dot, ".wav");
                    else
                        dot = NULL;
                    if (dot && file_exists(alt)) avail = 1;
                }
            }
        }
    }
    bms_free(c);
    return avail;
}

/* pv_sounds_available のプロセス内メモ（2026-12-10 最適化）。
 * 本体のプローブは譜面のフルパースを伴うため、負キャッシュ曲では
 * 起動時の全曲ウォークとホバー解決のたびに同じパースが繰り返され
 * ていた。譜面ファイルの (mtime, サイズ) が変わらない間は結果を
 * 再利用する。ファイルが差し替わればキーが変わり、再プローブする */
#define PV_AVAIL_MEMO_N 256
static struct {
    char path[1400];
    long long mtime;
    long long size;
    int avail;
    int used;
} g_pv_avail_memo[PV_AVAIL_MEMO_N];
static int g_pv_avail_memo_next = 0;
static pthread_mutex_t g_pv_avail_memo_lock = PTHREAD_MUTEX_INITIALIZER;

static int pv_sounds_available(const char *chart_path)
{
    struct stat st;
    if (!chart_path || stat(chart_path, &st) != 0)
        return pv_sounds_available_uncached(chart_path);
    long long mt = (long long)st.st_mtime;
    long long sz = (long long)st.st_size;
    pthread_mutex_lock(&g_pv_avail_memo_lock);
    for (int i = 0; i < PV_AVAIL_MEMO_N; i++) {
        if (g_pv_avail_memo[i].used &&
            g_pv_avail_memo[i].mtime == mt &&
            g_pv_avail_memo[i].size == sz &&
            strcmp(g_pv_avail_memo[i].path, chart_path) == 0) {
            int a = g_pv_avail_memo[i].avail;
            pthread_mutex_unlock(&g_pv_avail_memo_lock);
            return a;
        }
    }
    pthread_mutex_unlock(&g_pv_avail_memo_lock);
    int avail = pv_sounds_available_uncached(chart_path);
    pthread_mutex_lock(&g_pv_avail_memo_lock);
    int slot = g_pv_avail_memo_next;
    g_pv_avail_memo_next = (g_pv_avail_memo_next + 1) % PV_AVAIL_MEMO_N;
    snprintf(g_pv_avail_memo[slot].path,
             sizeof(g_pv_avail_memo[slot].path), "%s", chart_path);
    g_pv_avail_memo[slot].mtime = mt;
    g_pv_avail_memo[slot].size = sz;
    g_pv_avail_memo[slot].avail = avail;
    g_pv_avail_memo[slot].used = 1;
    pthread_mutex_unlock(&g_pv_avail_memo_lock);
    return avail;
}

static int pv_compute_window(const char *chart_path, const char *cache_dir,
                             PvWindow *w)
{
    memset(w, 0, sizeof *w);
    if (!chart_path || !cache_dir) return 0;
    char dir[1200];
    make_subdir(cache_dir, "previews", dir, sizeof dir);
    unsigned long long key = cache_key(chart_path);
    char meta_path[1400];
    snprintf(meta_path, sizeof meta_path, "%s/%016llx.meta", dir, key);
    FILE *mf = fopen(meta_path, "r");
    if (mf) {
        char line[1600];
        int ok = 0;
        /* source=2 の生成 WAV が「実音あり」と確認済みか。
         * 確認済みなら下の全デコードピーク判定を省く（最適化。
         * 2026-12-10: 従来は起動時の全曲ウォークとホバーの
         * たびに生成 WAV を丸ごとデコードしていた） */
        int peakok = 0;
        while (fgets(line, sizeof line, mf)) {
            if (sscanf(line, "start=%lf", &w->start_ms) == 1) ok = 1;
            else if (sscanf(line, "len=%lf", &w->len_ms) == 1) { }
            else if (sscanf(line, "source=%d", &w->source) == 1) { }
            else if (sscanf(line, "corr=%lf", &w->match_corr) == 1) { }
            else if (sscanf(line, "peakok=%d", &peakok) == 1) { }
            else if (strncmp(line, "audio=", 6) == 0) {
                snprintf(w->audio_path, sizeof w->audio_path, "%s",
                         line + 6);
                size_t l = strlen(w->audio_path);
                while (l > 0 && (w->audio_path[l - 1] == '\n' ||
                                 w->audio_path[l - 1] == '\r'))
                    w->audio_path[--l] = '\0';
            }
        }
        fclose(mf);
        if (ok && w->source == 0) {
            /* 負キャッシュ: プレビューを作れないことが確定済み。
             * ただしキーには参照サウンドの有無が入っていないため、
             * 音源の補完・解決規則の改善で事情が変わっていたら
             * 信用せず、この先の再計算へ進む */
            if (!pv_sounds_available(chart_path)) return 0;
        }
        if (ok && w->audio_path[0] && file_exists(w->audio_path)) {
            if (w->source == 2 && !peakok) {
                /* 旧バージョンが作った無音 WAV が残っている
                 * ことがある（参照サウンド全欠落の曲）。
                 * 実音が無ければ負キャッシュへ変換して返す。
                 * 実音を確認できたら peakok=1 をメタへ残し、
                 * 次回からはこの全デコードを省く */
                int16_t *ppcm = NULL;
                int pframes = 0;
                if (sound_decode_file(w->audio_path, &ppcm, &pframes) &&
                    pframes > 0) {
                    int ppeak = 0;
                    for (int i = 0; i < pframes * 2; i++) {
                        int v = ppcm[i];
                        if (v < 0) v = -v;
                        if (v > ppeak) ppeak = v;
                    }
                    free(ppcm);
                    if (ppeak > 0) {
                        mf = fopen(meta_path, "w");
                        if (mf) {
                            fprintf(mf, "start=%.1f\nlen=%.1f\n"
                                    "source=%d\ncorr=%.3f\n"
                                    "audio=%s\npeakok=1\n",
                                    w->start_ms, w->len_ms, w->source,
                                    w->match_corr, w->audio_path);
                            fclose(mf);
                        }
                    }
                    if (ppeak <= 0) {
                        if (pv_sounds_available(chart_path)) {
                            /* 無音だった頃の生成物。音源が復活して
                             * いるなら生成 WAV とメタを捨てて
                             * 再計算へ進む */
                            remove(w->audio_path);
                            remove(meta_path);
                            goto pv_recompute;
                        }
                        remove(w->audio_path);
                        mf = fopen(meta_path, "w");
                        if (mf) {
                            fprintf(mf, "start=0\nlen=0\nsource=0\n"
                                    "corr=0\naudio=\n");
                            fclose(mf);
                        }
                        return 0;
                    }
                } else {
                    free(ppcm);
                }
            }
            w->valid = 1;
            return 1;
        }
    }

pv_recompute:;
    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) return 0;

    char pv_file[1400];
    int has_pv = pv_find_preview_file(c, pv_file, sizeof pv_file);

    int mix_frames = 0;
    float *mix = pv_build_bgm_mix(c, &mix_frames);
    if (!mix) { bms_free(c); return 0; }
    int n100 = 0;
    double *env = pv_envelope(mix, mix_frames, SOUND_RATE / 10, &n100);
    if (!env) { free(mix); bms_free(c); return 0; }

    /* ミックスのピーク。参照サウンドが全て欠落していると
     * ミックスは完全な無音になる（メディアを取り除かれた
     * 譜面フォルダ等。2026-12-07 実測: BOF22 のコピーは
     * 音声ファイルが1つも無く、生成プレビューが無音だった）。
     * 無音を「生成成功」として返すとホバーで無音が再生される
     * だけなので、preview ファイル自体に実音がある場合を除き
     * 失敗とし、負キャッシュ（source=0 のメタ）を残す */
    double mix_peak = 0.0;
    for (int i = 0; i < mix_frames; i++) {
        double a = fabs((double)mix[i]);
        if (a > mix_peak) mix_peak = a;
    }
    if (mix_peak <= 0.0) {
        int done = 0;
        if (has_pv) {
            int16_t *ppcm = NULL;
            int pframes = 0;
            if (sound_decode_file(pv_file, &ppcm, &pframes) &&
                pframes > 0) {
                int ppeak = 0;
                for (int i = 0; i < pframes * 2; i++) {
                    int v = ppcm[i];
                    if (v < 0) v = -v;
                    if (v > ppeak) ppeak = v;
                }
                if (ppeak > 0) {
                    /* 照合先のミックスが無いので開始位置は 0。
                     * preview ファイルをそのまま使う */
                    w->source = 1;
                    w->start_ms = 0.0;
                    w->len_ms = pframes * 1000.0 / SOUND_RATE;
                    w->match_corr = 0.0;
                    snprintf(w->audio_path, sizeof w->audio_path,
                             "%s", pv_file);
                    done = 1;
                }
            }
            free(ppcm);
        }
        free(env);
        free(mix);
        bms_free(c);
        if (!done) {
            mf = fopen(meta_path, "w");
            if (mf) {
                fprintf(mf, "start=0\nlen=0\nsource=0\ncorr=0\naudio=\n");
                fclose(mf);
            }
            return 0;
        }
        mf = fopen(meta_path, "w");
        if (mf) {
            fprintf(mf, "start=%.1f\nlen=%.1f\nsource=%d\ncorr=%.3f\n"
                    "audio=%s\n",
                    w->start_ms, w->len_ms, w->source, w->match_corr,
                    w->audio_path);
            fclose(mf);
        }
        w->valid = 1;
        return 1;
    }

    int resolved = 0;
    if (has_pv) {
        int16_t *ppcm = NULL;
        int pframes = 0;
        if (sound_decode_file(pv_file, &ppcm, &pframes) && pframes > 0) {
            /* preview の包絡をモノラル化して作る */
            float *pmix = malloc(sizeof(float) * (size_t)pframes);
            if (pmix) {
                for (int i = 0; i < pframes; i++)
                    pmix[i] = (ppcm[i * 2] + ppcm[i * 2 + 1]) * (0.5f / 32768.0f);
                int np = 0;
                double *penv = pv_envelope(pmix, pframes, SOUND_RATE / 10, &np);
                if (penv && np >= 5 && n100 > np) {
                    double best = -1.0;
                    int best_off = 0;
                    for (int off = 0; off + np <= n100; off++) {
                        double cr = pv_corr(env, off, penv, np);
                        if (cr > best) { best = cr; best_off = off; }
                    }
                    if (best >= 0.55) {
                        w->source = 1;
                        w->start_ms = best_off * 100.0;
                        w->len_ms = pframes * 1000.0 / SOUND_RATE;
                        w->match_corr = best;
                        snprintf(w->audio_path, sizeof w->audio_path,
                                 "%s", pv_file);
                        resolved = 1;
                    }
                }
                free(penv);
                free(pmix);
            }
            free(ppcm);
        }
    }
    if (!resolved) {
        /* 自動生成: 要所 15 秒を切り出して WAV 化する */
        double start = pv_highlight_start(c, env, n100);
        double len = PV_WIN_MS;
        if (start + len > c->duration_ms)
            len = c->duration_ms - start;
        if (len < 1000.0) { free(env); free(mix); bms_free(c); return 0; }
        char wav_path[1400];
        snprintf(wav_path, sizeof wav_path, "%s/%016llx.wav", dir, key);
        int sf = (int)(start * SOUND_RATE / 1000.0);
        int lf = (int)(len * SOUND_RATE / 1000.0);
        if (sf + lf > mix_frames) lf = mix_frames - sf;
        if (lf <= 0 || !pv_write_wav(wav_path, mix + sf, lf)) {
            free(env); free(mix); bms_free(c);
            return 0;
        }
        w->source = 2;
        w->start_ms = start;
        w->len_ms = len;
        w->match_corr = 0.0;
        snprintf(w->audio_path, sizeof w->audio_path, "%s", wav_path);
    }
    free(env);
    free(mix);
    bms_free(c);

    mf = fopen(meta_path, "w");
    if (mf) {
        fprintf(mf, "start=%.1f\nlen=%.1f\nsource=%d\ncorr=%.3f\naudio=%s\n",
                w->start_ms, w->len_ms, w->source, w->match_corr,
                w->audio_path);
        fclose(mf);
    }
    w->valid = 1;
    return 1;
}

int fuekey169_preview_info(const char *chart_path, const char *cache_dir,
                           FuekeyPreviewInfo *out)
{
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    PvWindow w;
    if (!pv_compute_window(chart_path, cache_dir, &w)) return 0;
    out->window_start_ms = w.start_ms;
    out->window_len_ms = w.len_ms;
    out->source = w.source;
    out->match_corr = w.match_corr;
    return 1;
}

/* int16 ステレオ PCM をそのまま WAV に書く（pv_write_wav の
 * ステレオ版。既存 preview のデコード済みコピー用） */
static int pv_write_wav16(const char *path, const int16_t *pcm, int frames)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return 0;
    unsigned char hdr[44];
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, "RIFF", 4);
    unsigned int data_bytes = (unsigned int)frames * 4u;
    unsigned int riff = data_bytes + 36u;
    memcpy(hdr + 4, &riff, 4);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    unsigned int fmt_len = 16, fmt_tag = 1, ch = 2, rate = SOUND_RATE;
    unsigned int byte_rate = rate * 4u, block = 4, bits = 16;
    memcpy(hdr + 16, &fmt_len, 4);
    memcpy(hdr + 20, &fmt_tag, 2);
    memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &rate, 4);
    memcpy(hdr + 28, &byte_rate, 4);
    memcpy(hdr + 32, &block, 2);
    memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &data_bytes, 4);
    fwrite(hdr, 1, 44, fp);
    fwrite(pcm, 2, (size_t)frames * 2, fp);
    fclose(fp);
    return 1;
}

/* AVAudioPlayer が直接再生できる拡張子かどうか */
static int pv_ext_playable(const char *path)
{
    static const char *exts[] = {
        ".wav", ".mp3", ".m4a", ".aac", ".aif", ".aiff", ".caf", NULL
    };
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    for (int i = 0; exts[i]; i++)
        if (strcasecmp(dot, exts[i]) == 0) return 1;
    return 0;
}

const char *fuekey169_preview_audio(const char *chart_path,
                                    const char *cache_dir)
{
    PvWindow w;
    if (!pv_compute_window(chart_path, cache_dir, &w)) return NULL;
    const char *result = w.audio_path;
    /* 既存 preview が .ogg 等だと AVAudioPlayer が開けない
     * （macOS は Ogg Vorbis 非対応で play が無言で失敗する。
     * 2026-12-07 ホバー音声が鳴らない一因）。デコードして
     * WAV コピーをキャッシュし、そちらを返す */
    if (w.source == 1 && !pv_ext_playable(w.audio_path)) {
        char dir[1200];
        make_subdir(cache_dir, "previews", dir, sizeof dir);
        char alt[1400];
        snprintf(alt, sizeof alt, "%s/%016llx_pv.wav", dir,
                 cache_key(chart_path));
        if (file_exists(alt)) {
            result = alt;
        } else {
            int16_t *pcm = NULL;
            int frames = 0;
            if (sound_decode_file(w.audio_path, &pcm, &frames) &&
                frames > 0 && pv_write_wav16(alt, pcm, frames))
                result = alt;
            free(pcm);
        }
    }
    snprintf(g_pv_audio_path, sizeof g_pv_audio_path, "%s", result);
    return g_pv_audio_path;
}

/* ---- プレビュー GIF: 土台 BGA（静止画・動画）を統一的に扱う ---- */
/* 本人指示（2026-12-07 19:02）: 動画 BGA の曲も GIF を作ること。
 * あわせて、サムネイルが無い曲向けに GIF の代表フレームから
 * サムネイル（480x270 PNG）もここで作る */

/* GIF 由来サムネイルのパス（thumbs/<キャッシュキー>_gif.png） */
static void pv_gif_thumb_path(const char *chart_path,
                              const char *cache_dir,
                              char *out, size_t out_size)
{
    char dir[1200];
    make_subdir(cache_dir, "thumbs", dir, sizeof dir);
    snprintf(out, out_size, "%s/%016llx_gif.png", dir,
             cache_key(chart_path));
}

/* フレーム列から代表フレームを選び、TH_W x TH_H の PNG で書く。
 * 代表は「時間中央に近く、真っ黒／真っ白でなく、絵の情報量
 * （輝度の標準偏差）がある程度ある」フレーム。どれも条件を
 * 満たさなければ時間中央のフレームにする */
static int pv_write_gif_thumb(const unsigned char *frames,
                              const int *delay_cs, int nf,
                              const char *out_path)
{
    if (nf < 1) return 0;
    double total = 0.0;
    for (int i = 0; i < nf; i++) total += delay_cs[i];
    double half = total / 2.0;
    int pick = -1, mid = 0;
    double pick_dist = 1e30, mid_dist = 1e30;
    double acc = 0.0;
    for (int i = 0; i < nf; i++) {
        const unsigned char *fr = frames + (size_t)i * PV_W * PV_H * 3;
        double mid_t = acc + delay_cs[i] / 2.0;
        acc += delay_cs[i];
        double d = fabs(mid_t - half);
        if (d < mid_dist) { mid_dist = d; mid = i; }
        double mean = 0.0;
        long cnt = 0;
        for (int p = 0; p < PV_W * PV_H; p += 4) {
            mean += 0.299 * fr[p * 3] + 0.587 * fr[p * 3 + 1]
                  + 0.114 * fr[p * 3 + 2];
            cnt++;
        }
        mean /= (double)cnt;
        double var = 0.0;
        for (int p = 0; p < PV_W * PV_H; p += 4) {
            double y = 0.299 * fr[p * 3] + 0.587 * fr[p * 3 + 1]
                     + 0.114 * fr[p * 3 + 2];
            var += (y - mean) * (y - mean);
        }
        double sd = sqrt(var / (double)cnt);
        if (mean >= 10.0 && mean <= 245.0 && sd >= 10.0 && d < pick_dist) {
            pick_dist = d;
            pick = i;
        }
    }
    if (pick < 0) pick = mid;
    unsigned char *buf = malloc((size_t)TH_W * TH_H * 3);
    if (!buf) return 0;
    resize_fill(frames + (size_t)pick * PV_W * PV_H * 3, PV_W, PV_H,
                buf, TH_W, TH_H);
    int ok = stbi_write_png(out_path, TH_W, TH_H, 3, buf, TH_W * 3) != 0;
    free(buf);
    return ok;
}

/* 動画 BGA のオープンハンドル（bmp 単位でキャッシュする） */
typedef struct {
    int bmp;
    Movie *mv;
    SDL_Surface *surf;          /* 動画の原生寸法（RGBA32） */
    unsigned char *native_rgb;  /* 原生寸法の RGB 変換バッファ */
    int broken;
} PvMovie;

static int pv_movie_get(PvMovie *cache, int *n, int cap, BmsChart *c,
                        int bmp, PvMovie **out)
{
    for (int i = 0; i < *n; i++)
        if (cache[i].bmp == bmp) {
            *out = &cache[i];
            return !cache[i].broken;
        }
    if (*n >= cap) return 0;   /* 同時に開く動画の上限 */
    PvMovie *pm = &cache[(*n)++];
    memset(pm, 0, sizeof *pm);
    pm->bmp = bmp;
    pm->broken = 1;
    const char *name = c->bmp_name[bmp];
    if (!name || !name[0]) return 0;
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", c->dir, name);
    /* アプリの BGA 再生と同じ解決（アップスケール済み mp4 を
     * 優先し、開けなければ原素材へフォールバック） */
    pm->mv = movie_open_bga(path, NULL, 0, NULL);
    if (!pm->mv) return 0;
    int w = movie_width(pm->mv), h = movie_height(pm->mv);
    if (w < 1 || h < 1) return 0;
    pm->surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32,
                                              SDL_PIXELFORMAT_RGBA32);
    pm->native_rgb = malloc((size_t)w * h * 3);
    if (!pm->surf || !pm->native_rgb) return 0;
    pm->broken = 0;
    *out = pm;
    return 1;
}

/* 動画の rel_ms（イベント起点）時点のフレームを PV_W x PV_H の
 * RGB へ変換して out へ書く。提示済みフレームが無い場合は 0 */
static int pv_movie_frame(PvMovie *pm, double rel_ms, unsigned char *out)
{
    int r = movie_frame_at(pm->mv, rel_ms, pm->surf);
    if (r < 0 && movie_presented_ms(pm->mv) < 0.0) return 0;
    int w = movie_width(pm->mv), h = movie_height(pm->mv);
    const unsigned char *px = (const unsigned char *)pm->surf->pixels;
    int pitch = pm->surf->pitch;
    for (int y = 0; y < h; y++) {
        const unsigned char *row = px + (size_t)y * pitch;
        unsigned char *dst = pm->native_rgb + (size_t)y * w * 3;
        for (int x = 0; x < w; x++) {
            dst[x * 3 + 0] = row[x * 4 + 0];
            dst[x * 3 + 1] = row[x * 4 + 1];
            dst[x * 3 + 2] = row[x * 4 + 2];
        }
    }
    resize_fill(pm->native_rgb, w, h, out, PV_W, PV_H);
    return 1;
}

typedef struct { double t; int bmp; int seq; } PvEv;

static int pv_ev_cmp(const void *a, const void *b)
{
    const PvEv *ea = (const PvEv *)a, *eb = (const PvEv *)b;
    if (ea->t < eb->t) return -1;
    if (ea->t > eb->t) return 1;
    return ea->seq - eb->seq;
}

/* GIF 生成不可の負キャッシュ（previews/<key>.nogif）。
 * 素材欠落など決定的な理由で作れない曲は、ホバーのたび・
 * 起動時の全曲生成のたびに生成を試みて失敗し、共有の直列
 * キューを塞いでいた（2026-12-07「preview が流れない」の
 * 一因）。キーには譜面ファイルの mtime/サイズが入るため、
 * 譜面が差し替われば自動的に無効になる */
static void pv_gif_mark_ng(const char *dir, unsigned long long key)
{
    char mp[1400];
    snprintf(mp, sizeof mp, "%s/%016llx.nogif", dir, key);
    FILE *fp = fopen(mp, "w");
    if (fp) fclose(fp);
}

static int pv_gif_is_ng(const char *dir, unsigned long long key)
{
    char mp[1400];
    snprintf(mp, sizeof mp, "%s/%016llx.nogif", dir, key);
    return file_exists(mp);
}

/* GIF 生成不可の負キャッシュを取り消す。動画BGAの自動変換
 * （CoreVideoConvert）が成功した譜面は、変換前に「素材が読めない」
 * として .nogif が付いていることがあるため、変換側から呼んで
 * 次回の生成をやり直せるようにする。消せたら（無くても）1 */
int fuekey169_preview_clear_ng(const char *chart_path,
                               const char *cache_dir)
{
    if (!chart_path || !cache_dir) return 0;
    char dir[1200];
    make_subdir(cache_dir, "previews", dir, sizeof dir);
    char mp[1400];
    snprintf(mp, sizeof mp, "%s/%016llx.nogif", dir,
             cache_key(chart_path));
    remove(mp);
    return 1;
}

/* 土台 BGA イベントが実在ファイルを参照しているか。
 * fuekey169_preview_gif の evs 収集と同じ条件（kind == BASE かつ
 * ファイルが実在）で判定する。曲名ロゴサムネイル（Swift 側の
 * CoreLogo）の対象曲の切り分け専用で、生成自体は行わない */
/* 読み込み済み譜面に対する同じ判定（genbga JSON と共用） */
static int chart_has_base_bga_loaded(const BmsChart *c)
{
    for (int i = 0; i < c->bga_count; i++) {
        if (c->bga[i].kind != BMS_BGA_BASE) continue;
        const char *name = c->bmp_name[c->bga[i].bmp];
        if (!name || !name[0]) continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        if (file_exists(path)) return 1;
    }
    return 0;
}

int fuekey169_chart_has_base_bga(const char *chart_path)
{
    if (!chart_path) return 0;
    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) return 0;
    int found = chart_has_base_bga_loaded(c);
    bms_free(c);
    return found;
}

/* ------------------------------------------------------------------ */
/* 生成映像用 構造データ JSON（fuekey169_chart_genbga_json）            */
/*                                                                    */
/* BGA 無し譜面へ生成映像をライブ注入する機能（config の gen_bga）   */
/* の生成側（シェル）へ渡す譜面構造。推定は小節ごとの発音密度         */
/* （notes＋bgm。同時押しは時刻で重複除去した打数を主に、同時押し     */
/* の追加分は半分の重み）から行う:                                    */
/*   sections: 4小節グリッド上の境界候補から、前後4小節の平均密度     */
/*     の落差が大きい点と「空小節明け」を選び、最低8小節間隔で        */
/*     5〜10区間目安。候補が足りない単調な譜面は大きな空白区間を       */
/*     等間隔に割るフォールバック。label は区間平均密度が近い         */
/*     （比 0.8〜1.25）区間同士で再利用する                          */
/*   rhythm.nokick: 直前4小節平均の30%以下へ急落した2小節以上の       */
/*     区間。trend は区間後に密度が戻れば "rise"、そうでなければ      */
/*     "decay"                                                        */
/*   rhythm.rolls: セクション境界直前1〜2小節に限定し、16分相当       */
/*     （per=4）／8分相当（per=2）以下の発音間隔が連続する区間。      */
/*     beat/len は拍単位で、拍子は4/4前提の近似（1小節=4拍換算。      */
/*     小節長変更・BPM変更は measure_start_ms に織り込み済み）         */
/*   groups: 同じ label・同じ長さのセクションが複数あれば開始小節     */
/*     一覧（loop 検出は省略）                                        */
/* 密度は「1小節あたり発音数」で正規化し、小節長が極端に短い場合     */
/* （中央値の半分未満）だけ時間密度で補正する                         */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t len, cap;
    int    oom;
} GbStr;

static void gb_putn(GbStr *s, const char *p, size_t n)
{
    if (s->oom) return;
    if (s->len + n + 1 > s->cap) {
        size_t cap = s->cap ? s->cap : 4096;
        while (cap < s->len + n + 1) cap *= 2;
        char *nb = realloc(s->buf, cap);
        if (!nb) { s->oom = 1; return; }
        s->buf = nb;
        s->cap = cap;
    }
    memcpy(s->buf + s->len, p, n);
    s->len += n;
    s->buf[s->len] = '\0';
}

static void gb_puts(GbStr *s, const char *p)
{
    gb_putn(s, p, strlen(p));
}

static void gb_printf(GbStr *s, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    gb_puts(s, tmp);
}

/* JSON 文字列（引用符込み）。UTF-8 バイト列はそのまま通す */
static void gb_json_string(GbStr *s, const char *p)
{
    gb_puts(s, "\"");
    for (const unsigned char *u = (const unsigned char *)p; *u; u++) {
        switch (*u) {
        case '"':  gb_puts(s, "\\\""); break;
        case '\\': gb_puts(s, "\\\\"); break;
        case '\n': gb_puts(s, "\\n"); break;
        case '\r': gb_puts(s, "\\r"); break;
        case '\t': gb_puts(s, "\\t"); break;
        default:
            if (*u < 0x20) gb_printf(s, "\\u%04x", *u);
            else gb_putn(s, (const char *)u, 1);
            break;
        }
    }
    gb_puts(s, "\"");
}

/* JSON 数値。整数に近ければ整数、そうでなければ小数3桁まで
 * （末尾の 0 は落とす） */
static void gb_number(GbStr *s, double v)
{
    double r = floor(v + 0.5);
    if (fabs(v - r) < 1e-9) {
        gb_printf(s, "%lld", (long long)r);
        return;
    }
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%.3f", v);
    size_t n = strlen(tmp);
    while (n > 0 && tmp[n - 1] == '0') tmp[--n] = '\0';
    if (n > 0 && tmp[n - 1] == '.') tmp[--n] = '\0';
    gb_puts(s, tmp);
}

static int gb_double_cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static int gb_int_cmp(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

/* 時刻 t が属する小節（measure_start_ms の二分探索）。
 * 範囲外は 0..M-1 に丸める */
static int gb_measure_at(const BmsChart *c, double t)
{
    int lo = 0, hi = c->measure_count - 1;
    if (hi < 0) return 0;
    while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2;
        if (c->measure_start_ms[mid] <= t) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

static double gb_avg(const double *dens, int from, int to)
{
    if (to <= from) return 0.0;
    double sum = 0.0;
    for (int i = from; i < to; i++) sum += dens[i];
    return sum / (double)(to - from);
}

typedef struct { int start, len, label; double avg; } GbSection;
typedef struct { int start, len, rise; } GbNokick;
typedef struct { double beat, len; int per; } GbRoll;

/* セクション推定。bounds（境界小節）から sections を作って
 * 件数を返す。sections は呼び出し側が M/8+2 件分確保すること */
static int gb_estimate_sections(const double *dens, int m_count,
                                double mean, GbSection *sections)
{
    if (m_count <= 0) return 0;
    int *bounds = malloc(sizeof(int) * (size_t)(m_count / 8 + 2));
    if (!bounds) return 0;
    int nb = 0;

    if (m_count >= 16) {
        int desired = (m_count + 5) / 10;      /* 5〜10区間目安 */
        if (desired < 2) desired = 2;
        if (desired > 10) desired = 10;
        if (desired > m_count / 8) desired = m_count / 8;

        /* 境界候補: 4小節グリッド上、両端から8小節以上 */
        typedef struct { int b; double score; } Cand;
        int ncand = 0;
        Cand *cands = malloc(sizeof(Cand) * (size_t)(m_count / 4 + 1));
        if (cands) {
            for (int b = 8; b <= m_count - 8; b += 4) {
                double before = gb_avg(dens, b - 4, b);
                double after = gb_avg(dens, b, b + 4);
                double score = fabs(after - before) / (mean + 1e-9);
                /* 空小節明け（直前がほぼ無音で、明けて密度が
                 * 戻る）は強い境界として加点する */
                if (dens[b - 1] <= 0.05 * mean &&
                    after >= 0.5 * mean)
                    score += 1.0;
                cands[ncand].b = b;
                cands[ncand].score = score;
                ncand++;
            }
            /* スコア降順に貪欲選択（最低8小節間隔） */
            for (int i = 0; i < ncand; i++)
                for (int j = i + 1; j < ncand; j++)
                    if (cands[j].score > cands[i].score) {
                        Cand t = cands[i]; cands[i] = cands[j];
                        cands[j] = t;
                    }
            for (int i = 0; i < ncand && nb < desired - 1; i++) {
                if (cands[i].score < 0.30) break;
                int ok = 1;
                for (int k = 0; k < nb; k++)
                    if (abs(cands[i].b - bounds[k]) < 8) ok = 0;
                if (ok) bounds[nb++] = cands[i].b;
            }
            free(cands);
        }
        /* 単調な譜面／候補不足のフォールバック: 最も大きな
         * 空白区間を等間隔に割って区間数を補う */
        while (nb < desired - 1) {
            qsort(bounds, (size_t)nb, sizeof(int), gb_int_cmp);
            int best_lo = 0, best_hi = m_count, best_gap = 0;
            int prev = 0;
            for (int k = 0; k <= nb; k++) {
                int cur = k < nb ? bounds[k] : m_count;
                if (cur - prev > best_gap) {
                    best_gap = cur - prev;
                    best_lo = prev;
                    best_hi = cur;
                }
                prev = cur;
            }
            if (best_gap < 16) break;
            int mid = (best_lo + best_hi) / 2;
            int split = (mid + 2) / 4 * 4;   /* 4小節グリッドへ */
            if (split < best_lo + 8) split = best_lo + 8;
            if (split > best_hi - 8) split = best_hi - 8;
            split = split / 4 * 4;
            if (split < best_lo + 8 || split > best_hi - 8) break;
            bounds[nb++] = split;
        }
    }
    qsort(bounds, (size_t)nb, sizeof(int), gb_int_cmp);

    int ns = 0;
    int prev = 0;
    for (int k = 0; k <= nb; k++) {
        int cur = k < nb ? bounds[k] : m_count;
        sections[ns].start = prev;
        sections[ns].len = cur - prev;
        sections[ns].avg = gb_avg(dens, prev, cur);
        sections[ns].label = -1;
        ns++;
        prev = cur;
    }
    free(bounds);

    /* label: 平均密度が近い（比 0.8〜1.25）区間同士で再利用 */
    double reps[16];
    int nrep = 0;
    for (int i = 0; i < ns; i++) {
        int label = -1;
        for (int r = 0; r < nrep; r++) {
            double a = sections[i].avg, b = reps[r];
            if (a <= 0.05 * mean && b <= 0.05 * mean) { label = r; break; }
            if (b > 0.0) {
                double ratio = a / b;
                if (ratio >= 0.8 && ratio <= 1.25) { label = r; break; }
            }
        }
        if (label < 0 && nrep < 16) {
            label = nrep;
            reps[nrep++] = sections[i].avg;
        }
        sections[i].label = label < 0 ? 0 : label;
    }
    return ns;
}

/* nokick（密度急落区間）推定。件数を返す（最大 max 件） */
static int gb_estimate_nokick(const double *dens, int m_count,
                              double mean, GbNokick *out, int max)
{
    int n = 0;
    for (int m = 4; m < m_count && n < max; m++) {
        double ref = gb_avg(dens, m - 4, m);
        if (ref < 0.4 * mean) continue;      /* 元々静かな所は対象外 */
        if (dens[m] > 0.3 * ref) continue;
        int e = m;
        while (e < m_count && dens[e] <= 0.3 * ref) e++;
        if (e - m < 2) continue;             /* 2小節以上のみ */
        double run_avg = gb_avg(dens, m, e);
        int rise = 0;
        if (e < m_count) {
            int to = e + 4 < m_count ? e + 4 : m_count;
            double next = gb_avg(dens, e, to);
            if (next >= 0.8 * ref ||
                (next >= 0.4 * ref && next > 1.5 * run_avg))
                rise = 1;
        }
        out[n].start = m;
        out[n].len = e - m;
        out[n].rise = rise;
        n++;
        m = e - 1;   /* 区間の続きは再判定しない */
    }
    return n;
}

/* 時刻 t の拍位置（4/4前提の近似: 小節内位置を4拍に換算） */
static double gb_beat_at(const BmsChart *c, double t)
{
    int m = gb_measure_at(c, t);
    double start = c->measure_start_ms[m];
    double dur = c->measure_start_ms[m + 1] - start;
    if (dur <= 0.0) return m * 4.0;
    return m * 4.0 + (t - start) / dur * 4.0;
}

/* rolls（セクション境界直前の細かい連打）推定。
 * onsets は重複除去済み発音時刻（昇順）。件数を返す */
static int gb_estimate_rolls(const BmsChart *c,
                             const GbSection *sections, int ns,
                             const double *onsets, int n_onsets,
                             GbRoll *out, int max)
{
    int n = 0;
    for (int s = 1; s < ns && n < max; s++) {
        int b = sections[s].start;
        if (b < 2 || b >= c->measure_count) continue;
        double win_lo = c->measure_start_ms[b - 2];
        double win_hi = c->measure_start_ms[b];
        /* 窓内の発音の添字範囲 */
        int i0 = 0;
        while (i0 < n_onsets && onsets[i0] < win_lo) i0++;
        int i1 = i0;
        while (i1 < n_onsets && onsets[i1] < win_hi) i1++;
        /* 発音間隔（拍単位）が 8分相当以下で連続する区間を探す */
        int i = i0;
        while (i + 1 < i1 && n < max) {
            int j = i;
            int n16 = 0;
            while (j + 1 < i1) {
                int m = gb_measure_at(c, onsets[j]);
                double dur = c->measure_start_ms[m + 1] -
                             c->measure_start_ms[m];
                if (dur <= 0.0) break;
                double beats = (onsets[j + 1] - onsets[j]) /
                               (dur / 4.0);
                if (beats > 0.55) break;
                if (beats <= 0.30) n16++;
                j++;
            }
            int intervals = j - i;
            int per = 0;
            if (intervals >= 6 && n16 * 2 >= intervals) per = 4;
            else if (intervals >= 8) per = 2;
            if (per) {
                double beat = gb_beat_at(c, onsets[i]);
                double len = gb_beat_at(c, onsets[j]) - beat +
                             1.0 / per;   /* 最後の1打分を足す */
                /* 拍の1/4単位に丸める */
                beat = floor(beat * 4.0 + 0.5) / 4.0;
                len = floor(len * 4.0 + 0.5) / 4.0;
                if (len < 0.25) len = 0.25;
                int dup = 0;
                for (int k = 0; k < n; k++)
                    if (beat < out[k].beat + out[k].len &&
                        out[k].beat < beat + len)
                        dup = 1;
                if (!dup) {
                    out[n].beat = beat;
                    out[n].len = len;
                    out[n].per = per;
                    n++;
                }
                i = j + 1;
            } else {
                i++;
            }
        }
    }
    return n;
}

/* 主 BPM: テンポ区間のうち演奏時間が最長の BPM（同じ BPM の
 * 区間は合算する。初期 BPM とは限らない） */
static double gb_main_bpm(const BmsChart *c)
{
    if (!c->tempo || c->tempo_count <= 0) return c->bpm;
    double best_bpm = c->tempo[0].bpm, best_dur = -1.0;
    for (int i = 0; i < c->tempo_count; i++) {
        double bpm = c->tempo[i].bpm;
        int seen = 0;
        for (int k = 0; k < i; k++)
            if (fabs(c->tempo[k].bpm - bpm) < 0.01) seen = 1;
        if (seen) continue;
        double total = 0.0;
        for (int k = 0; k < c->tempo_count; k++) {
            if (fabs(c->tempo[k].bpm - bpm) >= 0.01) continue;
            double from = c->tempo[k].time_ms;
            double to = k + 1 < c->tempo_count
                      ? c->tempo[k + 1].time_ms : c->duration_ms;
            if (to > from) total += to - from;
        }
        if (total > best_dur) { best_dur = total; best_bpm = bpm; }
    }
    return best_bpm;
}

char *fuekey169_chart_genbga_json(const char *chart_path)
{
    if (!chart_path) return NULL;
    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) return NULL;

    char title[1024], artist[1024], genre[1024];
    text_to_utf8(c->title, title, sizeof title);
    text_to_utf8(c->artist, artist, sizeof artist);
    text_to_utf8(c->genre, genre, sizeof genre);

    /* seed: 譜面パス＋title＋artist の FNV-1a ハッシュから
     * 200000..299999（生成側の乱数種。同じ譜面では安定する） */
    unsigned long long hash = 14695981039346656037ULL;
    const char *seed_parts[3] = { chart_path, title, artist };
    for (int p = 0; p < 3; p++) {
        for (const unsigned char *u =
                 (const unsigned char *)seed_parts[p]; *u; u++) {
            hash ^= *u;
            hash *= 1099511628211ULL;
        }
        hash ^= 0xffu;   /* 部品の区切り */
        hash *= 1099511628211ULL;
    }
    int seed = 200000 + (int)(hash % 100000ULL);

    /* 発音時刻（notes＋bgm）を統合し、ms 丸めで重複除去する */
    int n_raw = c->note_count + c->bgm_count;
    double *times = malloc(sizeof(double) * (size_t)(n_raw > 0 ? n_raw : 1));
    if (!times) { bms_free(c); return NULL; }
    int nt = 0;
    for (int i = 0; i < c->note_count; i++) times[nt++] = c->notes[i].time_ms;
    for (int i = 0; i < c->bgm_count; i++) times[nt++] = c->bgm[i].time_ms;
    qsort(times, (size_t)nt, sizeof(double), gb_double_cmp);
    int n_onsets = 0;
    long long prev_ms = -1;
    for (int i = 0; i < nt; i++) {
        long long ms = (long long)floor(times[i] + 0.5);
        if (ms < 0) ms = 0;
        if (ms == prev_ms) continue;
        prev_ms = ms;
        times[n_onsets++] = (double)ms;
    }

    /* 小節ごとの密度（同時押しの追加分は半分の重み） */
    int m_count = c->measure_count;
    double *dens = NULL;
    double mean = 0.0;
    GbSection *sections = NULL;
    int ns = 0;
    GbNokick nokick[32];
    int n_nokick = 0;
    GbRoll rolls[32];
    int n_rolls = 0;
    if (m_count > 0 && c->measure_start_ms) {
        dens = calloc((size_t)m_count, sizeof(double));
        double *raw = calloc((size_t)m_count, sizeof(double));
        double *uniq = calloc((size_t)m_count, sizeof(double));
        sections = malloc(sizeof(GbSection) *
                          (size_t)(m_count / 8 + 2));
        if (dens && raw && uniq && sections) {
            for (int i = 0; i < c->note_count; i++)
                raw[gb_measure_at(c, c->notes[i].time_ms)] += 1.0;
            for (int i = 0; i < c->bgm_count; i++)
                raw[gb_measure_at(c, c->bgm[i].time_ms)] += 1.0;
            for (int i = 0; i < n_onsets; i++)
                uniq[gb_measure_at(c, times[i])] += 1.0;
            /* 小節長の中央値（極端に短い小節の補正用） */
            double *durs = malloc(sizeof(double) * (size_t)m_count);
            double median_dur = 0.0;
            if (durs) {
                int nd = 0;
                for (int m = 0; m < m_count; m++) {
                    double d = c->measure_start_ms[m + 1] -
                               c->measure_start_ms[m];
                    if (d > 0.0) durs[nd++] = d;
                }
                if (nd > 0) {
                    qsort(durs, (size_t)nd, sizeof(double),
                          gb_double_cmp);
                    median_dur = durs[nd / 2];
                }
                free(durs);
            }
            for (int m = 0; m < m_count; m++) {
                double d = uniq[m] + 0.5 * (raw[m] - uniq[m]);
                double dur = c->measure_start_ms[m + 1] -
                             c->measure_start_ms[m];
                /* 極端に短い小節（中央値の半分未満）だけ
                 * 時間密度で補正する（上限3倍） */
                if (median_dur > 0.0 && dur > 0.0 &&
                    dur < 0.5 * median_dur) {
                    double f = 0.5 * median_dur / dur;
                    if (f > 3.0) f = 3.0;
                    d *= f;
                }
                dens[m] = d;
                mean += d;
            }
            mean /= (double)m_count;
            ns = gb_estimate_sections(dens, m_count, mean, sections);
            n_nokick = gb_estimate_nokick(dens, m_count, mean,
                                          nokick, 32);
            n_rolls = gb_estimate_rolls(c, sections, ns, times,
                                        n_onsets, rolls, 32);
        }
        free(raw);
        free(uniq);
    }

    /* stagefile: 実在すれば絶対パス、無ければ空 */
    char stagefile[4096] = "";
    if (c->stagefile[0]) {
        char path[1400];
        if (c->stagefile[0] == '/')
            snprintf(path, sizeof path, "%s", c->stagefile);
        else
            snprintf(path, sizeof path, "%s/%s", c->dir, c->stagefile);
        if (file_exists(path)) {
            char resolved[4096];   /* realpath は PATH_MAX 必須 */
            if (realpath(path, resolved))
                snprintf(stagefile, sizeof stagefile, "%s", resolved);
            else
                snprintf(stagefile, sizeof stagefile, "%s", path);
        }
    }

    GbStr s;
    memset(&s, 0, sizeof s);
    gb_puts(&s, "{\"title\":");
    gb_json_string(&s, title);
    gb_puts(&s, ",\"artist\":");
    gb_json_string(&s, artist);
    gb_puts(&s, ",\"genre\":");
    gb_json_string(&s, genre);
    gb_puts(&s, ",\"bpm\":");
    gb_number(&s, gb_main_bpm(c));
    gb_printf(&s, ",\"durationMs\":%lld",
              (long long)floor(c->duration_ms + 0.5));
    /* endMs: リザルト遷移時刻（最終小節終端＋最終小節長。
     * player.c の finished 条件と同じ）。生成映像の outro
     * （曲情報表示）をこの時刻まで描き続けるため */
    {
        double last_measure_ms = c->duration_ms;
        if (c->measure_count > 0 && c->measure_start_ms)
            last_measure_ms = c->duration_ms -
                c->measure_start_ms[c->measure_count - 1];
        if (last_measure_ms < 0.0) last_measure_ms = 0.0;
        gb_printf(&s, ",\"endMs\":%lld",
                  (long long)floor(c->duration_ms +
                                   last_measure_ms + 0.5));
    }
    gb_puts(&s, ",\"stagefile\":");
    gb_json_string(&s, stagefile);
    gb_printf(&s, ",\"hasBaseBga\":%d,\"seed\":%d,\"onsetsMs\":[",
              chart_has_base_bga_loaded(c), seed);
    /* onsetsMs は上限 20000 件（超えたら等間隔に間引く） */
    int stride = n_onsets > 20000 ? (n_onsets + 19999) / 20000 : 1;
    int first = 1;
    for (int i = 0; i < n_onsets; i += stride) {
        if (!first) gb_puts(&s, ",");
        first = 0;
        gb_printf(&s, "%lld", (long long)times[i]);
    }
    gb_puts(&s, "],\"structure\":{\"sections\":[");
    for (int i = 0; i < ns; i++) {
        if (i) gb_puts(&s, ",");
        gb_printf(&s, "{\"start\":%d,\"len\":%d,\"label\":%d}",
                  sections[i].start, sections[i].len,
                  sections[i].label);
    }
    gb_puts(&s, "],\"rhythm\":{\"nokick\":[");
    for (int i = 0; i < n_nokick; i++) {
        if (i) gb_puts(&s, ",");
        gb_printf(&s, "{\"start\":%d,\"len\":%d,\"trend\":\"%s\"}",
                  nokick[i].start, nokick[i].len,
                  nokick[i].rise ? "rise" : "decay");
    }
    gb_puts(&s, "],\"rolls\":[");
    for (int i = 0; i < n_rolls; i++) {
        if (i) gb_puts(&s, ",");
        gb_puts(&s, "{\"beat\":");
        gb_number(&s, rolls[i].beat);
        gb_puts(&s, ",\"len\":");
        gb_number(&s, rolls[i].len);
        gb_printf(&s, ",\"per\":%d}", rolls[i].per);
    }
    gb_puts(&s, "]},\"groups\":[");
    /* groups: 同じ label・同じ長さのセクションが複数あれば
     * 開始小節一覧（初出順） */
    int gfirst = 1;
    for (int i = 0; i < ns; i++) {
        int count = 0, seen_before = 0;
        for (int k = 0; k < ns; k++) {
            if (sections[k].label == sections[i].label &&
                sections[k].len == sections[i].len) {
                count++;
                if (k < i) seen_before = 1;
            }
        }
        if (count < 2 || seen_before) continue;
        if (!gfirst) gb_puts(&s, ",");
        gfirst = 0;
        gb_printf(&s, "{\"kind\":\"section\",\"len\":%d,\"starts\":[",
                  sections[i].len);
        int sfirst = 1;
        for (int k = 0; k < ns; k++) {
            if (sections[k].label != sections[i].label ||
                sections[k].len != sections[i].len) continue;
            if (!sfirst) gb_puts(&s, ",");
            sfirst = 0;
            gb_printf(&s, "%d", sections[k].start);
        }
        gb_puts(&s, "]}");
    }
    gb_puts(&s, "]}}");

    free(times);
    free(dens);
    free(sections);
    bms_free(c);
    if (s.oom) { free(s.buf); return NULL; }
    return s.buf;
}

const char *fuekey169_preview_gif(const char *chart_path,
                                  const char *cache_dir)
{
    if (!chart_path || !cache_dir) return NULL;

    PvWindow win;
    if (!pv_compute_window(chart_path, cache_dir, &win)) return NULL;

    char dir[1200];
    make_subdir(cache_dir, "previews", dir, sizeof dir);
    unsigned long long key = cache_key(chart_path);
    /* ファイル名にウィンドウ（開始・長さ）を含める: 生成方式が
     * 変わっても旧方式の GIF を誤って再利用しないため */
    char gif_path[1400];
    snprintf(gif_path, sizeof gif_path, "%s/%016llx_%d_%d.gif",
             dir, key,
             (int)win.start_ms, (int)win.len_ms);
    char thumb_path[1400];
    pv_gif_thumb_path(chart_path, cache_dir, thumb_path,
                      sizeof thumb_path);
    int gif_done = file_exists(gif_path);
    int thumb_done = file_exists(thumb_path);
    if (gif_done && thumb_done) {
        snprintf(g_out_path, sizeof g_out_path, "%s", gif_path);
        return g_out_path;
    }
    if (!gif_done && pv_gif_is_ng(dir, key)) return NULL;

    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) { pv_gif_mark_ng(dir, key); return NULL; }

    /* 土台 BGA イベント（静止画・動画とも、実在ファイルのみ）を
     * 時刻順に並べる */
    PvEv *evs = malloc(sizeof(PvEv) *
                       (size_t)(c->bga_count > 0 ? c->bga_count : 1));
    if (!evs) { bms_free(c); return NULL; }
    int nev = 0;
    for (int i = 0; i < c->bga_count; i++) {
        if (c->bga[i].kind != BMS_BGA_BASE) continue;
        int id = c->bga[i].bmp;
        const char *name = c->bmp_name[id];
        if (!name || !name[0]) continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        if (!file_exists(path)) continue;
        evs[nev].t = c->bga[i].time_ms;
        evs[nev].bmp = id;
        evs[nev].seq = c->bga[i].seq;
        nev++;
    }
    if (nev < 1) {
        /* 実在する土台 BGA が無い（素材欠落）: 決定的な失敗 */
        free(evs); bms_free(c);
        pv_gif_mark_ng(dir, key);
        return NULL;
    }
    qsort(evs, (size_t)nev, sizeof(PvEv), pv_ev_cmp);

    /* 同期ウィンドウ内を 15fps でサンプリングする。フレーム数は
     * 最大 300 に抑える（長い preview ではサンプリング間隔を
     * 広げ、総長は音声ウィンドウと一致させたままにする）。
     * 静止画が続く区間は1フレームにまとめ（遅延で長さを表す）、
     * 動画はサンプリングごとに1フレームにする */
    int ntick = (int)(win.len_ms * PV_FPS / 1000.0);
    if (ntick < 2) {
        free(evs); bms_free(c);
        pv_gif_mark_ng(dir, key);
        return NULL;
    }
    int step = (ntick + 299) / 300;
    if (step < 1) step = 1;

    const size_t fbytes = (size_t)PV_W * PV_H * 3;
    unsigned char *frames = NULL;
    int *delays = NULL;
    int nf = 0, fcap = 0;
    unsigned char *tmp_rgb = malloc(fbytes);
    unsigned char *pend_rgb = malloc(fbytes);
    if (!tmp_rgb || !pend_rgb) {
        free(tmp_rgb); free(pend_rgb); free(evs); bms_free(c);
        return NULL;
    }
    int pend_bmp = -1, pend_delay = 0, gap_cs = 0;

    /* 静止画の読み込みキャッシュ（bmp 単位） */
    typedef struct { int bmp; unsigned char *rgb; } PvStill;
    PvStill stills[64];
    int nstill = 0;

    PvMovie movies[8];
    int nmovie = 0;
    memset(movies, 0, sizeof movies);

    int ev_idx = -1;   /* evs のうち時刻 <= 現在 tick の最後のもの */
    for (int k = 0; k < ntick; k += step) {
        int kend = k + step;
        if (kend > ntick) kend = ntick;
        int delay = (int)((kend * 100.0 / PV_FPS) + 0.5)
                  - (int)((k * 100.0 / PV_FPS) + 0.5);
        if (delay < 2) delay = 2;
        double t = win.start_ms + k * 1000.0 / PV_FPS;
        while (ev_idx + 1 < nev && evs[ev_idx + 1].t <= t) ev_idx++;
        const PvEv *cur = &evs[ev_idx >= 0 ? ev_idx : 0];
        const char *name = c->bmp_name[cur->bmp];
        if (name && name_is_movie(name)) {
            /* 動画: 保留中の静止画を確定し、動画フレームを出す */
            if (pend_bmp >= 0) {
                if (nf >= fcap) {
                    fcap = fcap ? fcap * 2 : 32;
                    frames = realloc(frames, (size_t)fcap * fbytes);
                    delays = realloc(delays, sizeof(int) * (size_t)fcap);
                    if (!frames || !delays) goto fail;
                }
                memcpy(frames + (size_t)nf * fbytes, pend_rgb, fbytes);
                delays[nf++] = pend_delay;
                pend_bmp = -1;
                pend_delay = 0;
            }
            PvMovie *pm = NULL;
            if (pv_movie_get(movies, &nmovie, 8, c, cur->bmp, &pm) &&
                pv_movie_frame(pm, t - cur->t, tmp_rgb)) {
                if (nf >= fcap) {
                    fcap = fcap ? fcap * 2 : 32;
                    frames = realloc(frames, (size_t)fcap * fbytes);
                    delays = realloc(delays, sizeof(int) * (size_t)fcap);
                    if (!frames || !delays) goto fail;
                }
                memcpy(frames + (size_t)nf * fbytes, tmp_rgb, fbytes);
                delays[nf++] = delay + gap_cs;
                gap_cs = 0;
            } else {
                gap_cs += delay;
            }
        } else {
            /* 静止画: 同じ画像が続く間は保留フレームの遅延を伸ばす */
            if (pend_bmp == cur->bmp) {
                pend_delay += delay;
                continue;
            }
            if (pend_bmp >= 0) {
                if (nf >= fcap) {
                    fcap = fcap ? fcap * 2 : 32;
                    frames = realloc(frames, (size_t)fcap * fbytes);
                    delays = realloc(delays, sizeof(int) * (size_t)fcap);
                    if (!frames || !delays) goto fail;
                }
                memcpy(frames + (size_t)nf * fbytes, pend_rgb, fbytes);
                delays[nf++] = pend_delay;
                pend_bmp = -1;
                pend_delay = 0;
            }
            const unsigned char *rgb = NULL;
            for (int i = 0; i < nstill; i++)
                if (stills[i].bmp == cur->bmp) { rgb = stills[i].rgb; break; }
            if (!rgb && nstill < 64) {
                char path[1400];
                snprintf(path, sizeof path, "%s/%s", c->dir, name);
                unsigned char *buf = malloc(fbytes);
                if (buf && load_frame_rgb(path, buf, PV_W, PV_H)) {
                    stills[nstill].bmp = cur->bmp;
                    stills[nstill].rgb = buf;
                    nstill++;
                    rgb = buf;
                } else {
                    free(buf);
                }
            }
            if (rgb) {
                memcpy(pend_rgb, rgb, fbytes);
                pend_bmp = cur->bmp;
                pend_delay = delay + gap_cs;
                gap_cs = 0;
            } else {
                gap_cs += delay;
            }
        }
    }
    if (pend_bmp >= 0) {
        if (nf >= fcap) {
            fcap = fcap ? fcap * 2 : 32;
            frames = realloc(frames, (size_t)fcap * fbytes);
            delays = realloc(delays, sizeof(int) * (size_t)fcap);
            if (!frames || !delays) goto fail;
        }
        memcpy(frames + (size_t)nf * fbytes, pend_rgb, fbytes);
        delays[nf++] = pend_delay + gap_cs;
        gap_cs = 0;
    }
    if (gap_cs > 0 && nf > 0) delays[nf - 1] += gap_cs;

    for (int i = 0; i < nmovie; i++) {
        if (movies[i].mv) movie_close(movies[i].mv);
        if (movies[i].surf) SDL_FreeSurface(movies[i].surf);
        free(movies[i].native_rgb);
    }
    nmovie = 0;
    for (int i = 0; i < nstill; i++) free(stills[i].rgb);
    nstill = 0;
    free(evs);
    evs = NULL;
    bms_free(c);
    c = NULL;
    free(tmp_rgb);
    tmp_rgb = NULL;
    free(pend_rgb);
    pend_rgb = NULL;
    if (nf < 1) {
        /* フレームを1枚も作れなかった（素材が読めない等） */
        free(frames); free(delays);
        pv_gif_mark_ng(dir, key);
        return NULL;
    }
    snprintf(g_out_path, sizeof g_out_path, "%s", gif_path);

    /* 全フレームからサンプリングしてグローバルパレットを作る */
    SampleSet ss = {0};
    for (int f = 0; f < nf; f++) {
        const unsigned char *fr = frames + (size_t)f * PV_W * PV_H * 3;
        for (int y = 0; y < PV_H; y += 3)
            for (int x = 0; x < PV_W; x += 3) {
                const unsigned char *p = fr + ((size_t)y * PV_W + x) * 3;
                Rgb col = { p[0], p[1], p[2] };
                sample_add(&ss, col);
            }
    }
    Rgb palette[256];
    memset(palette, 0, sizeof palette);
    int ncol = median_cut(ss.px, ss.n, palette);
    free(ss.px);
    if (ncol < 1) {
        free(frames); free(delays);
        pv_gif_mark_ng(dir, key);
        return NULL;
    }

    /* 量子化（5bit キューブの最近傍キャッシュ経由） */
    int *lut = malloc((size_t)32768 * sizeof(int));
    unsigned char *indexed = malloc((size_t)PV_W * PV_H);
    GifWriter *gw = calloc(1, sizeof(GifWriter));
    if (!lut || !indexed || !gw) {
        free(lut); free(indexed); free(gw); free(frames); free(delays);
        return NULL;
    }
    for (int i = 0; i < 32768; i++) lut[i] = -1;

    FILE *fp = fopen(g_out_path, "wb");
    if (!fp) {
        free(lut); free(indexed); free(gw); free(frames); free(delays);
        return NULL;
    }

    fwrite("GIF89a", 1, 6, fp);
    unsigned char lsd[7] = {
        (unsigned char)(PV_W & 0xFF), (unsigned char)(PV_W >> 8),
        (unsigned char)(PV_H & 0xFF), (unsigned char)(PV_H >> 8),
        0xF7, 0, 0
    };
    fwrite(lsd, 1, 7, fp);
    for (int i = 0; i < 256; i++) {
        unsigned char rgb[3] = { palette[i].r, palette[i].g, palette[i].b };
        fwrite(rgb, 1, 3, fp);
    }
    /* NETSCAPE2.0: 無限ループ */
    unsigned char ns[19] = {
        0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E',
        '2', '.', '0', 3, 1, 0, 0, 0
    };
    fwrite(ns, 1, 19, fp);

    gw->fp = fp;
    gw->min_code = 8;
    gw->clear = 1 << 8;
    gw->eoi = gw->clear + 1;
    gw->dict = malloc((size_t)(1 << 20) * sizeof(int));
    if (!gw->dict) {
        fclose(fp); remove(g_out_path);
        free(lut); free(indexed); free(gw); free(frames); free(delays);
        return NULL;
    }

    for (int f = 0; f < nf; f++) {
        int delay = delays[f];
        if (delay > 65535) delay = 65535;
        unsigned char gce[8] = {
            0x21, 0xF9, 4, 0,
            (unsigned char)(delay & 0xFF),
            (unsigned char)((delay >> 8) & 0xFF), 0, 0
        };
        fwrite(gce, 1, 8, fp);
        unsigned char idesc[10] = {
            0x2C, 0, 0, 0, 0,
            (unsigned char)(PV_W & 0xFF), (unsigned char)(PV_W >> 8),
            (unsigned char)(PV_H & 0xFF), (unsigned char)(PV_H >> 8), 0
        };
        fwrite(idesc, 1, 10, fp);

        const unsigned char *fr = frames + (size_t)f * PV_W * PV_H * 3;
        for (int i = 0; i < PV_W * PV_H; i++) {
            int r = fr[i * 3], g = fr[i * 3 + 1], b = fr[i * 3 + 2];
            int key = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
            int best = lut[key];
            if (best < 0) {
                int rr = (r & 0xF8) | (r >> 5);
                int gg = (g & 0xF8) | (g >> 5);
                int bb = (b & 0xF8) | (b >> 5);
                long bd = 1L << 62;
                best = 0;
                for (int j = 0; j < ncol; j++) {
                    long dr = rr - palette[j].r;
                    long dg = gg - palette[j].g;
                    long db = bb - palette[j].b;
                    long d = dr * dr + dg * dg + db * db;
                    if (d < bd) { bd = d; best = j; }
                }
                lut[key] = best;
            }
            indexed[i] = (unsigned char)best;
        }
        fputc(8, fp);   /* LZW 最小コードサイズ */
        gif_write_frame(gw, indexed, PV_W * PV_H);
        gif_flush_bits(gw);
    }
    fputc(0x3B, fp);
    fclose(fp);

    free(gw->dict);
    free(gw);
    free(lut);
    free(indexed);
    /* GIF の代表フレームからサムネイルも作る（サムネイルが無い
     * 曲向け。既にある場合は作り直さない） */
    if (!thumb_done)
        pv_write_gif_thumb(frames, delays, nf, thumb_path);
    free(frames);
    free(delays);
    return g_out_path;

fail:
    for (int i = 0; i < nmovie; i++) {
        if (movies[i].mv) movie_close(movies[i].mv);
        if (movies[i].surf) SDL_FreeSurface(movies[i].surf);
        free(movies[i].native_rgb);
    }
    for (int i = 0; i < nstill; i++) free(stills[i].rgb);
    free(evs);
    if (c) bms_free(c);
    free(tmp_rgb);
    free(pend_rgb);
    free(frames);
    free(delays);
    return NULL;
}

const char *fuekey169_thumbnail_gif_cached(const char *chart_path,
                                           const char *cache_dir)
{
    if (!chart_path || !cache_dir) return NULL;
    char path[1400];
    pv_gif_thumb_path(chart_path, cache_dir, path, sizeof path);
    if (!file_exists(path)) return NULL;
    snprintf(g_out_path, sizeof g_out_path, "%s", path);
    return g_out_path;
}

static __thread char g_any_path[1400];

const char *fuekey169_thumbnail_any(const char *chart_path,
                                    const char *cache_dir)
{
    if (!chart_path || !cache_dir) return NULL;
    const char *p = fuekey169_thumbnail_cached(chart_path, cache_dir);
    if (p) {
        snprintf(g_any_path, sizeof g_any_path, "%s", p);
        return g_any_path;
    }
    p = fuekey169_thumbnail_gif_cached(chart_path, cache_dir);
    if (p) return p;
    /* 静止画サムネイルが作れない曲は、プレビュー GIF（静止画・
     * 動画どちらの BGA でも生成できる）の代表フレームから作る */
    if (fuekey169_preview_gif(chart_path, cache_dir))
        return fuekey169_thumbnail_gif_cached(chart_path, cache_dir);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* ベストスコア                                                        */
/* ------------------------------------------------------------------ */

static ScoreBook g_scores;
static int       g_scores_ready = 0;

int fuekey169_scores_init(const char *dir)
{
    if (!dir || !dir[0]) return 0;
    char file[1200];
    snprintf(file, sizeof file, "%s/scores.txt", dir);
    if (g_scores_ready) score_free(&g_scores);
    score_load(&g_scores, file);
    g_scores_ready = 1;
    return 1;
}

static void ensure_scores(void)
{
    if (!g_scores_ready) {
        memset(&g_scores, 0, sizeof g_scores);
        g_scores_ready = 1;   /* 保存先なし（記録はメモリのみ） */
    }
}

int fuekey169_score_record_result(const char *path,
                                  const FuekeyPlayResult *result)
{
    if (!path || !result) return 0;
    ensure_scores();
    ScoreEntry e;
    memset(&e, 0, sizeof e);
    snprintf(e.path, sizeof e.path, "%s", path);
    e.score       = result->score;
    e.ex_score    = result->ex_score;
    for (int k = 0; k < SCORE_COUNT_KINDS; k++) e.count[k] = result->count[k];
    e.max_combo   = result->max_combo;
    e.cleared     = result->cleared ? 1 : 0;
    e.full_combo  = result->full_combo ? 1 : 0;
    e.played_at   = (long long)time(NULL);
    return score_record(&g_scores, &e);
}

int fuekey169_score_best(const char *path, FuekeyBestScore *out)
{
    if (!path || !out) return 0;
    ensure_scores();
    const ScoreEntry *e = score_best(&g_scores, path);
    if (!e) return 0;
    memset(out, 0, sizeof *out);
    out->score       = e->score;
    out->ex_score    = e->ex_score;
    for (int k = 0; k < SCORE_COUNT_KINDS; k++) out->count[k] = e->count[k];
    out->max_combo   = e->max_combo;
    out->cleared     = e->cleared;
    out->full_combo  = e->full_combo;
    out->played_at   = e->played_at;
    return 1;
}

/* ------------------------------------------------------------------ */
/* BGA素材の列挙／アップスケール済みキャッシュ探索                     */
/* ------------------------------------------------------------------ */

static FuekeyBgaAsset *g_assets = NULL;
static char          **g_asset_paths = NULL;   /* エントリごとの strdup */
static int             g_asset_count = 0;
/* 列挙セッション（load 〜 at/count 〜 release）の直列化。
 * プレビュー生成・アップスケール確認・動画変換が、それぞれ別の
 * バックグラウンドキューからこの API を同時に呼ぶ。共有バッファを
 * 無防備に使うと、他スレッドの release が使用中のバッファを解放して
 * SIGSEGV になる（2026-12-08 21:29 のクラッシュの根本原因）。
 * load でロックを取得し release で返すので、load と release は
 * 同一スレッドで対に呼ぶこと（呼び出し元は CoreUpscale.assets のみ）。 */
static pthread_mutex_t g_assets_mu = PTHREAD_MUTEX_INITIALIZER;
static int             g_assets_held = 0;   /* ロック保持中か */

/* バッファの実解放（ロック保持中か、単独でロックを取った上で呼ぶ） */
static void bga_assets_free_locked(void)
{
    if (g_asset_paths) {
        for (int i = 0; i < g_asset_count; i++) free(g_asset_paths[i]);
        free(g_asset_paths);
        g_asset_paths = NULL;
    }
    free(g_assets);
    g_assets = NULL;
    g_asset_count = 0;
}

int fuekey169_bga_assets_load(const char *chart_path)
{
    pthread_mutex_lock(&g_assets_mu);
    g_assets_held = 1;
    bga_assets_free_locked();
    if (!chart_path) return -1;   /* ロックは保持したまま（release で返す） */

    char err[128];
    BmsChart *c = chart_load(chart_path, err, sizeof err);
    if (!c) return -1;

    /* BGA イベントが参照する distinct な BMP を出現順に集め、
     * 実在するファイルだけを素材とする */
    int ids[BMS_MAX_DEFS];
    int nids = 0;
    for (int i = 0; i < c->bga_count; i++) {
        int id = c->bga[i].bmp;
        if (id < 0) continue;
        const char *name = c->bmp_name[id];
        if (!name || !name[0]) continue;
        int seen = 0;
        for (int j = 0; j < nids; j++) if (ids[j] == id) seen = 1;
        if (!seen && nids < BMS_MAX_DEFS) ids[nids++] = id;
    }

    g_assets = calloc((size_t)(nids > 0 ? nids : 1),
                      sizeof(FuekeyBgaAsset));
    g_asset_paths = calloc((size_t)(nids > 0 ? nids : 1), sizeof(char *));
    if (!g_assets || !g_asset_paths) {
        bms_free(c);
        bga_assets_free_locked();   /* ロックは保持したまま返す */
        return -1;
    }
    int n = 0;
    for (int i = 0; i < nids; i++) {
        const char *name = c->bmp_name[ids[i]];
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        if (!file_exists(path)) continue;
        g_asset_paths[n] = strdup(path);
        g_assets[n].path = g_asset_paths[n];
        g_assets[n].is_movie = name_is_movie(name);
        n++;
    }
    g_asset_count = n;
    bms_free(c);
    return n;
}

int fuekey169_bga_asset_count(void)
{
    return g_asset_count;
}

const FuekeyBgaAsset *fuekey169_bga_asset_at(int idx)
{
    if (idx < 0 || idx >= g_asset_count) return NULL;
    return &g_assets[idx];
}

void fuekey169_bga_assets_release(void)
{
    if (g_assets_held) {
        /* load と対の解放: バッファを空けてロックを返す */
        bga_assets_free_locked();
        g_assets_held = 0;
        pthread_mutex_unlock(&g_assets_mu);
    } else {
        /* セッション外からの解放要求（防御的呼び出し）:
         * 他のセッションと競合しないようロックを取ってから掃除する */
        pthread_mutex_lock(&g_assets_mu);
        bga_assets_free_locked();
        pthread_mutex_unlock(&g_assets_mu);
    }
}

void fuekey169_set_upscale_cache_dir(const char *dir)
{
    movie_set_upscale_cache_dir(dir);
}

int fuekey169_upscale_find(const char *orig_path, char *out, int out_size)
{
    if (!orig_path || !out || out_size <= 0) return 0;
    return movie_find_upscaled(orig_path, out, (size_t)out_size);
}

int fuekey169_upscale_find_image(const char *orig_path, char *out,
                                 int out_size)
{
    if (!orig_path || !out || out_size <= 0) return 0;
    return bga_image_find_upscaled(orig_path, out, (size_t)out_size);
}
