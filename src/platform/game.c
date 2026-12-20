/*
 * game.c - プレイセッションエンジン実装。ヘッダ（game.h）の契約参照。
 *
 * 内部の進行は tests/realtime_test.c の実時間ループと同じ流儀:
 *   sound のマスタークロック → player_update → judge_update →
 *   playview_draw → present
 * オートプレイ時は realtime_test と同じ sim イベント列（全ノートを
 * 定刻に press/release）を judge へ流し込む。手動時は SDL の
 * キーイベントを judge_press/judge_release へ変換し、キー音は
 * JudgeEvent.wav（＋ゴースト add_wav）を mixer_play で鳴らす。
 */
#include "game.h"
#include "devhooks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <pthread.h>

#include <SDL.h>

#include "bms.h"
#include "bmson.h"
#include "judge.h"
#include "player.h"
#include "rewind.h"
#include "sound.h"
#include "bga.h"
#include "playview.h"
#include "keycfg.h"
#include "loadprog.h"
#include "i18n.h"

#define WIN_W 1280
#define WIN_H 720
#define LOGICAL_W 1920
#define LOGICAL_H 1080
#define PUMP_FRAMES (SOUND_RATE / 60)

/* ゲージ履歴のサンプリング間隔と上限（250ms × 3600 = 15分） */
#define GAUGE_HIST_INTERVAL_MS 250.0
#define GAUGE_HIST_MAX 3600
#define COMBO_BREAK_MAX 512

/* ---- ログ（stdout とファイルへ。出力先は既定で App Support 配下の
 * play.log、開発ビルドでは環境変数 FUEKEY169_PLAY_LOG で上書き可） ---- */
/* 次曲プリロード（バックグラウンドスレッド）からも書くため、
 * オープンと書き込みは mutex で直列化する */
static FILE *g_log_fp = NULL;
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;

static void game_log_open_locked(void)
{
    if (g_log_fp) return;
    const char *path = FUEKEY_DEV_GETENV("FUEKEY169_PLAY_LOG");
    if (!path || !*path) {
        /* GUI 起動（open / Finder）では stdout が捨てられ、SDL_Log も
         * 実機の unified log に残らなかった（2026-12-06 のキー未達
         * 調査で、本人のプレイの診断ログが一切読めず切り分け不能に
         * なった）。既定で App Support 配下の play.log へ残す */
        static char defpath[1024];
        const char *home = getenv("HOME");
        if (home && *home) {
            snprintf(defpath, sizeof defpath,
                     "%s/Library/Application Support/FUEKEY169/play.log",
                     home);
            path = defpath;
        }
    }
    if (path && *path) g_log_fp = fopen(path, "a");
}

static void game_log_open(void)
{
    pthread_mutex_lock(&g_log_mu);
    game_log_open_locked();
    pthread_mutex_unlock(&g_log_mu);
}

static void game_log(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_log_mu);
    printf("[game] %s\n", buf);
    fflush(stdout);
    SDL_Log("[game] %s", buf);
    if (g_log_fp) {
        fprintf(g_log_fp, "[game] %s\n", buf);
        fflush(g_log_fp);
    }
    pthread_mutex_unlock(&g_log_mu);
}

/* シェル（SwiftUI）側の診断ログ（game.h 参照）。play.log に
 * "[game] shell: ..." として C 側ログと時系列で並ぶ */
void game_shell_log(const char *msg)
{
    game_log_open();
    game_log("shell: %s", msg ? msg : "");
}

/* play.log へ1行書く（game.h 参照）。任意スレッドから呼んでよい */
void game_log_line(const char *msg)
{
    game_log_open();
    game_log("%s", msg ? msg : "");
}

/* ---------------- sim イベント（オートプレイ用、realtime_test と同一） -- */
typedef struct { double time; int lane; int is_release; } SimEvent;
static int sim_cmp(const void *a, const void *b)
{
    const SimEvent *x = a, *y = b;
    if (x->time != y->time) return x->time < y->time ? -1 : 1;
    return y->is_release - x->is_release;
}
static SimEvent *sim_build(const BmsChart *c, int *out_count)
{
    SimEvent *ev = malloc(sizeof(SimEvent) * (size_t)(c->note_count * 2 + 1));
    int ec = 0;
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        ev[ec++] = (SimEvent){ n->time_ms, n->lane, 0 };
        double rel = n->is_ln ? n->end_ms + 30.0 : n->time_ms + 30.0;
        for (int k = i + 1; k < c->note_count; k++) {
            if (c->notes[k].lane == n->lane) {
                if (rel > c->notes[k].time_ms) rel = c->notes[k].time_ms;
                break;
            }
        }
        ev[ec++] = (SimEvent){ rel, n->lane, 1 };
    }
    qsort(ev, (size_t)ec, sizeof(SimEvent), sim_cmp);
    *out_count = ec;
    return ev;
}

/* ---------------- セッション ---------------- */

struct GameSession {
    SDL_Window   *win;
    SDL_Renderer *ren;
    PlayView     *view;

    BmsChart  *chart;
    SoundBank *bank;        /* 実バンク（音源） */
    BgaBank   *bga;         /* BGA バンク（スタック確保が大きいので heap） */
    Judge      judge;
    Player     player;
    Rewind     rewind;
    int        judge_ready;
    int        rewind_ready;

    int        autoplay;
    int        autoplay_used;   /* 一度でもオートプレイが入ったか
                                   （結果の autoplay フラグ用。
                                   途中切替でもベスト記録対象外に
                                   する既存ルールに揃える） */
    int        paused;
    int        cursor_hidden;   /* 演奏中のマウスポインタ非表示状態
                                   （cursor_apply が管理する） */
    int        window_focused;  /* プレイウィンドウの入力フォーカス
                                   （喪失中はポインタを表示へ戻す） */
    int        abort_requested;
    int        state;           /* GAME_* */
    int        started;

    SimEvent  *sim;
    int        sim_count;
    int        sim_idx;

    double     hispeed;
    int        offset_ms;       /* 判定オフセット（config の offset_ms） */
    double     last_poor_ms;
    int        prev_poor;
    double     pos_ms;

    GameResult final_result;    /* 終了/中断時に確定した結果の複製。
                                   teardown で judge/chart を解放した後も
                                   game_result が返せるように保持する */
    int        result_valid;

    Config     key_cfg;         /* キーコンフィグ（レーンキー解決用） */
    int        key_cfg_valid;   /* game_set_key_config 済みなら 1 */
    int        dark_mode;       /* プレイ画面のダークモード
                                   （game_set_dark_mode で渡す） */
    int        win_frame_valid; /* game_set_window_frame 済みなら 1 */
    int        win_x, win_y, win_w, win_h; /* シェルウィンドウの
                                   フレーム（SDL 座標＝左上原点・
                                   ポイント。変換は Swift 側） */
    int        judge_y_offset;  /* 判定表示の縦位置オフセット px
                                   （game_set_judge_y_offset で渡す） */
    int        hs_mode;         /* HS方式 0=倍率（旧式）/ 1=表示時間
                                   （新基準。game_set_hs_config で渡す） */
    int        display_time_ms; /* 新基準のノーツ表示時間 ms
                                   （game_set_hs_config で渡す） */
    int        play_movie;      /* プレイ動画（BGA 動画再生）0/1
                                   （config の play_movie。
                                   game_set_play_movie で渡す。
                                   既定 1=ON） */
    int        show_fast_slow;  /* FAST/SLOW 表示 0/1（config の
                                   show_fast_slow。
                                   game_set_show_fast_slow で渡す。
                                   既定 1=ON） */
    int        gen_bga;         /* 生成映像の注入 0/1（config の
                                   gen_bga。game_set_gen_bga で渡す。
                                   既定 1=ON） */
    int        genbga_live_enable; /* 次ロード用のライブ注入 0/1
                                   （game_set_genbga_live で渡す。
                                   game_finish_load の注入試行で
                                   消費・解除される） */
    int        genbga_live_w, genbga_live_h; /* ライブ注入の寸法 */
    int        genbga_remove_pending; /* 生成失敗時の注入取消
                                   要求（任意スレッドの
                                   game_set_genbga_live(0) が立て、
                                   game_tick がメインスレッドで
                                   bga_remove_genbga_live する） */
    /* 生成映像フレームの受け渡し: 任意スレッドの
     * game_genbga_push_frame が genbga_lock 下でステージング
     * バッファへコピーして dirty を立て、game_tick が描画前に
     * 同ロック下で bga_genbga_apply_frame へ反映する（surf/tex
     * を触るのはメインスレッド側のみ）。pos_ms の外部読み出し
     * （game_pos_ms）と更新も同じロックで守る。ロックと
     * バッファは game_begin_load の memset をまたいで保持する */
    SDL_mutex *genbga_lock;
    /* 時刻付きフレームキュー（リング）。描画側は先読みで未来
     * 時刻のフレームを積み、game_tick が譜面位置に最も近い
     * （pos + 半tick 以内）フレームを選んで反映する。これで
     * 拍頭の切り替えが描画時間・push タイミングに引きずられず
     * 拍に合う（2026-12-19 同期遅延対策）。容量は先読み
     * 100ms / 30fps + 拍頭フレーム分を見て 6 枚 */
#define GENBGA_QUEUE_MAX 6
    unsigned char *genbga_stage[GENBGA_QUEUE_MAX]; /* w×h RGBA32 */
    double     genbga_stage_target[GENBGA_QUEUE_MAX]; /* 対象譜面時刻 ms */
    int        genbga_stage_w, genbga_stage_h;
    int        genbga_queue_head;  /* 最古フレームの添字 */
    int        genbga_queue_count; /* 積まれている枚数 */

    /* ゲージ履歴（リザルトの推移グラフ用）: 250ms 間隔で
     * (pos_ms, ゲージ%) をサンプリングする。3600 点で 15 分まで */
    double     hist_pos[GAUGE_HIST_MAX];
    double     hist_gauge[GAUGE_HIST_MAX];
    int        hist_count;
    double     break_pos[COMBO_BREAK_MAX];
    int        break_count;
    int        hist_prev_combo; /* コンボ切れ検出用（前 tick の combo） */

