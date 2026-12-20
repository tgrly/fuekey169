/*
 * game.h - プレイセッションエンジン（FUEKEY169）
 *
 * SwiftUI シェルから「曲を選んで演奏→リザルト」を通すための統合層。
 * 描画は SwiftUI ウィンドウへの埋め込みではなく、SDL ウィンドウを
 * 別に開く方式（理由は phase2-log.md の統合記録を参照）。
 * SDL のビデオ/イベントは macOS ではメインスレッド必須のため、
 * game_tick() は必ずメインスレッドから約60Hzで呼ぶこと。
 *
 * 時刻の正はサウンドのマスタークロック（sound_clock_frames）。
 * 実デバイスが開けない環境では手動モード＋ウォールクロック駆動に
 * フォールバックする。デバイスの暴走（クロックが実時間より大きく
 * 先行）は SoundClockGuard で検出して手動モードへ切り替える。
 *
 * 入力（キーボード）:
 *   レーンキーはキー数モード別に Config のキーコンフィグで決まる
 *   （game_set_key_config で渡す。未設定時は既定配置:
 *   5/7keys = Shift+Z S X D C (F G)、9keys PMS = A S D F Space
 *   H J K L、DP = 1P は SP と同じ＋2P は H J K L ; ' / と右 Shift）
 *   ポーズ = P／中断 = Esc（ポーズ中に Q でも中断）
 *   リワインド = R（1小節、手動プレイのみ。2026-12-09 の
 *   本人指示で「,」から移設。「.」の4小節リワインドは再プレイ
 *   と誤認されやすいため同日に撤廃）
 *   ハイスピード = ↑ / ↓（倍率 0.25 刻み／表示時間方式は 10ms 刻み）
 *   オートプレイ切替 = Tab（プレイ中いつでも切替可。一度でも
 *   オートが入ったプレイは結果の autoplay フラグが立ち、
 *   ベスト記録の対象外になる）
 * オートプレイ時はレーンキーを受け付けない（ポーズ/中断/HS/
 * オートプレイ切替は有効）。
 *
 * マウスポインタは演奏中（非ポーズ・フォーカス有り）だけ
 * 非表示にし、ポーズ・フォーカス喪失・終了/中断・破棄で
 * 表示へ戻す（2026-12-20 本人希望。設定項目
 * にはせず常時この挙動。マウスを動かしても出てこない）。
 */
#ifndef F169_GAME_H
#define F169_GAME_H

#include "config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GameSession GameSession;

/* game_tick() の戻り値 */
enum {
    GAME_RUNNING = 0,   /* 演奏中（ポーズ中を含む） */
    GAME_FINISHED = 1,  /* 曲が終わった。game_result が有効 */
    GAME_ABORTED = 2    /* 中断された（ウィンドウを閉じた等） */
};

typedef struct {
    int    score;          /* 20万点満点スコア */
    int    ex_score;
    int    count[6];       /* JUDGE_PGREAT..JUDGE_EMPTY_POOR */
    int    max_combo;
    int    judged;         /* 判定が確定したノート数 */
    int    total_notes;
    double gauge;          /* 0..100 */
    int    cleared;        /* judge_cleared（ゲージ80%以上） */
    int    full_combo;     /* 全ノート判定済み＆BAD/POOR/空POORなし */
    int    rewind_used;
    int    autoplay;
    int    key_mode;
    double duration_ms;
    /* ゲージ履歴（リザルトの推移グラフ用）。game.c が 250ms 間隔で
     * サンプリングしたもの。ポインタはセッション所有の固定長
     * バッファを指すので、呼び出し側は即コピーすること */
    int           gauge_hist_count;
    const double *gauge_hist_pos;    /* [count] 譜面位置 ms（昇順） */
    const double *gauge_hist_gauge;  /* [count] ゲージ %（0..100） */
    int           combo_break_count;
    const double *combo_break_pos;   /* [count] コンボ切れ位置 ms */
} GameResult;

