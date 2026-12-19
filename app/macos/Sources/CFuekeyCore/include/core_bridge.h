/*
 * core_bridge.h - SwiftUI シェルから C コアを呼ぶためのブリッジ
 *
 * フェーズ2土台では「コアがリンクできて、Swift から呼べる」ことを
 * 確認した。UI 本実装・第一弾（選曲画面）では、ライブラリ層
 * （src/library）の走査結果を Swift へ渡す API と、設定
 * （src/library/config）の読み書き API を追加した。
 *
 * ライブラリ API の契約:
 *   - fuekey169_library_load(root) で走査＋enrich（キー数・ノート数・
 *     演奏時間）まで済ませる。重い処理なので Swift 側はバック
 *     グラウンドスレッドから呼ぶこと
 *   - fuekey169_library_at(i) の返す文字列は、次の load/release まで
 *     有効（ブリッジ側が保持する。Swift 側は即コピーすること）
 *   - thumbnail_path は BGA サムネイル画像のフルパス（土台 BGA の
 *     約40%位置の候補。無ければ NULL）
 */
#ifndef F169_CORE_BRIDGE_H
#define F169_CORE_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* コアのバージョン文字列（静的文字列。解放不要） */
const char *fuekey169_core_version(void);

/* SP の最大レーン数（BMS_LANE_COUNT。現在 9 = PMS 込み） */
int fuekey169_core_lane_count(void);

/* レーン総数の上限（BMS_LANE_COUNT_MAX。DP 含む予約値、現在 16） */
int fuekey169_core_lane_count_max(void);

/* ---- ライブラリ（選曲画面用） ---- */

typedef struct {
    const char *path;            /* 譜面ファイルのフルパス */
    const char *title;           /* UTF-8 */
    const char *artist;          /* UTF-8 */
    const char *genre;           /* UTF-8 */
    int         playlevel;       /* #PLAYLEVEL。無ければ -1 */
    int         difficulty;      /* #DIFFICULTY (1-5)。無ければ 0 */
    const char *chart_name;      /* bmson info.chart_name。無ければ "" */
    double      bpm;             /* #BPM 初期値。無ければ 0 */
    int         parsed;          /* enrich 成功で 1 */
    int         key_mode;        /* 5 / 7 / 9（将来 10 / 14） */
    int         total_notes;
    double      duration_ms;     /* 演奏時間 */
    const char *thumbnail_path;  /* BGA サムネイル。無ければ NULL */
    const char *folder;          /* 走査ルートからの相対フォルダパス
                                    （'/' 区切り、ルート直下は ""）。
                                    ディスク上の生バイト列 */
    int         has_base_bga;    /* 土台 BGA が実在ファイルを参照
                                    しているか（parsed 時のみ有効。
                                    選曲 ZIDOEIZO チップ判定用） */
} FuekeySongInfo;

/* root 以下を走査して enrich まで行う。成功で曲数、root が開けない
 * 等の失敗で -1 */
int fuekey169_library_load(const char *root);
/* load の前にキャッシュ置き場所を渡すと、再走査時の全件パースを
 * ディスクキャッシュで省略できる（library_set_cache_file の橋渡し） */
void fuekey169_library_set_cache_dir(const char *dir);

/* 現在ロード済みの曲数 */
int fuekey169_library_count(void);

/* idx 番目の曲情報。範囲外は NULL */
const FuekeySongInfo *fuekey169_library_at(int idx);

/* ロード済みライブラリを解放する */
void fuekey169_library_release(void);

/* ---- フォルダグループ（階層ドリルダウン用） ----
 * library_scan が構築した LibGroup テーブルをそのまま渡す。
 * rel は SongEntry.folder と同じ生バイト列で、グループ同士の
 * 親子は「rel の末尾要素を落とすと親 rel」になることで表れる。
 * name だけは表示用に UTF-8 変換済み（LibGroup.name）。
 * 返すポインタは次の load/release まで有効 */