    /* キーの押下状態（SDL 経路とシェル注入経路の二重配信を
     * 無害化するための重複排除用）。handle_keycode の入口で
     * 管理し、「押下済みキーの再押下」と「対の無い解放」を
     * 捨てる。フォーカス喪失時は全キーの解放を合成して
     * 状態が固着しないようにする（game_tick 側） */
#define KEY_PRESSED_MAX 32
    SDL_Keycode pressed[KEY_PRESSED_MAX];
    int        pressed_count;
    Uint32     heartbeat_last;  /* ハートビートログ用（SDL_GetTicks） */

    int        audio_device;    /* 1 = 実デバイス、0 = 手動モード */
    /* 開始処理の2段階化（game_begin_load → game_finish_load）用。
     * begin でウィンドウとロード画面の初描画まで済ませ、シェルが
     * AppKit 経由でウィンドウを前面に出してから finish で残りの
     * ロードを進めるための受け渡し状態 */
    int        load_pending;    /* begin 済み・finish 未完なら 1 */
    /* シェル側ロード進捗表示モード（game_set_load_shell_ui）。
     * 1 の間は SDL ウィンドウを隠して生成し、ロード画面を描かず、
     * 進捗は lp_* の記録へ書く（game.h の契約参照） */
    int        load_shell_ui;
    /* ロード進捗の記録（シェルモード専用）。書き手は finish を
     * 回すスレッド、読み手はシェルのポーリングで、lp_lock で
     * 保護する。lp_band はバンク読み込み内の周回（プローブ→
     * 本読み込み）検出用、lp_last_done はその前回値 */
    char       lp_stage[64];
    int        lp_done, lp_total;
    double     lp_fraction;
    int        lp_active, lp_finished;
    int        lp_band, lp_last_done, lp_last_total;
    int        ld_margin_mode, ld_header_mode, ld_master_volume;
    Uint32     ld_t_entry, ld_t_chart, ld_t_window; /* loadtime 用 */
    char       ld_path[2048];   /* finish の start ログ用に保持 */
    Uint64     wall_last;       /* 手動モード駆動用 */
    double     wall_acc_frames; /* 手動モードの端数フレーム蓄積 */
    SoundClockGuard guard;
    Uint32     guard_wall0;
    int        guard_done;      /* 暴走検出で手動へ落としたら 1 */
};

/* 生成映像の受け渡しロックはプロセス共通の静的ミューテックス。
 * game_begin_load の memset でセッション構造体ごと初期化しても
 * ロックポインタ自体が上書きされず、外部スレッド
 * （game_pos_ms / push_frame）がロックを素通りしたり未取得
 * ロックを解放したりしない。生成は game_create（単一
 * スレッド前提）で1回だけ行い、破棄しない */
static SDL_mutex *g_genbga_mutex;

GameSession *game_create(void)
{
    game_log_open();
    GameSession *gs = calloc(1, sizeof(GameSession));
    if (gs) {
        gs->gen_bga = 1;   /* config の既定（ON）に合わせる */
        gs->play_movie = 1;
        gs->show_fast_slow = 1;
        gs->pos_ms = -1.0; /* 開始前は負値（game_pos_ms の契約） */
        gs->window_focused = 1; /* フォーカスイベント前でも隠せるよう
                                   既定はフォーカス有りとする */
        if (!g_genbga_mutex)
            g_genbga_mutex = SDL_CreateMutex();
        gs->genbga_lock = g_genbga_mutex;
    }
    return gs;
}

/* genbga_lock の取得/解放（確保失敗時はロック無しで進む。
 * その場合も単一スレッド利用では壊れない） */
static void genbga_lock(GameSession *gs)
{
    (void)gs;
    if (g_genbga_mutex) SDL_LockMutex(g_genbga_mutex);
}
static void genbga_unlock(GameSession *gs)
{
    (void)gs;
    if (g_genbga_mutex) SDL_UnlockMutex(g_genbga_mutex);
}

/* pos_ms の更新は game_pos_ms の外部読み出しと競合しないよう
 * ロック下で行う（メインスレッド内の読み出しは従来どおり
 * 直接読んでよい。書き手はメインスレッドのみ） */
static void game_set_pos_ms(GameSession *gs, double pos)
{
    genbga_lock(gs);
    gs->pos_ms = pos;
    genbga_unlock(gs);
}

double game_pos_ms(GameSession *gs)
{
    if (!gs) return -1.0;
    genbga_lock(gs);
    double pos = gs->pos_ms;
    genbga_unlock(gs);
    return pos;
}

static void snapshot_result(GameSession *gs); /* 後方宣言 */

/* ---------------- マウスポインタの表示/非表示 ----------------
 * 演奏中はキー操作前提のためポインタを隠す（2026-12-20 本人
 * 希望）。設定項目にはせず常時この挙動とする（ポーズで表示に
 * 戻るため、隠れたまま困る場面がない）。マウスを動かしても
 * 出てこない: SDL_ShowCursor(SDL_DISABLE) は移動では解除され
 * ない。ただし SDL_ShowCursor(SDL_QUERY) が返すのは SDL 内部の
 * キャッシュで、OS の実状態ではない（同値の再設定も内部で
 * 早期リターンする）。そのためウィンドウ表示時とフォーカス
 * 復帰・マウス進入時は SDL_SetCursor(NULL) で強制再描画して
 * 実状態へ反映させる（neon レビュー 2026-12-20 の指摘）。
 * フォーカス喪失中は表示へ戻し、別アプリや選曲ウィンドウで
 * 隠れたままにしない。復帰はポーズ・フォーカス喪失・演奏
 * 終了/中断（teardown）・ロード中間状態の後始末
 * （load_partial_cleanup）で行い、選曲/リザルトやアプリ
 * 終了時に隠れたまま残らないようにする。
 * 呼び出しはメインスレッド前提（シェルモードの
 * game_finish_load は背景スレッドで走るため、そこでは呼ばず
 * game_present_window で隠す） */
static void cursor_apply(GameSession *gs, int hidden)
{
    if (!gs) return;
    hidden = hidden ? 1 : 0;
    int want = hidden ? SDL_DISABLE : SDL_ENABLE;
    if (SDL_ShowCursor(SDL_QUERY) != want)
        SDL_ShowCursor(want);
    if (gs->cursor_hidden != hidden) {
        gs->cursor_hidden = hidden;
        game_log("cursor: %s", hidden ? "hidden" : "shown");
    }
}

/* 現在のセッション状態に対する希望表示を適用する
 * （演奏中かつ非ポーズかつフォーカス有りのときだけ隠す） */
static void cursor_sync(GameSession *gs)
{
    if (!gs) return;
    cursor_apply(gs, gs->started && !gs->paused &&
                     gs->window_focused &&
                     gs->state == GAME_RUNNING);
}

/* 希望状態を OS の実状態へ強制反映する。SDL_ShowCursor は
 * 内部キャッシュと同値だと何もしないため、ウィンドウ表示や
 * フォーカス復帰の直後は SDL_SetCursor(NULL) の強制再描画で
 * 反映させる（公式ドキュメントの用途） */
static void cursor_force_reapply(GameSession *gs)
{
    if (!gs) return;
    cursor_sync(gs);
    SDL_SetCursor(NULL);
}

/* ---------------- BGM テール（リザルトへの鳴り越し） ----------------
 * 曲の終了判定は「最終小節＋1小節」の通過で立つため（player.c）、
 * 最後の BGM サンプルが鳴り終わる前にリザルトへ遷移する
 * （ラウンドCR の仕様: BGM の鳴り終わりは待たない）。従来は
 * 終了と同時に session_teardown が mixer_stop_all + bank_free +
 * sound_shutdown を行い、鳴っている BGM が途中で切れていた
 * （2026-12-09 本人指摘: Tigerlily - stress の最後の BGM）。
 *
 * 対策: 正常終了時は音声だけをセッションから切り離して保持する
 * （テール）。ボイスは SDL オーディオデバイスのコールバックで
 * 駆動されるため、tick が止まっても自然に鳴り終わるまで鳴り
 * 続ける。バンクは鳴っているボイスが参照するため、解放を
 * テール停止まで遅らせる。キー音など他の音も、終了時点で
 * 鳴っている分はそのまま鳴り終わる（短い残響のみ）。
 * テールを止めるのは次のいずれか:
 *   - game_stop_tail()（シェルがリザルトを離れる操作で呼ぶ）
 *   - 次の game_start()（入口で必ず止める）
 * 手動モード（実デバイスなし）では pump が止まれば音も進まない
 * ため、テールは作らず従来どおり全停止する */
static SoundBank *g_tail_bank;       /* テールが保持するバンク */
static int        g_tail_sound_open; /* デバイスを開いたまま保持中 */

void game_stop_tail(void)
{
    if (!g_tail_bank && !g_tail_sound_open) return;
    game_log("tail: stop (voices=%d)", mixer_active_voices());
    mixer_stop_all();
    if (g_tail_bank) {
        bank_free(g_tail_bank);
        free(g_tail_bank);
        g_tail_bank = NULL;
    }
    if (g_tail_sound_open) {
        sound_shutdown();
        g_tail_sound_open = 0;
    }
}

/* ロード中画面の節で定義（begin のみ済んだ中間状態の後始末） */
static void load_partial_cleanup(GameSession *gs);

static void session_teardown_impl(GameSession *gs, int keep_tail)
{
    /* 演奏終了/中断/破棄のいずれでも、ウィンドウを壊す前に
     * ポインタを表示へ戻す（リザルト・選曲で隠れたままに
     * ならないため） */
    cursor_apply(gs, 0);
    if (!gs->started) return;
    if (!gs->result_valid && gs->chart && gs->judge_ready) {
        snapshot_result(gs);
    }
    /* 正常終了時の BGM テール: ボイス＋バンク＋デバイスだけを
     * 残し、それ以外は通常どおり破棄する */
    int tail = keep_tail && gs->audio_device && gs->bank != NULL;
    if (tail) {
        game_stop_tail(); /* 旧テールが残っていたら先に止める */
        g_tail_bank = gs->bank;
        gs->bank = NULL;
        g_tail_sound_open = 1;
        game_log("tail: keep (voices=%d)", mixer_active_voices());
    } else {
        mixer_stop_all();
    }
    if (gs->rewind_ready) { rewind_free(&gs->rewind); gs->rewind_ready = 0; }
    if (gs->judge_ready) { judge_free(&gs->judge); gs->judge_ready = 0; }
    if (gs->view) { playview_destroy(gs->view); gs->view = NULL; }
    if (gs->bga) { bga_bank_free(gs->bga); free(gs->bga); gs->bga = NULL; }
    if (gs->bank) { bank_free(gs->bank); free(gs->bank); gs->bank = NULL; }
    if (gs->chart) { bms_free(gs->chart); gs->chart = NULL; }
    free(gs->sim); gs->sim = NULL; gs->sim_count = gs->sim_idx = 0;
    if (!tail) sound_shutdown();
    if (gs->ren) { SDL_DestroyRenderer(gs->ren); gs->ren = NULL; }
    if (gs->win) { SDL_DestroyWindow(gs->win); gs->win = NULL; }
    gs->started = 0;
}