GameSession *game_create(void);
void         game_destroy(GameSession *gs);

/* キーコンフィグをセッションへ渡す（game_start の前に呼ぶ）。
 * 渡された内容はコピーされ、以降の game_start でも保持される。
 * 未呼び出しの場合は config の既定配置が使われる */
void game_set_key_config(GameSession *gs, const Config *cfg);

/* プレイ画面のダークモード（config の dark_mode）をセッションへ
 * 渡す（game_start の前に呼ぶ。キーコンフィグと同様に保持される） */
void game_set_dark_mode(GameSession *gs, int dark);

/* SDL ウィンドウをシェル（SwiftUI）ウィンドウと同じフレームで
 * 開くための指定（game_start の前に呼ぶ）。x/y/w/h は Cocoa 座標
 * （画面左下原点・ポイント）。指定時は枠なし（borderless）で
 * その位置・大きさに開き、別ウィンドウが開いたように見せず
 * 同じ画面で切り替わる見た目にする。w<=0 または h<=0 で無効化 */
void game_set_window_frame(GameSession *gs, int x, int y, int w, int h);

/* 判定表示の縦位置オフセット px（config の judge_y_offset）を
 * セッションへ渡す（game_start の前に呼ぶ。-120..+120 に丸める） */
void game_set_judge_y_offset(GameSession *gs, int offset_px);

/* HS方式（config の hs_mode / display_time_ms）をセッションへ渡す
 * （game_start の前に呼ぶ。キーコンフィグと同様に保持される）。
 * hs_mode 0=倍率（旧式）では game_start の hispeed がそのまま効く。
 * hs_mode 1=表示時間（新基準）では display_time_ms（ノーツ表示時間、
 * HS_DISPLAY_MS_MIN..MAX へ丸める）から換算した倍率が効き、
 * プレイ中の ↑/↓ も表示時間を 10ms 刻みで変える */
void game_set_hs_config(GameSession *gs, int hs_mode,
                        int display_time_ms);

/* 生成映像（config の gen_bga、既定 ON）をセッションへ渡す
 * （game_start / game_begin_load の前に呼ぶ。キーコンフィグと
 * 同様に保持される。未呼び出しの場合は既定の ON） */
void game_set_gen_bga(GameSession *gs, int on);

/* プレイ動画（config の play_movie、既定 ON）をセッションへ
 * 渡す（game_start / game_begin_load の前に呼ぶ。保持される。
 * OFF では動画 BGA のデコーダを開かず黒表示。静止画 BGA と
 * 生成映像は影響しない） */
void game_set_play_movie(GameSession *gs, int on);

/* FAST/SLOW 表示（config の show_fast_slow、既定 ON）を
 * セッションへ渡す（同上） */
void game_set_show_fast_slow(GameSession *gs, int on);

/* 次にロードする譜面用の生成映像（リアルタイム描画）設定。
 * BGA 無し譜面への疑似・土台 BGA ライブ注入用で、フレーム
 * 生成はシェル側の担当。enable かつ gen_bga が ON の場合、
 * game_finish_load で bga_inject_genbga_live(w, h) を試みる。
 * 設定は game_begin_load の初期化をまたいで保持され、1回分
 * のロードで消費される（finish の注入試行後に enable が
 * 解除されるため、リトライ時は改めて設定すること）。
 * 読み込めた土台 BGA がある譜面では注入されない。
 * enable=0 または w/h が不正（0 以下・1920 超）で無効化。
 * フレーム受け渡し用ステージングバッファ（w×h RGBA32）は
 * この設定で確保され、消費後も演奏中は保持される */
void game_set_genbga_live(GameSession *gs, int enable, int w, int h);