typedef struct {
    const char *rel;             /* ルートからの相対パス（"" はルート） */
    const char *name;            /* 表示名（末尾要素、UTF-8） */
    int         depth;           /* ルート = 0 */
    int         chart_count;     /* 直下の譜面数 */
    int         total_charts;    /* サブフォルダ以下を含む譜面数 */
    int         subfolder_count; /* 直下のサブフォルダ数 */
} FuekeyGroupInfo;

/* ロード済みライブラリのグループ数（ルートを含む） */
int fuekey169_library_group_count(void);

/* idx 番目のグループ。範囲外は NULL */
const FuekeyGroupInfo *fuekey169_library_group_at(int idx);

/* ---- 設定（config.c のラッパ） ---- */

/* path の設定ファイルを読み込む（無ければ既定値）。成功で 1 */
int fuekey169_config_load(const char *path);

/* 選曲タイルの列数（3 or 4） */
int fuekey169_config_tile_columns(void);

/* 列数を設定し、読み込み済みのパスへ即保存する */
void fuekey169_config_set_tile_columns(int cols);

/* 設定済みの曲フォルダ（未設定なら空文字列） */
const char *fuekey169_config_library_path(void);

/* 曲フォルダを設定し、読み込み済みのパスへ即保存する */
void fuekey169_config_set_library_path(const char *path);

/* BGA 余白モード（0..4、既定 4=ぼかし拡散）。プレイ開始時に使う */
int fuekey169_config_bga_margin_mode(void);

/* ハイスピード（0.25〜4.0、既定 1.0）。プレイ開始時に使う */
double fuekey169_config_hispeed(void);

/* ---- 設定（設定画面用。setter は即保存する） ---- */

void fuekey169_config_set_bga_margin_mode(int mode);
int  fuekey169_config_header_mode(void);  /* 0=A（消す）/ 1=B（移す） */
void fuekey169_config_set_header_mode(int mode);
int  fuekey169_config_autoplay(void);     /* オートプレイ 0/1（既定 0） */
void fuekey169_config_set_autoplay(int on);
/* BGA 無し譜面への生成映像 0/1（既定 1=ON。config の gen_bga。
 * setter は即保存する。ON のとき、シェルがリアルタイム描画
 * する映像が疑似・土台 BGA としてライブ注入される。注入
 * 条件は fuekey169_game_set_genbga_live 参照） */
int  fuekey169_config_gen_bga(void);
void fuekey169_config_gen_bga_set(int on);
/* プレイ動画（BGA 動画再生）0/1（既定 1=ON。config の
 * play_movie。setter は即保存する。OFF では動画 BGA を
 * 再生せず黒表示。静止画 BGA と生成映像は別設定） */
int  fuekey169_config_play_movie(void);
void fuekey169_config_set_play_movie(int on);
/* FAST/SLOW ジャッジ表示 0/1（既定 1=ON。config の
 * show_fast_slow。setter は即保存する） */
int  fuekey169_config_show_fast_slow(void);
void fuekey169_config_set_show_fast_slow(int on);
int  fuekey169_config_dark_mode(void);
void fuekey169_config_set_dark_mode(int on);
/* ロード完了で選曲画面へ自動遷移 0/1（既定 0=しない。
 * タイトル画面の先行読み込み完了時の遷移にだけ効く） */
int  fuekey169_config_auto_open_library(void);
void fuekey169_config_set_auto_open_library(int on);
/* 表示言語（i18n.h の LANG_*: 0=English / 1=简体中文 /
 * 2=日本語（既定） / 3=한국어。Miyoo版と同じ値体系・並び）。
 * setter は即保存し、その場で i18n へも反映する */
int  fuekey169_config_language(void);
void fuekey169_config_set_language(int lang);
/* 言語の表示名（その言語自身の表記＝endonym）。範囲外は日本語 */
const char *fuekey169_language_name(int lang);
/* 日本語の原文をキーに現在の表示言語の訳を返す（i18n の tr）。
 * 日本語のときと表に無い文字列は原文をそのまま返す。返す文字列は
 * 翻訳表（静的領域）か原文へのポインタで、呼び出し側は即コピー
 * すること */