static void session_teardown(GameSession *gs)
{
    session_teardown_impl(gs, 0);
}

void game_destroy(GameSession *gs)
{
    if (!gs) return;
    load_partial_cleanup(gs);
    session_teardown(gs);
    for (int i = 0; i < GENBGA_QUEUE_MAX; i++)
        free(gs->genbga_stage[i]);
    /* ロックはプロセス共通のため破棄しない */
    free(gs);
}

void game_set_key_config(GameSession *gs, const Config *cfg)
{
    if (!gs || !cfg) return;
    gs->key_cfg = *cfg;
    gs->key_cfg_valid = 1;
}

void game_set_dark_mode(GameSession *gs, int dark)
{
    if (!gs) return;
    gs->dark_mode = dark ? 1 : 0;
}

void game_set_window_frame(GameSession *gs, int x, int y, int w, int h)
{
    if (!gs) return;
    if (w <= 0 || h <= 0) {
        gs->win_frame_valid = 0;
        return;
    }
    gs->win_x = x; gs->win_y = y; gs->win_w = w; gs->win_h = h;
    gs->win_frame_valid = 1;
}

void game_set_judge_y_offset(GameSession *gs, int offset_px)
{
    if (!gs) return;
    if (offset_px < -120) offset_px = -120;
    if (offset_px > 120) offset_px = 120;
    gs->judge_y_offset = offset_px;
}

void game_set_hs_config(GameSession *gs, int hs_mode, int display_time_ms)
{
    if (!gs) return;
    gs->hs_mode = hs_mode == 1 ? 1 : 0;
    if (display_time_ms < HS_DISPLAY_MS_MIN)
        display_time_ms = HS_DISPLAY_MS_MIN;
    if (display_time_ms > HS_DISPLAY_MS_MAX)
        display_time_ms = HS_DISPLAY_MS_MAX;
    gs->display_time_ms = display_time_ms;
}

void game_set_play_movie(GameSession *gs, int on)
{
    if (!gs) return;
    gs->play_movie = on ? 1 : 0;
}

void game_set_show_fast_slow(GameSession *gs, int on)
{
    if (!gs) return;
    gs->show_fast_slow = on ? 1 : 0;
}

void game_set_gen_bga(GameSession *gs, int on)
{
    if (!gs) return;
    gs->gen_bga = on ? 1 : 0;
}

void game_set_genbga_live(GameSession *gs, int enable, int w, int h)
{
    if (!gs) return;
    genbga_lock(gs);
    if (!enable || w < 1 || h < 1 || w > BGA_MAX_DIM ||
        h > BGA_MAX_DIM) {
        gs->genbga_live_enable = 0;
        gs->genbga_queue_count = 0;
        /* 注入済みなら次 tick で取り消す（黒い疑似土台を
         * 残さない）。ロード前の解除では bga が無く、
         * tick 側で何も起きない */
        gs->genbga_remove_pending = 1;
        genbga_unlock(gs);
        return;
    }
    if (gs->genbga_stage_w != w || gs->genbga_stage_h != h ||
        !gs->genbga_stage[0]) {
        /* 一時配列へ新規確保してから一括差し替える（途中失敗で
         * 新旧寸法のバッファが混在し、旧寸法の読み書きが
         * 縮小済みバッファを溢れさせるのを防ぐ） */
        unsigned char *fresh[GENBGA_QUEUE_MAX] = { NULL };
        int ok = 1;
        for (int i = 0; i < GENBGA_QUEUE_MAX; i++) {
            fresh[i] = malloc((size_t)w * (size_t)h * 4u);
            if (!fresh[i]) { ok = 0; break; }
        }
        if (!ok) {
            for (int i = 0; i < GENBGA_QUEUE_MAX; i++)
                free(fresh[i]);
            gs->genbga_live_enable = 0;
            genbga_unlock(gs);
            return;
        }
        for (int i = 0; i < GENBGA_QUEUE_MAX; i++) {
            free(gs->genbga_stage[i]);
            gs->genbga_stage[i] = fresh[i];
        }
        gs->genbga_stage_w = w;
        gs->genbga_stage_h = h;
        gs->genbga_queue_head = 0;
        gs->genbga_queue_count = 0;
    }
    gs->genbga_live_enable = 1;
    gs->genbga_live_w = w;
    gs->genbga_live_h = h;
    gs->genbga_remove_pending = 0;
    genbga_unlock(gs);
}

void game_genbga_push_frame(GameSession *gs, const unsigned char *rgba,
                            int w, int h, int pitch, double target_ms)
{
    if (!gs || !rgba || w < 1 || h < 1 ||
        (size_t)pitch < (size_t)w * 4u) return;
    genbga_lock(gs);
    if (gs->genbga_stage[0] && gs->genbga_stage_w == w &&
        gs->genbga_stage_h == h) {
        /* 満杯なら最古を捨てる（描画が表示より大幅に先行した
         * 場合や、反映が止まっている場合の安全弁） */
        if (gs->genbga_queue_count >= GENBGA_QUEUE_MAX) {
            gs->genbga_queue_head =
                (gs->genbga_queue_head + 1) % GENBGA_QUEUE_MAX;
            gs->genbga_queue_count--;
        }
        int idx = (gs->genbga_queue_head + gs->genbga_queue_count)
                  % GENBGA_QUEUE_MAX;
        for (int y = 0; y < h; y++)
            memcpy(gs->genbga_stage[idx] + (size_t)y * (size_t)w * 4u,
                   rgba + (size_t)y * (size_t)pitch,
                   (size_t)w * 4u);
        gs->genbga_stage_target[idx] = target_ms;
        gs->genbga_queue_count++;
    }
    genbga_unlock(gs);
}

void game_genbga_clear_frames(GameSession *gs)
{
    if (!gs) return;
    genbga_lock(gs);
    gs->genbga_queue_head = 0;
    gs->genbga_queue_count = 0;
    genbga_unlock(gs);
}

/* このセッションで実際に効く倍率。表示時間方式（新基準）では
 * 表示時間から換算する: px_per_ms = レーン高さ / 表示時間 で、
 * playview の px_per_ms = HS_BASE_PX_PER_MS × 倍率 と一致させる */
static double session_effective_hispeed(const GameSession *gs)
{
    if (gs->hs_mode == 1)
        return config_hispeed_for_display_ms(gs->display_time_ms);
    return gs->hispeed;
}

/* ---------------- ゲージ履歴 ---------------- */

/* リワインドで pos が戻ったとき、その位置より後のサンプルと
 * コンボ切れマーカーを切り捨てる（巻き戻した未来は存在しない） */
static void hist_truncate(GameSession *gs, double pos)
{
    while (gs->hist_count > 0 &&
           gs->hist_pos[gs->hist_count - 1] > pos + 1.0)
        gs->hist_count--;
    while (gs->break_count > 0 &&
           gs->break_pos[gs->break_count - 1] > pos + 1.0)
        gs->break_count--;
}

/* 終了/中断の直前に呼ぶ: 末尾を現在位置・最終ゲージで締め、
 * グラフの終端が結果の最終ゲージと一致するようにする */
static void hist_final_sample(GameSession *gs)
{
    if (!gs->judge_ready) return;
    double pos = gs->pos_ms;
    if (pos < 0) pos = 0;
    if (gs->hist_count > 0 &&
        pos <= gs->hist_pos[gs->hist_count - 1] + 1.0) {
        gs->hist_gauge[gs->hist_count - 1] = gs->judge.gauge;
    } else if (gs->hist_count < GAUGE_HIST_MAX) {
        gs->hist_pos[gs->hist_count] = pos;
        gs->hist_gauge[gs->hist_count] = gs->judge.gauge;
        gs->hist_count++;
    } else {
        gs->hist_gauge[gs->hist_count - 1] = gs->judge.gauge;
    }
}

/* 判定コールバック → ヒット演出（playview 内の fx）へ橋渡し */
static void game_fx_on_judge(void *ud, int lane, int kind, int dir,
                             double diff_ms)
{
    GameSession *gs = (GameSession *)ud;
    (void)dir; (void)diff_ms;
    if (gs) playview_fx_hit(gs->view, lane, kind);
}

/* ---------------- ロード中画面（2026-12-09 本人依頼） ----------------
 * 譜面決定→プレイ開始はメインスレッドの同期ロードで、重い譜面
 * では画面が固まって見える。sound.c の進捗フック
 * （miyoo_load_progress_cb。従来このプラットフォームでは NULL）
 * を game_start の間だけ受け、SDL ウィンドウへ進捗画面を出す。
 * 描画はロード中のメインスレッドから直接行い、UI スレッドや
 * キー経路には一切触らない。game_start 終了時に必ず NULL へ
 * 戻す（演奏中のストリーミング追随ロードでもフックが呼ばれる
 * ため、戻し忘れるとプレイ画面にロード画面が被る）
 *
 * シェル進捗モード（game_set_load_shell_ui、2026-12-09 本人指示で
 * 追加）: 専用ロード画面をやめ、選曲画面の下部バーで進捗を示す
 * 方式。こちらでは描画せず進捗を記録するだけにし、ウィンドウは
 * 隠して生成する。finish はシェルがバックグラウンドスレッドで
 * 回すため、記録は mutex で保護し、SDL 描画 API は一切呼ばない
 * （BGA ロードはサーフェスまででテクスチャ化は演奏時の遅延
 * 生成、音源ロードはデコードのみ、という既存の分離に乗る） */