/* 生成映像フレーム（RGBA32、1 行 pitch バイト）を、対象
 * 譜面時刻 target_ms 付きで渡す。任意スレッドから呼んで
 * よい。SDL ミューテックス下で時刻付きキューへコピーされ、
 * game_tick が描画前に譜面位置へ最も近いフレームを選んで
 * surf/テクスチャへ反映する（先読み描画でも拍頭の切り替え
 * が拍に合う）。設定済み寸法と一致しないフレーム、
 * pitch < w*4、rgba が NULL の場合は無視される */
void game_genbga_push_frame(GameSession *gs, const unsigned char *rgba,
                            int w, int h, int pitch, double target_ms);

/* 積まれている生成映像フレームを捨てる（リワインド時）。
 * 任意スレッドから呼んでよい */
void game_genbga_clear_frames(GameSession *gs);

/* 現在の譜面位置 ms（ミューテックス下で読む。任意スレッド
 * から呼んでよい）。開始前・リードイン中は負値になる。
 * gs が NULL の場合は負値を返す */
double game_pos_ms(GameSession *gs);

/* 演奏を開始する。margin_mode は config の bga_margin_mode（0..4）。
 * header_mode は config の header_mode（0=A（消す）/ 1=B（移す））。
 * hispeed は config の hispeed（0.25〜4.0）。master_volume は config の
 * master_volume（% で 10〜100。sound_set_master_volume へ開始時に
 * 渡す）。offset_ms は config の offset_ms（判定オフセット
 * -200〜+200。判定に使う時刻 jpos = pos + offset_ms として、
 * Miyoo版と同じ流儀で judge_update / press / release / リワインド
 * 更新へ一貫して適用する。描画とプレイヤー位置は pos のまま）。
 * 成功で 1、失敗で 0 を返し、err に理由を書く。開始処理
 * （譜面/音/BGA の読み込み）は呼び出しスレッドで同期的に行う */
int game_start(GameSession *gs, const char *chart_path, int autoplay,
               int margin_mode, int header_mode,
               double hispeed,
               int master_volume, int offset_ms,
               char *err, int err_size);

/* game_start の2段階版。begin は譜面パース＋ウィンドウ／
 * レンダラ／PlayView 生成＋ロード画面の初描画まで、finish は
 * 音声初期化以降の残りのロードと演奏開始を行う。メイン
 * スレッドが同期ロードで塞がっている間は生成したウィンドウが
 * 画面に現れないため（2026-12-09 実測）、シェルは begin の
 * 直後に AppKit 経由でウィンドウを前面に出し、ランループを
 * 1ターン回してから finish を呼ぶ。begin が成功したら finish
 * を必ず呼ぶこと（呼ばない場合は game_destroy が中間状態を
 * 片付ける） */
int game_begin_load(GameSession *gs, const char *chart_path,
                    int autoplay,
                    int margin_mode, int header_mode,
                    double hispeed,
                    int master_volume, int offset_ms,
                    char *err, int err_size);
int game_finish_load(GameSession *gs, char *err, int err_size);

/* ---- シェル側ロード進捗表示モード（2026-12-09 本人指示） ----
 * 専用のロード画面（SDL ウィンドウ）をやめ、選曲画面に留まった
 * まま画面下のプログレスバーで進捗を示す方式のための API。
 * game_begin_load の前に game_set_load_shell_ui(gs, 1) を呼ぶと:
 *   - SDL ウィンドウは隠して生成され、ロード画面は描かれない
 *   - 進捗（工程名・工程内 done/total・全体割合の推定）は
 *     セッション内の記録へ書かれ、game_get_load_progress で
 *     別スレッドから読み出せる（finish をバックグラウンド
 *     スレッドで回す前提。記録は mutex で保護する）
 *   - ロード完了後、シェルが game_present_window を呼んで
 *     初めてウィンドウが画面に出る
 * 未指定（0）の場合は従来どおり SDL ロード画面を描く */
void game_set_load_shell_ui(GameSession *gs, int on);