const char *fuekey169_tr(const char *jp);
int  fuekey169_config_master_volume(void);
void fuekey169_config_set_master_volume(int pct);
int  fuekey169_config_offset_ms(void);
void fuekey169_config_set_offset_ms(int ms);
int  fuekey169_config_judge_y_offset(void);
void fuekey169_config_set_judge_y_offset(int px);
/* スクラッチの画面位置（0=左端 / 1=右端、既定 0）。対象は
 * key_mode 5/7 のみで、それ以外は getter は 0、setter は無視 */
int  fuekey169_config_scratch_pos(int key_mode);
void fuekey169_config_set_scratch_pos(int key_mode, int pos);
void fuekey169_config_set_hispeed(double hs);
int  fuekey169_config_hs_mode(void);       /* HS方式 0=倍率（旧式）/
                                              1=表示時間（新基準） */
void fuekey169_config_set_hs_mode(int mode);
int  fuekey169_config_display_time_ms(void); /* 新基準のノーツ表示時間
                                                ms（250..3000） */
void fuekey169_config_set_display_time_ms(int ms);
/* 設定画面の換算表示用（倍率 ⇔ 表示時間） */
int    fuekey169_hs_display_ms_for_hispeed(double hs);
double fuekey169_hs_hispeed_for_display_ms(int ms);
int  fuekey169_config_upscale_mode(void);   /* 0=OFF / 2 / 4 */
void fuekey169_config_set_upscale_mode(int mode);
int  fuekey169_config_upscale_model(void);  /* 0=animevideov3 /
                                               1=x4plus-anime / 2=x4plus */
void fuekey169_config_set_upscale_model(int model);

/* ---- キーコンフィグ（config の key_bind。setter は即保存） ---- */
/*
 * キー名は SDL_GetKeyName 表記（"Z" / "Left Shift" / "Space" 等）。
 * 返す文字列はブリッジ内部（g_cfg）のバッファで、次の load/set
 * まで有効（Swift 側は即コピーすること）。
 * lane は bms.h のレーン番号（SP 0..7 / PMS 0..8 / DP 2P 9..16）。
 */

/* キー数モードの総数（現在 5: 5/7/9/10/14） */
int fuekey169_config_key_mode_count(void);

/* index 番目のキー数モード（5/7/9/10/14）。範囲外は -1 */
int fuekey169_config_key_mode_at(int index);

/* そのモードで使うレーンなら 1（既定キーが定義されているレーン） */
int fuekey169_config_key_lane_used(int key_mode, int lane);

/* 現在の割り当てキー名。未使用レーン/範囲外は "" */
const char *fuekey169_config_key_bind(int key_mode, int lane);

/* 既定のキー名。未使用レーン/範囲外は "" */
const char *fuekey169_config_key_default_name(int key_mode, int lane);

/* 割り当てを変更し即保存する。未使用レーン・空名・長すぎる名前は
 * 無視される */
void fuekey169_config_set_key_bind(int key_mode, int lane,
                                   const char *name);

/* そのモードの全レーンを既定へ戻し即保存する */
void fuekey169_config_reset_key_binds(int key_mode);

/* ---- プレイセッション（src/platform/game.c のラッパ） ---- */
/*
 * 契約:
 *   - セッションは不透明ポインタ（void*）で持ち回る
 *   - game_start は呼び出しスレッドで同期的に読み込む
 *   - game_tick は必ずメインスレッドから約60Hzで呼ぶこと
 *     （SDL のビデオ/イベントは macOS ではメインスレッド必須）
 *   - tick の戻り値: 0=演奏中 / 1=終了（結果が有効） / 2=中断
 */