static GameSession *s_load_gs;
static char s_load_stage[64] = "";
static Uint32 s_load_last_draw;
/* ロード画面を実際に描いた回数（検証用: finish の終わりに
 * play.log へ出す。描画が進捗フックから回っていた証跡） */
static int s_load_draw_count;

/* ---- シェル側ロード進捗の記録（シェルモード専用） ----
 * 進捗の書き手は finish を回すスレッド（シェルがバックグラウンド
 * 化する）、読み手はシェル側のポーリング（メインスレッド）。
 * 記録はこの mutex で保護する */
static pthread_mutex_t s_lp_lock = PTHREAD_MUTEX_INITIALIZER;

/* 全体割合への換算バンド: バンク読み込みは内部で複数周する
 * （プローブ→本読み込み or 分割読み込みの初期ウィンドウ）ため、
 * 周回ごとにバンドを進める。BGA は数値が取れないので固定位置 */
#define LP_BAND0_LO 0.02
#define LP_BAND0_HI 0.25
#define LP_BAND1_LO 0.25
#define LP_BAND1_HI 0.90
#define LP_BGA_FRAC 0.93

static void load_rec_stage(GameSession *gs, const char *stage)
{
    pthread_mutex_lock(&s_lp_lock);
    snprintf(gs->lp_stage, sizeof gs->lp_stage, "%s", stage);
    gs->lp_done = 0;
    gs->lp_total = 0;
    gs->lp_last_done = 0;
    gs->lp_last_total = 0;
    if (strcmp(stage, "BGAを準備しています") == 0 &&
        gs->lp_fraction < LP_BGA_FRAC)
        gs->lp_fraction = LP_BGA_FRAC;
    pthread_mutex_unlock(&s_lp_lock);
}

static void load_rec_progress(GameSession *gs, int done, int total)
{
    pthread_mutex_lock(&s_lp_lock);
    gs->lp_done = done;
    gs->lp_total = total;
    if (total > 0) {
        /* done の巻き戻り／total の変化は次の周回とみなす */
        if ((gs->lp_last_total > 0 && total != gs->lp_last_total) ||
            done < gs->lp_last_done) {
            if (gs->lp_band < 1) gs->lp_band = 1;
        }
        double lo = gs->lp_band ? LP_BAND1_LO : LP_BAND0_LO;
        double hi = gs->lp_band ? LP_BAND1_HI : LP_BAND0_HI;
        double f = lo + (hi - lo) * ((double)done / (double)total);
        if (f > gs->lp_fraction) gs->lp_fraction = f;  /* 単調増加 */
    }
    gs->lp_last_done = done;
    gs->lp_last_total = total;
    pthread_mutex_unlock(&s_lp_lock);
}

static void load_rec_begin(GameSession *gs, const char *stage)
{
    pthread_mutex_lock(&s_lp_lock);
    snprintf(gs->lp_stage, sizeof gs->lp_stage, "%s", stage);
    gs->lp_done = 0;
    gs->lp_total = 0;
    gs->lp_fraction = 0.0;
    gs->lp_active = 1;
    gs->lp_finished = 0;
    gs->lp_band = 0;
    gs->lp_last_done = 0;
    gs->lp_last_total = 0;
    pthread_mutex_unlock(&s_lp_lock);
}

static void load_rec_finish(GameSession *gs)
{
    pthread_mutex_lock(&s_lp_lock);
    gs->lp_fraction = 1.0;
    gs->lp_finished = 1;
    gs->lp_active = 0;
    pthread_mutex_unlock(&s_lp_lock);
}

void game_set_load_shell_ui(GameSession *gs, int on)
{
    if (gs) gs->load_shell_ui = on ? 1 : 0;
}

void game_get_load_progress(const GameSession *gs,
                            GameLoadProgress *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!gs) return;
    /* 読み手はメインスレッド、書き手はロードスレッド。記録は
     * mutex で保護する（gs は読み取り時も生きている前提で、
     * ロック取得に非 const が要るためキャストする） */
    pthread_mutex_lock(&s_lp_lock);
    snprintf(out->stage, sizeof out->stage, "%s", gs->lp_stage);
    out->done = gs->lp_done;
    out->total = gs->lp_total;
    out->fraction = gs->lp_fraction;
    out->active = gs->lp_active;
    out->finished = gs->lp_finished;
    pthread_mutex_unlock(&s_lp_lock);
}

void game_present_window(GameSession *gs)
{
    if (!gs || !gs->win) return;
    SDL_ShowWindow(gs->win);
    SDL_RaiseWindow(gs->win);
    SDL_SetWindowInputFocus(gs->win);
    /* プレイ画面が表に出るこの時点でポインタを隠す。内部
     * キャッシュと同値でも実状態へ反映させるため強制再描画 */
    gs->window_focused = 1;
    cursor_force_reapply(gs);
    game_log("window: presented (shell load mode)");
}

static void game_load_progress(int done, int total)
{
    GameSession *gs = s_load_gs;
    if (!gs || !gs->chart) return;
    /* シェルモード: 描かずに記録だけする（描画は選曲画面側の
     * プログレスバーが担う。SDL 描画をロードスレッドから
     * 行わないための分岐でもある） */
    if (gs->load_shell_ui) {
        load_rec_progress(gs, done, total);
        return;
    }
    if (!gs->view) return;
    Uint32 now = SDL_GetTicks();
    /* 進捗は定義単位で頻繁に来るため、描画は 40ms 間隔＋
     * 各ループの最初と最後は必ず描く */
    if (done > 1 && done < total && now - s_load_last_draw < 40)
        return;
    s_load_last_draw = now;
    s_load_draw_count++;
    /* 工程名の内部キーは日本語原文のまま保持し（load_rec_stage の
     * 判定が原文に依存する）、描画の直前で表示言語へ訳す */
    playview_draw_loading(gs->view, gs->chart, tr(s_load_stage),
                          done, total);
}

/* 工程の切り替え（文言のみの工程はこちらで1枚描く。
 * シェルモードでは記録のみ） */
static void game_load_stage(GameSession *gs, const char *stage)
{
    snprintf(s_load_stage, sizeof s_load_stage, "%s", stage);
    if (!gs) return;
    if (gs->load_shell_ui) {
        load_rec_stage(gs, stage);
        return;
    }
    if (!gs->view || !gs->chart) return;
    s_load_last_draw = SDL_GetTicks();
    s_load_draw_count++;
    playview_draw_loading(gs->view, gs->chart, tr(s_load_stage), -1, 0);
}

/* begin だけ済んで finish に進まなかった場合の後始末
 * （view/renderer/window/chart だけが生きている中間状態の解放。
 * session_teardown は started==0 で何もしないため、こちらで
 * 明示的に片付ける） */
static void load_partial_cleanup(GameSession *gs)
{
    if (!gs || !gs->load_pending) return;
    cursor_apply(gs, 0); /* 念のため表示へ戻す */
    if (s_load_gs == gs) s_load_gs = NULL;
    if (gs->view) { playview_destroy(gs->view); gs->view = NULL; }
    if (gs->ren) { SDL_DestroyRenderer(gs->ren); gs->ren = NULL; }
    if (gs->win) { SDL_DestroyWindow(gs->win); gs->win = NULL; }
    if (gs->chart) { bms_free(gs->chart); gs->chart = NULL; }
    gs->load_pending = 0;
}

/* 開始処理の前半: 譜面パース＋SDL ウィンドウ／レンダラ生成＋
 * PlayView 生成＋ロード画面の初描画まで。重いロード（音源
 * バンク／BGA）は game_finish_load 側に分けてある。分けた理由:
 * メインスレッドが同期ロードで塞がっている間は、生成した SDL
 * ウィンドウが画面上に現れない（2026-12-09 実測: ロード全期間
 * ウィンドウ数 0、loadtime 記録直後に初めて出現）。シェルが
 * begin の直後に AppKit 経由でウィンドウを前面に出し、ラン
 * ループを1ターン回してから finish を呼ぶことで、ロード画面
 * が決定直後から実際に見えるようにする */