/* ロード進捗のスナップショット（game_get_load_progress で取得） */
typedef struct {
    char   stage[64];   /* 現在の工程名（例「音源を読み込んでいます」） */
    int    done;        /* 工程内の進捗（数値が取れる工程のみ） */
    int    total;       /* 工程内の総数。0 = 数値なし */
    double fraction;    /* 全体進捗の推定 0..1（単調増加） */
    int    active;      /* ロード中（begin〜finish 完了）なら 1 */
    int    finished;    /* finish 完了なら 1 */
} GameLoadProgress;

void game_get_load_progress(const GameSession *gs,
                            GameLoadProgress *out);

/* シェル進捗モードで隠しておいた SDL ウィンドウを画面に出す。
 * ロード完了後、演奏開始の直前にシェルから呼ぶ */
void game_present_window(GameSession *gs);

/* 1フレーム分進める（イベント処理→更新→描画→present）。
 * メインスレッドから約60Hzで呼ぶこと */
int game_tick(GameSession *gs);

/* SwiftUI 側ボタン等からの中断要求（次の tick で GAME_ABORTED） */
void game_request_abort(GameSession *gs);

/* BGM テールを止める。正常終了時は、鳴っている BGM をリザルト
 * 画面でも自然に鳴り終わるまで保持する（game.c のテール実装
 * 参照）。リザルトを離れる操作（選曲へ戻る／リトライ）で
 * シェルから呼ぶ。次の game_start でも入口で必ず止められる
 * ため、呼び忘れても次のプレイへは持ち越されない。テールが
 * 無い場合は何もしない */
void game_stop_tail(void);

/* 外部（SwiftUI シェルの NSEvent 監視）からのキー入力注入。
 * sdl_key_name は SDL_GetKeyFromName の表記（例 "Z", "Left Shift",
 * "P"）。down=1 で押下、0 で解放。SDL ウィンドウが key window で
 * ない環境（SwiftUI シェル併設時）でも入力が届くようにするための
 * 経路で、SDL イベント経路と同じ処理（handle_keycode）へ流れる。
 * 演奏中でない／名前が解決できない場合は無視される */
void game_key_event(GameSession *gs, const char *sdl_key_name, int down);

/* SDL ウィンドウがキーボードフォーカスを持っているか。
 * 診断用（play.log のハートビート等で SDL 側の自己申告を読む）。
 * 注入の振り分けには使わない: SDL の自己申告は AppKit の実際の
 * キー配信先と食い違うことがあり、過去に「両経路が同時に塞がる」
 * 事故の原因になった（2026-12-08）。振り分けはシェル側が AppKit
 * の keyWindow の同一性だけで決め、二重配信は handle_keycode の
 * 押下状態管理で無害化する */
int game_sdl_has_keyboard_focus(const GameSession *gs);

/* シェル（SwiftUI）側の診断ログを play.log へ書き出す。
 * キー配信の切り分け用（keyWindow の同一性など、SDL からは
 * 見えない AppKit 側の状態を C 側ログと同じファイルに残す） */
void game_shell_log(const char *msg);

/* play.log へ "[game] <msg>" の1行を書き出す。任意スレッドから
 * 呼んでよい（内部 mutex で直列化。次曲プリロードの結果記録用） */
void game_log_line(const char *msg);

/* 終了/中断後に結果を取得する（GAME_RUNNING 中でも途中経過を返す） */
void game_result(const GameSession *gs, GameResult *out);

/* 演奏中か（ポーズ中を含む） */
int game_is_playing(const GameSession *gs);

/* 描画先レンダラ（検証・診断用） */
struct SDL_Renderer;
struct SDL_Renderer *game_renderer(const GameSession *gs);
int game_is_paused(const GameSession *gs);

/* 実デバイスで鳴っているか（0 = 手動モード）。診断用 */
int game_audio_is_device(const GameSession *gs);

#ifdef __cplusplus
}
#endif

#endif /* F169_GAME_H */