typedef struct {
    int    score;          /* 20万点満点スコア */
    int    ex_score;
    int    count[6];       /* PGREAT/GREAT/GOOD/BAD/POOR/EMPTY_POOR */
    int    max_combo;
    int    judged;
    int    total_notes;
    double gauge;          /* 0..100 */
    int    cleared;        /* ゲージ80%以上 */
    int    full_combo;
    int    rewind_used;
    int    autoplay;
    int    key_mode;
    double duration_ms;
    /* ゲージ履歴（リザルトの推移グラフ用、250ms 間隔サンプリング）。
     * ポインタはセッション所有バッファを指すので、Swift 側は
     * 取得直後にコピーすること */
    int           gauge_hist_count;
    const double *gauge_hist_pos;    /* [count] 譜面位置 ms（昇順） */
    const double *gauge_hist_gauge;  /* [count] ゲージ %（0..100） */
    int           combo_break_count;
    const double *combo_break_pos;   /* [count] コンボ切れ位置 ms */
} FuekeyPlayResult;

void *fuekey169_game_create(void);
void  fuekey169_game_destroy(void *session);

/* 次にロードする譜面用の生成映像（リアルタイム描画、720x720
 * 想定）設定。BGA 無し譜面への疑似・土台 BGA ライブ注入用
 * で、フレーム生成はシェル側の担当。設定は保持され、次回の
 * fuekey169_game_begin_load / fuekey169_game_start でセッション
 * へ渡り、ロード完了時に w×h のライブ注入を試みる。
 * enable=0 または w/h が不正（0 以下・1920 超）で解除。
 * 注入される条件: config の gen_bga が ON、譜面に読み込めた
 * 土台 BGA が無いこと。設定は1回分のロードで消費される
 * ため、リトライ時は改めて設定すること。セッション生成前
 * に呼んでも保持され、次のロードに適用される。begin 後
 * finish 前に呼んだ場合は現行セッションへ直接届く */
void fuekey169_game_set_genbga_live(int enable, int w, int h);

/* 生成映像フレーム（RGBA32、1 行 pitch バイト）を現行
 * セッションへ渡す。任意スレッドから呼んでよい（内部で
 * ステージングへコピーされ、描画前にメインスレッド側で
 * 反映される）。セッションが無い場合、設定済み寸法と一致
 * しない場合、pitch < w*4、rgba が NULL の場合は無視 */
void fuekey169_game_genbga_push_frame(const unsigned char *rgba,
                                      int w, int h, int pitch,
                                      double target_ms);

/* 積まれている生成映像フレームを捨てる（リワインド時） */
void fuekey169_game_genbga_clear_frames(void);

/* 現行セッションの譜面位置 ms（任意スレッドから呼んで
 * よい）。セッションが無い場合・開始前・リードイン中は
 * 負値。生成映像エンジンはこの位置でフレームを描く */
double fuekey169_game_pos_ms(void);

/* 演奏開始。成功で 1、失敗で 0（err に理由）。余白モード／
 * ハイスピード／マスターボリューム／判定オフセットは読み込み済み
 * 設定から取り、game_start へそのまま渡す */
int fuekey169_game_start(void *session, const char *chart_path,
                         int autoplay, char *err, int err_size);

/* 演奏開始の2段階版（game_begin_load / game_finish_load の橋渡し。
 * 設定の適用は fuekey169_game_start と同じく begin 側で行う）。
 * begin 成功後、シェルは SDL ウィンドウを AppKit 経由で前面に
 * 出し、ランループを1ターン回してから finish を呼ぶこと */
int fuekey169_game_begin_load(void *session, const char *chart_path,
                              int autoplay, char *err, int err_size);
int fuekey169_game_finish_load(void *session, char *err, int err_size);

/* シェル側ロード進捗表示モード（game_set_load_shell_ui の橋渡し。
 * begin の前に呼ぶ）。1 にすると SDL ウィンドウは隠して生成され
 * ロード画面は描かれず、進捗は fuekey169_game_load_progress で
 * 読み出せる記録へ書かれる。finish はバックグラウンドスレッド
 * から呼んでよい（その間この読み出しをメインスレッドから
 * ポーリングする想定） */