int game_begin_load(GameSession *gs, const char *chart_path, int autoplay,
                    int margin_mode, int header_mode,
                    double hispeed,
                    int master_volume, int offset_ms,
                    char *err, int err_size)
{
    if (err && err_size > 0) err[0] = '\0';
    if (!gs || !chart_path) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size, "invalid argument");
        return 0;
    }
    /* キーコンフィグはセッションをまたいで保持する */
    Config saved_key_cfg;
    int saved_key_valid = gs->key_cfg_valid;
    if (saved_key_valid) saved_key_cfg = gs->key_cfg;
    int saved_dark = gs->dark_mode;
    /* ウィンドウフレーム指定も開始をまたいで保持する */
    int saved_frame_valid = gs->win_frame_valid;
    int saved_fx = gs->win_x, saved_fy = gs->win_y;
    int saved_fw = gs->win_w, saved_fh = gs->win_h;
    int saved_jyoff = gs->judge_y_offset;
    /* HS方式も開始をまたいで保持する */
    int saved_hs_mode = gs->hs_mode;
    int saved_display_ms = gs->display_time_ms;
    /* シェル進捗モードの指定も開始をまたいで保持する
     * （game_set_load_shell_ui は begin の前に呼ばれるため） */
    int saved_shell_ui = gs->load_shell_ui;
    /* 生成映像の設定・次ロード用ライブ注入設定・フレーム
     * 受け渡し状態（ロック／ステージング）も保持する
     * （game_set_gen_bga / game_set_genbga_live は begin の
     * 前に呼ばれる。所有権はセッションのまま移す） */
    int saved_gen_bga = gs->gen_bga;
    int saved_play_movie = gs->play_movie;
    int saved_fast_slow = gs->show_fast_slow;
    int saved_live_enable = gs->genbga_live_enable;
    int saved_live_w = gs->genbga_live_w;
    int saved_live_h = gs->genbga_live_h;
    unsigned char *saved_stage[GENBGA_QUEUE_MAX];
    for (int i = 0; i < GENBGA_QUEUE_MAX; i++)
        saved_stage[i] = gs->genbga_stage[i];
    int saved_stage_w = gs->genbga_stage_w;
    int saved_stage_h = gs->genbga_stage_h;

    /* 前のプレイの BGM テールが残っていたらここで止める
     * （リザルトを離れずに次のプレイへ来た場合の持ち越し防止） */
    game_stop_tail();
    load_partial_cleanup(gs);
    session_teardown(gs);
    /* pos_ms を含む初期化は、外部スレッドの game_pos_ms /
     * game_genbga_push_frame と競合しないようロック下で行う。
     * 前曲の未反映フレームは持ち越さない（dirty は落とす） */
    genbga_lock(gs);
    memset(gs, 0, sizeof *gs);
    gs->genbga_lock = g_genbga_mutex;
    for (int i = 0; i < GENBGA_QUEUE_MAX; i++)
        gs->genbga_stage[i] = saved_stage[i];
    gs->genbga_stage_w = saved_stage_w;
    gs->genbga_stage_h = saved_stage_h;
    gs->genbga_queue_head = 0;
    gs->genbga_queue_count = 0;
    gs->pos_ms = -1.0;
    genbga_unlock(gs);
    gs->dark_mode = saved_dark;
    gs->win_frame_valid = saved_frame_valid;
    gs->win_x = saved_fx; gs->win_y = saved_fy;
    gs->win_w = saved_fw; gs->win_h = saved_fh;
    gs->judge_y_offset = saved_jyoff;
    gs->hs_mode = saved_hs_mode;
    gs->display_time_ms = saved_display_ms;
    gs->load_shell_ui = saved_shell_ui;
    gs->gen_bga = saved_gen_bga;
    gs->play_movie = saved_play_movie;
    gs->show_fast_slow = saved_fast_slow;
    gs->genbga_live_enable = saved_live_enable;
    gs->genbga_live_w = saved_live_w;
    gs->genbga_live_h = saved_live_h;
    if (saved_key_valid) {
        gs->key_cfg = saved_key_cfg;
        gs->key_cfg_valid = 1;
    } else {
        config_defaults(&gs->key_cfg);
        gs->key_cfg_valid = 1;
    }
    gs->state = GAME_RUNNING;
    gs->autoplay = autoplay ? 1 : 0;
    gs->autoplay_used = gs->autoplay;
    gs->hispeed = (hispeed >= 0.25 && hispeed <= 4.0) ? hispeed : 1.0;
    if (offset_ms < -200) offset_ms = -200;
    if (offset_ms > 200) offset_ms = 200;
    gs->offset_ms = offset_ms;
    if (master_volume < 0) master_volume = 0;
    if (master_volume > 100) master_volume = 100;
    gs->last_poor_ms = -1.0;

    /* finish 側で要る引数と計測起点をセッションへ預ける */
    gs->ld_margin_mode = margin_mode;
    gs->ld_header_mode = header_mode;
    gs->ld_master_volume = master_volume;
    snprintf(gs->ld_path, sizeof gs->ld_path, "%s", chart_path);

    /* ロード所要時間の実測（工程別。play.log の loadtime 行） */
    gs->ld_t_entry = SDL_GetTicks();

    char lerr[256];
    gs->chart = chart_load(chart_path, lerr, sizeof lerr);
    gs->ld_t_chart = SDL_GetTicks();
    if (!gs->chart) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size, "chart load failed: %s", lerr);
        game_log("start failed: %s", lerr);
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS) != 0) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size, "SDL_Init: %s", SDL_GetError());
        bms_free(gs->chart); gs->chart = NULL;
        return 0;
    }
    /* テクスチャのスケーリングを線形補間にする（SDL 既定は nearest で、
     * 論理→出力の変換や BGA フィット時に輪郭が荒れる）。テクスチャ
     * 生成前に設定する必要があるため、ウィンドウ生成より前に置く */
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    /* ALLOW_HIGHDPI: Retina では drawable がポイント数の2倍になり、
     * 1280x720pt のウィンドウでも 2560x1440 でネイティブ描画される。
     * 無いと出力が 1280x720 に落ち、OS に2倍拡大されて全体が荒れる
     * （2026-12-06 実測: フラグなし出力 1280x720 / あり 2560x1440） */
    /* シェル進捗モードではウィンドウを隠して生成する: ロード中は
     * 選曲画面が表に出続けるため、SDL ウィンドウはロード完了後の
     * game_present_window まで画面に出さない */
    Uint32 shown_flag = gs->load_shell_ui ? SDL_WINDOW_HIDDEN
                                          : SDL_WINDOW_SHOWN;
    if (gs->win_frame_valid) {
        /* シェルと同じフレームで枠なしで開く: 別ウィンドウが
         * 開いたように見せず、同じ画面で中身だけ切り替わる
         * 見た目にする（2026-12-07 本人要望）。座標は SDL の
         * ウィンドウ座標（メインディスプレイ左上原点・
         * ポイント）で受け取る。Cocoa の NSWindow.frame
         * （左下原点）からの変換は Swift 側で行う */
        gs->win = SDL_CreateWindow("FUEKEY169",
                                   gs->win_x, gs->win_y,
                                   gs->win_w, gs->win_h,
                                   shown_flag |
                                   SDL_WINDOW_ALLOW_HIGHDPI |
                                   SDL_WINDOW_BORDERLESS);
        game_log("window frame: shell (%d,%d %dx%d)",
                 gs->win_x, gs->win_y, gs->win_w, gs->win_h);
    } else {
        gs->win = SDL_CreateWindow("FUEKEY169",
                                   SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED,
                                   WIN_W, WIN_H,
                                   shown_flag |
                                   SDL_WINDOW_ALLOW_HIGHDPI);
    }
    if (!gs->win) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size, "window: %s", SDL_GetError());
        bms_free(gs->chart); gs->chart = NULL;
        return 0;
    }
    /* SwiftUI シェル併設時はシェル側ウィンドウが key window の
     * ままだと SDL ウィンドウへキーイベントが届かない。生成直後に
     * 前面化と入力フォーカス取得を明示する（これでも届かない環境
     * 向けに、シェルの NSEvent 監視から game_key_event で注入する
     * 経路も併設している）。シェル進捗モードでは前面化は
     * game_present_window へ送る */
    if (!gs->load_shell_ui) {
        SDL_RaiseWindow(gs->win);
        SDL_SetWindowInputFocus(gs->win);
    }
    gs->ren = SDL_CreateRenderer(gs->win, -1,
                                 SDL_RENDERER_ACCELERATED |
                                 SDL_RENDERER_PRESENTVSYNC);
    if (!gs->ren)
        gs->ren = SDL_CreateRenderer(gs->win, -1, SDL_RENDERER_SOFTWARE);
    if (!gs->ren) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size, "renderer: %s", SDL_GetError());
        SDL_DestroyWindow(gs->win); gs->win = NULL;
        bms_free(gs->chart); gs->chart = NULL;
        return 0;
    }
    SDL_RenderSetLogicalSize(gs->ren, LOGICAL_W, LOGICAL_H);
    SDL_SetRenderDrawBlendMode(gs->ren, SDL_BLENDMODE_BLEND);
    {
        int ow = 0, oh = 0, ww = 0, wh = 0;
        SDL_GetRendererOutputSize(gs->ren, &ow, &oh);
        SDL_GetWindowSize(gs->win, &ww, &wh);
        game_log("renderer output: %dx%d (window %dx%d pt, logical %dx%d)",
                 ow, oh, ww, wh, LOGICAL_W, LOGICAL_H);
    }
    /* テキスト入力は使わない。StartTextInput すると SDL ビューが
     * IME の入力先になり、プレイ中のレーンキーで日本語入力の
     * 予測変換ウィンドウが画面左上に出てしまう（2026-12-19
     * 本人報告）。キーイベント自体はテキスト入力なしで届くし、
     * 本線はシェルの NSEvent 注入経路。検索欄の IME はシェル
     * ウィンドウ側なので影響しない */
    SDL_StopTextInput();
    gs->ld_t_window = SDL_GetTicks();

    /* ロード中画面のために PlayView をここで生成する（従来は
     * BGA ロード後）。生成はレンダラだけに依存し、配色等の
     * セッタは従来位置（後段）でもそのまま適用される。ロード
     * 画面の配色だけ先に dark_mode を反映しておく */
    gs->view = playview_create(gs->ren);
    if (!gs->view) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size, "playview create failed");
        SDL_DestroyRenderer(gs->ren); gs->ren = NULL;
        SDL_DestroyWindow(gs->win); gs->win = NULL;
        bms_free(gs->chart); gs->chart = NULL;
        return 0;
    }
    playview_set_dark_mode(gs->view, gs->dark_mode);
    s_load_gs = gs;
    s_load_draw_count = 0;
    if (gs->load_shell_ui) {
        /* シェルモード: 初描画の代わりに進捗記録を開始する */
        load_rec_begin(gs, "読み込み中");
        game_log("loadui: shell progress mode (window hidden)");
    } else {
        game_load_stage(gs, "読み込み中");
    }
    gs->load_pending = 1;
    return 1;
}

/* 開始処理の後半: 音声初期化→音源バンク→BGA→判定・プレイヤー
 * 初期化→演奏開始。begin でウィンドウとロード画面を用意し、
 * シェルがウィンドウを前面に出した後に呼ばれる前提。この間の
 * 進捗描画は、既に画面に出ているウィンドウへ present される */
int game_finish_load(GameSession *gs, char *err, int err_size)
{
    if (err && err_size > 0) err[0] = '\0';
    if (!gs || !gs->load_pending) {
        if (err && err_size > 0)
            snprintf(err, (size_t)err_size,
                     "finish without begin");
        return 0;
    }
    gs->load_pending = 0;
    char lerr[256];
    int master_volume = gs->ld_master_volume;

    /* 音: 実デバイスを開く。失敗したら手動モード（無音＋壁時計駆動） */
    gs->audio_device = sound_init();
    /* マスターボリューム（config の master_volume %）を開始時に反映。
     * 手動モードでもミキサのマスター段へ効く */
    sound_set_master_volume(master_volume / 100.0);
    {
        MixerStats ms;
        mixer_stats_get(&ms);
        (void)ms;
    }
    game_log("audio: %s (driver=%s)", gs->audio_device ? "device" : "manual",
             SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver()
                                         : "(none)");
    Uint32 t_audio = SDL_GetTicks();

    /* 音源バンク: 進捗フックをこの間だけ有効化する */
    game_load_stage(gs, "音源を読み込んでいます");
    miyoo_load_progress_cb = game_load_progress;
    gs->bank = calloc(1, sizeof(SoundBank));
    if (!bank_load(gs->bank, gs->chart, lerr, sizeof lerr)) {
        game_log("bank_load failed (continuing silent): %s", lerr);
    } else {
        game_log("bank: loaded=%d failed=%d bytes=%zu streaming=%d",
                 gs->bank->loaded_count, gs->bank->failed_count,
                 gs->bank->total_bytes, gs->bank->streaming);
    }
    Uint32 t_bank = SDL_GetTicks();

    /* BGA: 進捗が数値で取れない工程なので文言のみ */
    game_load_stage(gs, "BGAを準備しています");
    gs->bga = calloc(1, sizeof(BgaBank));
    bga_bank_load_ex(gs->bga, gs->chart, gs->play_movie);
    game_log("bga: loaded=%d movies=%d", gs->bga->loaded_count,
             gs->bga->movie_count);
    /* 生成映像（config の gen_bga）: シェルがリアルタイム描画
     * する映像を疑似・土台 BGA としてライブ注入する。条件
     * （ON・ライブ設定あり・読み込めた土台 BGA が無い）は
     * ここ＋bga_inject_genbga_live 側で判定する。square 判定
     * ログより前に行うため、注入されれば 1:1 レイアウト判定
     * にも乗る。ライブ設定はこのロードで消費する（次の曲へ
     * 持ち越さない。ステージングバッファは演奏中保持する） */
    if (gs->genbga_live_enable) {
        if (gs->gen_bga) {
            int gid = bga_inject_genbga_live(gs->bga, gs->chart,
                                             gs->genbga_live_w,
                                             gs->genbga_live_h);
            if (gid >= 0)
                game_log("genbga: injected live id=%d %dx%d", gid,
                         gs->bga->images[gid].src_w,
                         gs->bga->images[gid].src_h);
            else
                game_log("genbga: live not injected %dx%d",
                         gs->genbga_live_w, gs->genbga_live_h);
        } else {
            game_log("genbga: disabled (gen_bga=0), skipped live %dx%d",
                     gs->genbga_live_w, gs->genbga_live_h);
        }
        gs->genbga_live_enable = 0;
    }
    Uint32 t_bga = SDL_GetTicks();
    /* フックは必ず戻す（演奏中の追随ロードで呼ばれ得るため） */
    miyoo_load_progress_cb = NULL;
    s_load_gs = NULL;

    judge_init(&gs->judge, gs->chart);
    gs->judge_ready = 1;
    player_init(&gs->player, gs->chart, gs->bank);
    gs->player.autoplay_notes = gs->autoplay ? 1 : 0;
    rewind_init(&gs->rewind, gs->chart, &gs->judge);
    gs->rewind_ready = 1;

    if (gs->autoplay) gs->sim = sim_build(gs->chart, &gs->sim_count);

    /* PlayView はロード中画面のために前段で生成済み */
    playview_set_margin_mode(gs->view, gs->ld_margin_mode);
    playview_set_header_mode(gs->view, gs->ld_header_mode);
    playview_set_dark_mode(gs->view, gs->dark_mode);
    playview_set_judge_y_offset(gs->view, gs->judge_y_offset);
    playview_set_show_fast_slow(gs->view, gs->show_fast_slow);
    playview_set_key_config(gs->view, &gs->key_cfg);
    /* ヒット演出: 判定確定のたびに playview 内の fx へ橋渡しする */
    gs->judge.on_judge = game_fx_on_judge;
    gs->judge.ud = gs;

    player_start(&gs->player, sound_clock_frames());
    sound_clock_guard_arm(&gs->guard, sound_clock_frames(), SDL_GetTicks());
    gs->guard_wall0 = SDL_GetTicks();
    gs->wall_last = SDL_GetPerformanceCounter();
    gs->pressed_count = 0;
    gs->heartbeat_last = SDL_GetTicks();
    gs->started = 1;
    /* 演奏開始: ポインタを隠す。シェルモードでは本関数が背景
     * スレッドで走りウィンドウもまだ非表示のため、ここでは
     * 触らず game_present_window（メインスレッド）で隠す */
    if (!gs->load_shell_ui) cursor_sync(gs);
    game_set_pos_ms(gs, -gs->player.lead_in_ms);

    {
        Uint32 t_end = SDL_GetTicks();
        game_log("loadtime: chart=%ums window=%ums audio=%ums "
                 "bank=%ums bga=%ums rest=%ums total=%ums",
                 (unsigned)(gs->ld_t_chart - gs->ld_t_entry),
                 (unsigned)(gs->ld_t_window - gs->ld_t_chart),
                 (unsigned)(t_audio - gs->ld_t_window),
                 (unsigned)(t_bank - t_audio),
                 (unsigned)(t_bga - t_bank),
                 (unsigned)(t_end - t_bga),
                 (unsigned)(t_end - gs->ld_t_entry));
    }
    if (gs->load_shell_ui) load_rec_finish(gs);
    game_log("loadscreen: presented %d frames", s_load_draw_count);
    {
        int bw = 0, bh = 0;
        int square = playview_square_bga_layout(gs->chart, gs->bga,
                                                &bw, &bh);
        game_log("layout: square_bga=%d (base %dx%d key_mode=%d)",
                 square, bw, bh, gs->chart->key_mode);
    }
    game_log("start: %s (notes=%d key_mode=%d autoplay=%d margin=%d "
             "header=%d hispeed=%.2f hs_mode=%d display=%dms "
             "eff_hispeed=%.3f volume=%d%% offset=%+dms "
             "duration=%.0fms)",
             gs->ld_path, gs->chart->note_count, gs->chart->key_mode,
             gs->autoplay, gs->ld_margin_mode, gs->ld_header_mode,
             gs->hispeed, gs->hs_mode, gs->display_time_ms,
             session_effective_hispeed(gs),
             master_volume, gs->offset_ms, gs->chart->duration_ms);
    return 1;
}

/* 一括版（テスト等の従来呼び出し用）: begin→finish を連続で回す。
 * シェル経由の開始は、間にウィンドウの前面化を挟むため
 * begin/finish を分けて呼ぶ */
int game_start(GameSession *gs, const char *chart_path, int autoplay,
               int margin_mode, int header_mode,
               double hispeed,
               int master_volume, int offset_ms,
               char *err, int err_size)
{
    if (!game_begin_load(gs, chart_path, autoplay, margin_mode,
                         header_mode, hispeed, master_volume, offset_ms,
                         err, err_size))
        return 0;
    return game_finish_load(gs, err, err_size);
}

static void do_pause(GameSession *gs, int paused)
{
    if (gs->paused == paused) return;
    gs->paused = paused;
    if (gs->audio_device) sound_set_paused(paused);
    /* ポーズ中はポインタを表示し、再開で再び隠す */
    cursor_sync(gs);
    game_log("pause: %d", paused);
}

static void do_rewind(GameSession *gs, int back)
{
    if (!gs->rewind_ready) return;
    uint64_t clock = sound_clock_frames();
    double lp = gs->last_poor_ms;
    int m = rewind_back(&gs->rewind, &gs->judge, &gs->player, back, clock,
                        &lp);
    if (m >= 0) {
        playview_fx_clear(gs->view);   /* 巻き戻しで演出も消す */
        /* 生成映像の未来フレームも捨てる（シェルの検出待ちに
         * しない。ポンプは位置の巻き戻しを見て再描画する） */
        game_genbga_clear_frames(gs);
        gs->last_poor_ms = lp;
        gs->prev_poor = gs->judge.count[JUDGE_POOR];
        /* ゲージ履歴も復元位置より後を切り捨て、コンボ切れ検出の
         * 基準を復元後のコンボへ合わせ直す */
        double pos = player_pos_ms(&gs->player, clock);
        hist_truncate(gs, pos);
        gs->hist_prev_combo = gs->judge.combo;
        /* オートプレイの sim カーソルも巻き戻す */
        gs->sim_idx = 0;
        while (gs->sim_idx < gs->sim_count &&
               gs->sim[gs->sim_idx].time <= pos)
            gs->sim_idx++;
        game_log("rewind: back=%d -> measure %d (pos=%.0fms)", back, m, pos);
    }
}

/* プレイ中のオートプレイ切替（Tab、2026-12-08 本人依頼）。
 * ON にした瞬間から sim による自動打鍵＋キー音へ切り替わり、
 * OFF で手入力へ戻る。一度でも ON になったプレイは結果の
 * autoplay フラグ（autoplay_used）を立て、ベスト記録の対象外
 * にする（開始時オートプレイと同じ既存ルール） */
static void do_autoplay_toggle(GameSession *gs)
{
    gs->autoplay = !gs->autoplay;
    gs->player.autoplay_notes = gs->autoplay ? 1 : 0;
    if (gs->autoplay) {
        gs->autoplay_used = 1;
        if (!gs->sim) gs->sim = sim_build(gs->chart, &gs->sim_count);
        double jpos = gs->pos_ms + (double)gs->offset_ms;
        gs->sim_idx = 0;
        while (gs->sim_idx < gs->sim_count &&
               gs->sim[gs->sim_idx].time <= jpos)
            gs->sim_idx++;
    }
    playview_toast(gs->view, gs->autoplay ? "AUTOPLAY ON" : "AUTOPLAY OFF",
                   gs->pos_ms);
    game_log("autoplay toggled: %s (pos=%.0fms)",
             gs->autoplay ? "on" : "off", gs->pos_ms);
}

/* HS 変更のフィードバック表示（現在値をトーストで出す。
 * 2026-12-08 本人依頼: プレイ中に変更できているか画面で
 * 分かるようにする） */
static void hs_toast(GameSession *gs)
{
    char buf[64];
    if (gs->hs_mode == 1)
        snprintf(buf, sizeof buf, "DISPLAY TIME %d ms",
                 gs->display_time_ms);
    else
        snprintf(buf, sizeof buf, "HI-SPEED %.2f", gs->hispeed);
    playview_toast(gs->view, buf, gs->pos_ms);
}