void fuekey169_game_set_load_shell_ui(void *session, int on);

/* ロード進捗のスナップショット。stage は呼び出し側バッファへ
 * コピーする。ロード記録が有効なら 1 */
int fuekey169_game_load_progress(void *session, char *stage,
                                 int stage_size, int *done, int *total,
                                 double *fraction);

/* シェル進捗モードで隠しておいた SDL ウィンドウを画面に出す。
 * ロード完了後、演奏開始の直前に呼ぶ */
void fuekey169_game_present_window(void *session);

/* SDL ウィンドウをシェルウィンドウと同じフレーム（Cocoa 座標・
 * ポイント）で枠なしで開く指定。game_start の前に呼ぶ。
 * w<=0 または h<=0 で無効化（従来の中央・固定サイズ表示） */
void fuekey169_game_set_window_frame(void *session,
                                     int x, int y, int w, int h);

/* 1フレーム進める。戻り値は上の契約どおり */
int fuekey169_game_tick(void *session);

/* 中断要求（次の tick で 2 を返す） */
void fuekey169_game_request_abort(void *session);

/* BGM テールを止める。正常終了後、鳴っている BGM はリザルト
 * 画面でも鳴り続けるため、リザルトを離れる操作（選曲へ戻る／
 * リトライ）の時点でシェルから呼ぶ。次のプレイ開始時にも
 * エンジン側で必ず止められる。テールが無い場合は無害 */
void fuekey169_game_stop_tail(void);

/* シェル側 NSEvent 監視からのキー入力注入。sdl_key_name は
 * SDL_GetKeyFromName 表記（"Z", "Left Shift" 等）、down は
 * 1=押下 / 0=解放。SDL ウィンドウが key window でない場合でも
 * 演奏入力が届くようにするための経路 */
void fuekey169_game_key_event(void *session, const char *sdl_key_name,
                              int down);

/* SDL ウィンドウがキーボードフォーカスを持っていれば 1。
 * 診断用（シェル側の注入振り分けには使わない。振り分けは
 * AppKit の keyWindow の同一性で決め、二重配信は C 側の
 * 押下状態管理で無害化する。2026-12-08） */
int fuekey169_game_sdl_has_focus(void *session);

/* シェル側の診断ログを play.log へ書き出す（キー配信の
 * 切り分け用。AppKit の keyWindow 状態などを C 側ログと
 * 同じファイル・時系列に残す） */
void fuekey169_shell_log(const char *msg);

/* 結果を取得する（終了/中断後も有効） */
void fuekey169_game_result(void *session, FuekeyPlayResult *out);

/* ---- お気に入り／プレイリスト（src/library の favorites/playlist） ---- */
/*
 * 契約:
 *   - 先に fuekey169_collections_init(dir) を呼ぶ。お気に入りは
 *     dir/favorites.txt、プレイリストは dir/playlists/ 以下に置く
 *     （SDL 側と書式互換。保存は各操作のたびに即行われる）
 *   - fav_toggle / playlist_add 等の変更系は、その場でファイルへ
 *     保存される（永続化は C 側が担保する）
 *   - playlist のエントリ参照は「現在ロード中のプレイリスト」に
 *     対するもの。fuekey169_playlist_load(name) で切り替える
 */

/* dir を基点に favorites を読み込み、プレイリスト一覧を走査する。
 * 成功で 1 */
int fuekey169_collections_init(const char *dir);

/* path がお気に入り登録済みなら 1 */
int fuekey169_fav_is(const char *path);

/* トグルし、変更後の状態を返す（追加=1 / 解除=0）。即保存される */
int fuekey169_fav_toggle(const char *path);