static void handle_keycode(GameSession *gs, SDL_Keycode key,
                           int down, int repeat)
{
    if (down && repeat) return;

    /* 二重配信の無害化（2026-12-08）: SDL イベント経路とシェル
     * 注入経路は、環境によって両方から同じキーが届き得る。
     * 振り分け（どちらか一方だけを使う）は過去2回とも実機で
     * 塞がったため、両経路とも生かした上で、ここで押下状態を
     * 見て重複を捨てる方式に変えた:
     *   - 押下済みキーの down は捨てる（判定の二重発火、P や
     *     Tab のトグル往復、HS の二重ステップを防ぐ）
     *   - 対になる down が無い up は捨てる
     * 解放の取りこぼし（別アプリ前面で離した等）で状態が固着
     * しないよう、フォーカス喪失時に全キーの解放を合成する
     * （game_tick の FOCUS_LOST 処理） */
    if (down) {
        for (int i = 0; i < gs->pressed_count; i++) {
            if (gs->pressed[i] == key) {
                game_log("key dup down ignored: %s",
                         SDL_GetKeyName(key));
                return;
            }
        }
        if (gs->pressed_count < KEY_PRESSED_MAX)
            gs->pressed[gs->pressed_count++] = key;
    } else {
        int found = 0;
        for (int i = 0; i < gs->pressed_count; i++) {
            if (gs->pressed[i] == key) {
                gs->pressed[i] = gs->pressed[--gs->pressed_count];
                found = 1;
                break;
            }
        }
        if (!found) return;
    }

    if (down) {
        if (key == SDLK_ESCAPE) {
            /* Esc はポーズを経由せず即中断して曲選択へ戻る
             * （2026-12-07 本人指示。ポーズ切替は P のみ） */
            gs->abort_requested = 1;
            return;
        }
        if (key == SDLK_TAB) {
            do_autoplay_toggle(gs);
            return;
        }
        if (key == SDLK_p) {
            do_pause(gs, !gs->paused);
            return;
        }
        if (gs->paused) {
            if (key == SDLK_q) gs->abort_requested = 1;
            return;
        }
        if (key == SDLK_UP) {
            if (gs->hs_mode == 1) {
                /* 表示時間方式: 上 = 速く = 表示時間を短く
                 * （10ms 刻み） */
                gs->display_time_ms -= 10;
                if (gs->display_time_ms < HS_DISPLAY_MS_MIN)
                    gs->display_time_ms = HS_DISPLAY_MS_MIN;
            } else {
                gs->hispeed += 0.25;
                if (gs->hispeed > 4.0) gs->hispeed = 4.0;
            }
            hs_toast(gs);
            return;
        }
        if (key == SDLK_DOWN) {
            if (gs->hs_mode == 1) {
                gs->display_time_ms += 10;
                if (gs->display_time_ms > HS_DISPLAY_MS_MAX)
                    gs->display_time_ms = HS_DISPLAY_MS_MAX;
            } else {
                gs->hispeed -= 0.25;
                if (gs->hispeed < 0.25) gs->hispeed = 0.25;
            }
            hs_toast(gs);
            return;
        }
        if (!gs->autoplay) {
            if (key == SDLK_r) { do_rewind(gs, 1); return; }
            /* 1小節リワインドは 2026-12-09 の本人指示で
             * 「,」から R へ移設（「,」の割り当ては外した）。
             * 「.」（4小節リワインド）は、再プレイと誤認され
             * 誤爆しやすいという本人指示で同日に撤廃済み */
        }
    }
    if (gs->paused || gs->autoplay) return;

    int lane = keycfg_lane_for_key(&gs->key_cfg,
                                   gs->chart ? gs->chart->key_mode : 7,
                                   key);
    if (lane < 0) return;
    double pos = gs->pos_ms;
    /* 判定に使う時刻はオフセット込み（Miyoo版の jpos と同じ流儀）。
     * キー音の発火判定もこの時刻基準になる */
    double jpos = pos + (double)gs->offset_ms;
    if (down) {
        JudgeEvent ev;
        judge_press(&gs->judge, lane, jpos, &ev);
        /* 診断用: 手動押下の判定結果（種別・ずれ・位置）を play.log に
         * 残す。キー配信は届いているのに判定が立たない、という報告を
         * 次回セッションで実測切り分けするため（2026-12-06 追加。
         * 空POOR は kind=JUDGE_EMPTY_POOR、窓外は diff が大きく出る） */
        game_log("judge: lane=%d kind=%d diff=%.0f pos=%.0f",
                 lane, ev.kind, ev.diff_ms, jpos);
        float gain = (float)(gs->chart->volwav > 0 ? gs->chart->volwav : 100)
                     / 100.0f;
        if (ev.wav >= 0) mixer_play_slice(gs->bank, ev.wav, gain,
                                           ev.wav_offset_ms, ev.wav_cont,
                                           ev.wav_end_ms);
        for (int i = 0; i < ev.add_count; i++)
            if (ev.add_wav[i] >= 0) mixer_play(gs->bank, ev.add_wav[i], gain);
        gs->player.flash_until[lane] = pos + 90.0;
    } else {
        judge_release(&gs->judge, lane, jpos);
    }
}

static void handle_key(GameSession *gs, const SDL_KeyboardEvent *ke, int down)
{
    /* 診断用: SDL 経路で届いたキーもログに残す（注入経路の
     * key_event (shell) と対で読むことで、どちらの経路で届いたか／
     * どちらも届いていないかを実測で切り分けられるように） */
    if (!(down && ke->repeat)) {
        int lane = (gs->chart && !gs->autoplay)
            ? keycfg_lane_for_key(&gs->key_cfg, gs->chart->key_mode,
                                  ke->keysym.sym)
            : -1;
        game_log("key_event (sdl): %s %s lane=%d",
                 SDL_GetKeyName(ke->keysym.sym), down ? "down" : "up", lane);
    }
    handle_keycode(gs, ke->keysym.sym, down, ke->repeat);
}

void game_key_event(GameSession *gs, const char *sdl_key_name, int down)
{
    if (!gs || !sdl_key_name || !sdl_key_name[0]) return;
    if (!gs->started || gs->state != GAME_RUNNING) return;
    SDL_Keycode key = SDL_GetKeyFromName(sdl_key_name);
    if (key == SDLK_UNKNOWN) return;
    /* 診断用: 注入経路で届いたキーはログに残す（FUEKEY169_PLAY_LOG
     * 指定時にファイルでも追える）。レーン解決結果も併記する */
    int lane = (gs->chart && !gs->autoplay)
        ? keycfg_lane_for_key(&gs->key_cfg, gs->chart->key_mode, key)
        : -1;
    game_log("key_event (shell): %s %s lane=%d", sdl_key_name,
             down ? "down" : "up", lane);
    handle_keycode(gs, key, down, 0);
}

int game_sdl_has_keyboard_focus(const GameSession *gs)
{
    if (!gs || !gs->win) return 0;
    return SDL_GetKeyboardFocus() == gs->win;
}

int game_tick(GameSession *gs)
{
    if (!gs) return GAME_ABORTED;
    if (gs->state != GAME_RUNNING) return gs->state;
    if (!gs->started) return GAME_ABORTED;

    /* ポインタの希望状態をセッション状態へ毎フレーム同期する
     * （状態遷移の取りこぼし防止。OS 実状態への強制反映は
     * ウィンドウ表示・フォーカス復帰時の cursor_force_reapply
     * が担う。ずれが無ければ無コスト） */
    cursor_sync(gs);

    /* --- イベント --- */
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT:
            gs->abort_requested = 1;
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_CLOSE)
                gs->abort_requested = 1;
            else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                game_log("window: focus gained");
                gs->window_focused = 1;
                cursor_force_reapply(gs);
            } else if (e.window.event == SDL_WINDOWEVENT_ENTER) {
                /* マウスがプレイウィンドウへ戻った時点で実状態へ
                 * 反映し直す（演奏中は隠れたままになる） */
                cursor_force_reapply(gs);
            } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                game_log("window: focus lost");
                /* 別アプリや選曲ウィンドウで隠れたままにしない */
                gs->window_focused = 0;
                cursor_sync(gs);
                /* フォーカスを失っている間に離されたキーは
                 * keyup が届かないため、押下状態が固着して
                 * そのキーが以後効かなくなる。全キーの解放を
                 * 合成して状態と判定（LN保持）を揃える */
                SDL_Keycode held[KEY_PRESSED_MAX];
                int held_count = gs->pressed_count;
                for (int i = 0; i < held_count; i++)
                    held[i] = gs->pressed[i];
                for (int i = 0; i < held_count; i++)
                    handle_keycode(gs, held[i], 0, 0);
            }
            break;
        case SDL_KEYDOWN:
            handle_key(gs, &e.key, 1);
            break;
        case SDL_KEYUP:
            handle_key(gs, &e.key, 0);
            break;
        default:
            break;
        }
    }
    if (gs->abort_requested) {
        game_log("aborted (pos=%.0fms)", gs->pos_ms);
        gs->state = GAME_ABORTED;
        hist_final_sample(gs);
        snapshot_result(gs);
        session_teardown(gs);
        return gs->state;
    }

    /* ハートビート（約10秒間隔）: 「キーが届かない」報告の
     * 切り分け用。pos が進み続けているのに key_event が無い
     * なら配信経路の問題、ハートビート自体が止まるなら tick
     * （メインスレッド）側の停止と分かる。sdl_focus は SDL の
     * 自己申告（参考値） */
    {
        Uint32 now = SDL_GetTicks();
        if (now - gs->heartbeat_last >= 10000) {
            gs->heartbeat_last = now;
            game_log("heartbeat: pos=%.0f paused=%d sdl_focus=%d",
                     gs->pos_ms, gs->paused,
                     gs->win ? (SDL_GetKeyboardFocus() == gs->win) : 0);
        }
    }

    /* --- クロック駆動 --- */
    if (!gs->audio_device) {
        /* 手動モード: ウォールクロックで pump する */
        Uint64 now = SDL_GetPerformanceCounter();
        double elapsed_ms = (double)(now - gs->wall_last) * 1000.0 /
                            (double)SDL_GetPerformanceFrequency();
        gs->wall_last = now;
        if (!gs->paused) {
            gs->wall_acc_frames += elapsed_ms * SOUND_RATE / 1000.0;
            int frames = (int)gs->wall_acc_frames;
            if (frames > 0) {
                gs->wall_acc_frames -= frames;
                if (frames > SOUND_RATE / 4) frames = SOUND_RATE / 4;
                sound_pump(frames);
            }
        }
    } else if (!gs->paused && !gs->guard_done) {
        /* 暴走ガード: 音声クロックが実時間を大きく上回るデバイスは
         * 手動モードへ落とす（Miyoo版で観測された故障の再発防止） */
        double ratio = 0;
        if (sound_clock_guard_check(&gs->guard, sound_clock_frames(),
                                    SDL_GetTicks(), &ratio)) {
            game_log("clock guard tripped (ratio=%.2f) -> manual", ratio);
            sound_force_manual();
            gs->audio_device = 0;
            gs->guard_done = 1;
            gs->wall_last = SDL_GetPerformanceCounter();
        }
    }

    uint64_t clock = sound_clock_frames();

    if (!gs->paused) {
        player_update(&gs->player, clock);
        double pos = player_pos_ms(&gs->player, clock);
        game_set_pos_ms(gs, pos);
        /* 判定系は jpos（pos＋判定オフセット）で駆動する（Miyoo版と
         * 同じ流儀）。オートプレイの sim イベントも jpos の時間軸で
         * 発火させるため、オフセットがあっても押下位置そのもの
         * （se->time）は変わらず判定は正確なままになる */
        double jpos = pos + (double)gs->offset_ms;
        judge_update(&gs->judge, jpos);

        if (gs->autoplay) {
            while (gs->sim_idx < gs->sim_count &&
                   gs->sim[gs->sim_idx].time <= jpos) {
                SimEvent *se = &gs->sim[gs->sim_idx];
                judge_update(&gs->judge, se->time);
                if (se->is_release)
                    judge_release(&gs->judge, se->lane, se->time);
                else {
                    JudgeEvent jev;
                    judge_press(&gs->judge, se->lane, se->time, &jev);
                }
                gs->sim_idx++;
            }
            judge_update(&gs->judge, jpos);
        }
        if (gs->bank && gs->bank->streaming)
            bank_stream_update(gs->bank, pos, 0);
        rewind_update(&gs->rewind, &gs->judge, jpos, gs->last_poor_ms);
        if (gs->judge.count[JUDGE_POOR] != gs->prev_poor) {
            gs->prev_poor = gs->judge.count[JUDGE_POOR];
            gs->last_poor_ms = jpos;
        }

        /* ゲージ履歴（リザルトの推移グラフ用）: 250ms 間隔で
         * サンプリングする。リワインドで pos が戻っていたら
         * 未来分を切り捨てる（do_rewind 側でも行うが安全側に
         * ここでも揃える）。コンボ切れは「前 tick はコンボが
         * あったのに今は 0」の遷移で検出する */
        hist_truncate(gs, pos);
        if (pos >= 0 &&
            (gs->hist_count == 0 ||
             pos - gs->hist_pos[gs->hist_count - 1] >=
                 GAUGE_HIST_INTERVAL_MS) &&
            gs->hist_count < GAUGE_HIST_MAX) {
            gs->hist_pos[gs->hist_count] = pos;
            gs->hist_gauge[gs->hist_count] = gs->judge.gauge;
            gs->hist_count++;
        }
        if (gs->hist_prev_combo > 0 && gs->judge.combo == 0 &&
            pos >= 0 && gs->break_count < COMBO_BREAK_MAX)
            gs->break_pos[gs->break_count++] = pos;
        gs->hist_prev_combo = gs->judge.combo;
    }

    /* 生成映像フレームの反映: 時刻付きキューから、対象時刻が
     * 譜面位置 + 半tick（60Hz tick の量子化誤差を前後均等に
     * する）以内で最も新しいフレームを選び、描画前にメイン
     * スレッド側で surf/テクスチャへ反映する。選んだフレーム
     * 以前は捨て、未来のフレームは次 tick 以降に残す。
     * 拍頭フレームは対象時刻 = 拍時刻で積まれるため、切り替え
     * は tick 量子化の ±8.3ms 以内で拍に合う。bga がまだ無い
     * 間はキューを保持し、ロード後の初 tick で反映する */
    if (gs->bga) {
        genbga_lock(gs);
        if (gs->genbga_remove_pending) {
            gs->genbga_remove_pending = 0;
            gs->genbga_queue_count = 0;
            genbga_unlock(gs);
            bga_remove_genbga_live(gs->bga, gs->chart);
            genbga_lock(gs);
        }
        int pick = -1; /* キュー内オフセット（0=最古） */
        for (int i = 0; i < gs->genbga_queue_count; i++) {
            int idx = (gs->genbga_queue_head + i) % GENBGA_QUEUE_MAX;
            if (gs->genbga_stage_target[idx] <= gs->pos_ms + 8.3)
                pick = i;
        }
        if (pick >= 0) {
            int idx = (gs->genbga_queue_head + pick)
                      % GENBGA_QUEUE_MAX;
            bga_genbga_apply_frame(gs->bga, gs->genbga_stage[idx],
                                   gs->genbga_stage_w,
                                   gs->genbga_stage_h,
                                   gs->genbga_stage_w * 4);
            gs->genbga_queue_head =
                (idx + 1) % GENBGA_QUEUE_MAX;
            gs->genbga_queue_count -= pick + 1;
        }
        genbga_unlock(gs);
    }

    /* --- 描画 --- */
    /* 論理サイズ（1920x1080）に対するレターボックス帯（シェル
     * ウィンドウのアスペクトが 16:9 と異なる場合に出る上下・
     * 左右の余り）は playview の描画範囲外で、誰も塗らないと
     * 前画面の残像が残り続ける（2026-12-08 本人指摘: プレイ
     * 画面の上下に動画の描画が残る）。毎フレーム、論理サイズを
     * 一時的に外して出力全体を不透明な黒でクリアしてから描く */
    {
        int lw = 0, lh = 0;
        SDL_RenderGetLogicalSize(gs->ren, &lw, &lh);
        if (lw > 0 && lh > 0)
            SDL_RenderSetLogicalSize(gs->ren, 0, 0);
        SDL_SetRenderDrawColor(gs->ren, 0, 0, 0, 255);
        SDL_RenderClear(gs->ren);
        if (lw > 0 && lh > 0)
            SDL_RenderSetLogicalSize(gs->ren, lw, lh);
    }
    playview_draw(gs->view, gs->chart, &gs->judge, &gs->player, gs->bga,
                  gs->pos_ms, gs->last_poor_ms,
                  session_effective_hispeed(gs), gs->paused);
    SDL_RenderPresent(gs->ren);

    if (!gs->paused && gs->player.finished) {
        hist_final_sample(gs);
        snapshot_result(gs);
        GameResult r = gs->final_result;
        game_log("finished: score=%d ex=%d max_combo=%d gauge=%.1f "
                 "cleared=%d fc=%d counts=%d/%d/%d/%d/%d/%d "
                 "hist=%d breaks=%d",
                 r.score, r.ex_score, r.max_combo, r.gauge, r.cleared,
                 r.full_combo, r.count[0], r.count[1], r.count[2],
                 r.count[3], r.count[4], r.count[5],
                 r.gauge_hist_count, r.combo_break_count);
        gs->state = GAME_FINISHED;
        /* 音声だけ切り離して保持し、BGM をリザルト画面でも
         * 鳴り終わるまで流す（BGM テール。session_teardown_impl
         * のコメント参照）。遷移タイミング自体は従来どおり */
        session_teardown_impl(gs, 1);
        return gs->state;
    }
    return GAME_RUNNING;
}

void game_request_abort(GameSession *gs)
{
    if (gs) gs->abort_requested = 1;
}

static void snapshot_result(GameSession *gs)
{
    GameResult *out = &gs->final_result;
    memset(out, 0, sizeof *out);
    if (!gs->chart || !gs->judge_ready) { gs->result_valid = 0; return; }
    const Judge *j = &gs->judge;
    out->score = judge_score(j);
    out->ex_score = judge_ex_score(j);
    for (int k = 0; k < JUDGE_KIND_COUNT; k++) out->count[k] = j->count[k];
    out->max_combo = j->max_combo;
    out->judged = j->judged;
    out->total_notes = gs->chart->note_count;
    out->gauge = j->gauge;
    out->cleared = judge_cleared(j);
    out->full_combo = (j->judged >= gs->chart->note_count &&
                       j->count[JUDGE_GOOD] == 0 &&
                       j->count[JUDGE_BAD] == 0 &&
                       j->count[JUDGE_POOR] == 0 &&
                       j->count[JUDGE_EMPTY_POOR] == 0);
    out->rewind_used = gs->rewind_ready ? gs->rewind.used : 0;
    out->autoplay = gs->autoplay_used;
    out->key_mode = gs->chart->key_mode;
    out->duration_ms = gs->chart->duration_ms;
    /* ゲージ履歴はセッション所有バッファへのポインタで渡す
     * （teardown 後もセッション自体は残るため game_result まで有効。
     * 次の game_start でリセットされる） */
    out->gauge_hist_count = gs->hist_count;
    out->gauge_hist_pos = gs->hist_pos;
    out->gauge_hist_gauge = gs->hist_gauge;
    out->combo_break_count = gs->break_count;
    out->combo_break_pos = gs->break_pos;
    gs->result_valid = 1;
}

void game_result(const GameSession *gs, GameResult *out)
{
    memset(out, 0, sizeof *out);
    if (!gs) return;
    if (gs->result_valid) { *out = gs->final_result; return; }
    if (!gs->chart || !gs->judge_ready) return;
    /* 演奏中の途中経過 */
    GameSession *mutable_gs = (GameSession *)gs;
    GameResult saved = gs->final_result;
    int saved_valid = gs->result_valid;
    snapshot_result(mutable_gs);
    *out = gs->final_result;
    mutable_gs->final_result = saved;
    mutable_gs->result_valid = saved_valid;
}

int game_is_playing(const GameSession *gs)
{
    return gs && gs->started && gs->state == GAME_RUNNING;
}

/* 描画先レンダラ（検証・診断用。レターボックス帯クリアの
 * 実測テスト等からピクセルを読むために公開する） */
SDL_Renderer *game_renderer(const GameSession *gs)
{
    return gs ? gs->ren : NULL;
}

int game_is_paused(const GameSession *gs)
{
    return gs && gs->paused;
}

int game_audio_is_device(const GameSession *gs)
{
    return gs ? gs->audio_device : 0;
}