/* お気に入りの登録数と idx 番目のパス（登録順）。範囲外は NULL */
int fuekey169_fav_count(void);
const char *fuekey169_fav_at(int idx);

/* プレイリスト一覧を読み直し、件数を返す */
int fuekey169_playlists_reload(void);

/* 一覧の件数と idx 番目の名前。範囲外は NULL */
int fuekey169_playlist_count(void);
const char *fuekey169_playlist_name_at(int idx);

/* name のプレイリストを「現在ロード中」にしてエントリ数を返す。
 * 失敗で -1 */
int fuekey169_playlist_load(const char *name);

/* 現在ロード中のエントリ参照。範囲外は NULL / -1 */
const char *fuekey169_playlist_entry_path(int idx);
const char *fuekey169_playlist_entry_title(int idx);
int fuekey169_playlist_entry_level(int idx);

/* name のプレイリストに path が含まれていれば 1 */
int fuekey169_playlist_contains(const char *name, const char *path);

/* name へ path を追加し即保存。追加できたら 1、重複/失敗で 0 */
int fuekey169_playlist_add(const char *name, const char *path);

/* name の idx 番目のエントリを削除し即保存。成功で 1 */
int fuekey169_playlist_remove_entry(const char *name, int idx);

/* name の idx 番目を delta（-1=上/+1=下）へ動かし即保存。
 * 新しい idx を返す（動けなければ元の idx、失敗で -1） */
int fuekey169_playlist_move_entry(const char *name, int idx, int delta);

/* 自動名で空のプレイリストを作り、名前を out_name に書く。成功で 1 */
int fuekey169_playlist_create(char *out_name, int out_size);

/* name のプレイリストファイル自体を削除する。成功で 1 */
int fuekey169_playlist_delete(const char *name);

/* プレイリスト名を変更する。new_name が有効で既存名と重複せず
 * old_name が存在する場合に改名し 1 を返す（old==new は成功扱い）。
 * 現在ロード中のプレイリストが改名対象なら、ロード中状態の名前も
 * 追随する（エントリはそのまま）。失敗で 0（元ファイルは無事） */
int fuekey169_playlist_rename(const char *old_name, const char *new_name);

/* ---- 次曲プリロード（プレイリスト連続再生用） ---- */

/* chart_path の譜面をパースし、音源全件を一度デコードして破棄
 * （QOA ディスクキャッシュ＋ページキャッシュ温め。sound.h の
 * bank_load_preload 参照）し、BGA 素材ファイル（#BMP 定義の実
 * ファイル）を読み込んでページキャッシュを温める（デコードは
 * しない）。演奏中にバックグラウンドスレッド（utility QoS 想定）
 * から呼んでよい。演奏中セッションの状態（ミキサー統計・ロード
 * 進捗・常駐量表示・発音中ボイス）には触れない。
 * 戻り値は所要 ms（>=0）。譜面が読めない等の失敗で -1。
 * 結果は play.log に "preload: <path> <ms>ms (...)" として残る */
int fuekey169_preload_chart(const char *chart_path);

/* 実行中の次曲プリロードを早期中断させる（任意スレッド可。
 * sound.h の bank_preload_cancel 参照） */
void fuekey169_preload_cancel(void);

/* ---- サムネイルキャッシュ／ホバープレビュー ---- */
/*
 * どちらも戻り値はブリッジ内部のバッファで、次の呼び出しまで有効
 * （Swift 側は即コピーすること）。生成できない場合は NULL。
 * cache_dir 以下に thumbs/ と previews/ を作って保持する
 * （キー = 元ファイルのパス＋更新時刻＋サイズのハッシュ）。
 */

/* サムネイル画像を 480x270 に整形してキャッシュし、そのパスを返す */
const char *fuekey169_thumbnail_cached(const char *chart_path,
                                       const char *cache_dir);

/* プレビュー GIF の代表フレームから作ったサムネイル（480x270 PNG）。
 * 生成済みの場合だけパスを返し、無ければ NULL（生成はしない） */
const char *fuekey169_thumbnail_gif_cached(const char *chart_path,
                                           const char *cache_dir);

/* サムネイルの最終解決: 既存の静止画キャッシュ → GIF 由来 →
 * プレビュー GIF を生成してその代表フレーム、の順に試す。
 * どれでも作れなければ NULL */
const char *fuekey169_thumbnail_any(const char *chart_path,
                                    const char *cache_dir);

/* BGA（土台・静止画／動画）の同期ウィンドウ区間から数秒ループの
 * プレビュー GIF を生成し、キャッシュパスを返す。生成のついでに
 * GIF 由来サムネイル（fuekey169_thumbnail_gif_cached）も作る。
 * 土台 BGA 素材が無い曲は NULL */
const char *fuekey169_preview_gif(const char *chart_path,
                                  const char *cache_dir);

/* プレビュー GIF の生成不可マーカー（.nogif）を取り消す。
 * 動画BGAの自動変換が成功した譜面で、変換側から呼ぶ。成功で 1 */
int fuekey169_preview_clear_ng(const char *chart_path,
                               const char *cache_dir);

/* 土台 BGA イベントが実在ファイルを参照していれば 1。
 * fuekey169_preview_gif が GIF を作れる条件と同じ判定で、
 * 曲名ロゴサムネイルの対象曲（BGA 素材なし）の切り分けに使う */
int fuekey169_chart_has_base_bga(const char *chart_path);

/* 譜面の構造データ JSON（生成映像の生成側が使う。呼び出し側が
 * free する。失敗時 NULL）。形式:
 *   {"title":"...","artist":"...","genre":"...","bpm":主BPM,
 *    "durationMs":123456,"endMs":123456,
 *    "stagefile":"絶対パス or 空",
 *    "hasBaseBga":0/1,"seed":234567,"onsetsMs":[..],
 *    "structure":{"sections":[{"start":小節,"len":小節,
 *                               "label":整数}],
 *                 "rhythm":{"nokick":[{"start":小節,"len":小節,
 *                                       "trend":"rise"}],
 *                           "rolls":[{"beat":拍,"len":拍,
 *                                      "per":4}]},
 *                 "groups":[{"kind":"section","len":小節,
 *                             "starts":[小節]}]}}
 * title/artist/genre は UTF-8 変換済み。bpm は主 BPM（テンポ
 * 区間のうち演奏時間が最長の BPM。初期 BPM とは限らない）。
 * seed は譜面パス＋title＋artist のハッシュから
 * 200000..299999。onsetsMs は notes＋bgm の発音時刻（ms、
 * 昇順・重複除去、上限 20000 件で間引き）。
 * hasBaseBga は fuekey169_chart_has_base_bga と同じ判定。
 * endMs はリザルト遷移時刻（durationMs＋最終小節長。
 * player の finished 条件と同じ）で、生成映像は outro の
 * 曲情報表示をこの時刻まで描き続ける。
 * structure は小節ごとの発音密度からの推定（セクション境界・
 * 密度急落区間 nokick・境界直前の細かい連打 rolls・同密度
 * セクションのグループ化）。拍は 4/4 前提の近似
 * （1小節=4拍換算） */
char *fuekey169_chart_genbga_json(const char *chart_path);
/* ホバープレビューの同期ウィンドウ情報。GIF と音声はこの
 * ウィンドウ（曲中の開始位置と長さ）を共有する。
 * source: 1 = 既存 preview ファイル / 2 = 自動生成。
 * match_corr は既存 preview の波形照合の相関係数（生成時は 0） */
typedef struct {
    double window_start_ms;
    double window_len_ms;
    int source;
    double match_corr;
} FuekeyPreviewInfo;
int fuekey169_preview_info(const char *chart_path, const char *cache_dir,
                           FuekeyPreviewInfo *out);
/* プレビュー再生用の音声ファイル（既存 preview か、要所を
 * 自動生成したキャッシュ WAV）。曲フォルダ外のキャッシュ領域に
 * 生成する。失敗で NULL */
const char *fuekey169_preview_audio(const char *chart_path,
                                    const char *cache_dir);

/* ---- ベストスコア（src/library の score） ---- */
/*
 * 契約:
 *   - 先に fuekey169_scores_init(dir) を呼ぶ。実体は
 *     dir/scores.txt（お気に入りと同じ置き場所）
 *   - fuekey169_score_record_result はベストが更新された時だけ
 *     ファイルへ即保存する（永続化は C 側が担保する）
 */

typedef struct {
    int       score;       /* 20万点満点スコア */
    int       ex_score;
    int       count[6];    /* PGREAT/GREAT/GOOD/BAD/POOR/EMPTY_POOR */
    int       max_combo;
    int       cleared;     /* 1=CLEAR / 0=FAILED */
    int       full_combo;
    long long played_at;   /* unix time（秒） */
} FuekeyBestScore;

/* dir を基点に scores.txt を読み込む。成功で 1 */
int fuekey169_scores_init(const char *dir);

/* 1プレイの結果をベストとして記録する。ベスト更新で 1、
 * 更新なしで 0。played_at は現在時刻で打つ */
int fuekey169_score_record_result(const char *path,
                                  const FuekeyPlayResult *result);

/* path のベストを out に書く。記録があれば 1、無ければ 0 */
int fuekey169_score_best(const char *path, FuekeyBestScore *out);

/* ---- BGA素材の列挙／アップスケール済みキャッシュ探索 ---- */
/*
 * 選曲タイルの ⋯ メニュー「BGAをアップスケール」用。
 *   - fuekey169_bga_assets_load(chart_path) で、その譜面の BGA
 *     イベントが実際に参照し、実在する素材（動画/静止画）を
 *     distinct に列挙する（#BMP 定義だけの未使用素材は含めない）
 *   - 戻り値バッファは次の load/release まで有効（Swift 側は即コピー）
 *   - fuekey169_upscale_find はゲーム側（movie.c）と同じ解決規則で
 *     アップスケール済みキャッシュを探す（開かない）。変換後の
 *     「プレイで使われる」確認や単体テスト用
 */

typedef struct {
    const char *path;     /* 素材ファイルのフルパス */
    int         is_movie; /* 1=動画 / 0=静止画 */
} FuekeyBgaAsset;

/* chart_path の BGA 素材を列挙し、件数を返す。失敗で -1。
 * スレッドセーフ（load 〜 release のセッション単位で直列化される）。
 * load と release は同一スレッドで対に呼ぶこと */
int fuekey169_bga_assets_load(const char *chart_path);

/* 現在列挙済みの件数と idx 番目の素材。範囲外は NULL */
int fuekey169_bga_asset_count(void);
const FuekeyBgaAsset *fuekey169_bga_asset_at(int idx);

/* 列挙結果を解放する */
void fuekey169_bga_assets_release(void);

/* アップスケール済みキャッシュの置き場所をゲーム側へ知らせる
 * （探索順の最優先。NULL / 空文字で解除）。従来の環境変数
 * FUEKEY169_UPSCALE_CACHE による受け渡しの置き換えで、環境変数
 * 自体は開発ビルドでのみ読まれる */
void fuekey169_set_upscale_cache_dir(const char *dir);

/* orig_path（動画素材）に対するアップスケール済みキャッシュを
 * ゲーム側と同じ規則で探す。見つかれば out に書いて 1 */
int fuekey169_upscale_find(const char *orig_path, char *out, int out_size);

/* orig_path（静止画素材）に対するアップスケール済みキャッシュ
 * （PNG）を、ゲーム側（bga.c）と同じ規則で探す */
int fuekey169_upscale_find_image(const char *orig_path, char *out,
                                 int out_size);

#ifdef __cplusplus
}
#endif

#endif /* F169_CORE_BRIDGE_H */
