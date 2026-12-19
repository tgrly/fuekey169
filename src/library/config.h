/*
 * config.h - FUEKEY169 設定（フェーズ1後半で Miyoo版 config から移植）
 *
 * Miyoo版 config.c/h の key=value 形式・未知キー無視・値クランプの
 * 流儀をそのまま引き継ぎ、項目を macOS 用に棚卸ししたもの:
 *   - 残した項目: hispeed / offset_ms / master_volume / show_fast_slow /
 *     random_mode / language（表示言語。値は i18n.h の
 *     LANG_* で、既定は LANG_JP。2026-12-10 に i18n 層を取り込み
 *     確定した。それまで language は意味を持たない int の受け皿で、
 *     旧ビルドは language=0 を無条件に書き出していたため、移行印
 *     （language_set）が無いファイルの language 値は信用せず
 *     既定（日本語）に倒す。config.c の移行処理参照）
 *   - 追加した項目: library_path（曲フォルダ）、tile_columns
 *     （選曲タイルの列数 3/4。Juice B 仕様「3列/4列切替を設定として
 *     保持」）、upscale_mode（AIアップスケール 0=OFF / 1=ON。
 *     2026-12-08 に倍率・モデル選択を廃し ON/OFF のみへ変更。
 *     upscale_model は互換のため保持）、
 *     dark_mode（0=ライト / 1=ダーク）、bga_margin_mode
 *     （BGA余白 0=従来 / 1=オレンジ / 2=柑橘グラデ / 3=外観追従（ライト白/ダーク黒） /
 *     4=ぼかし拡散。既定 4）、header_mode
 *     （プレイ画面のヘッダーレス化 A/B。0=A（消す: ヘッダーに
 *     しか無かった要素を表示しない）/ 1=B（移す: キーモード・
 *     難易度を MEASURE 行の右端へ移す）。既定 1=B。
 *     本人の意向（移す寄り）を受けて B を既定にした）、
 *     autoplay（オートプレイ 0/1、既定 0。2026-12-06 に選曲画面の
 *     トグル用に追加。本人の「一旦トグルで作成」指示による）、
 *     scratch_pos_5 / scratch_pos_7（5keys / 7keys のスクラッチの
 *     画面位置 0=左端 / 1=右端、既定 0=左端。2026-12-09 に本人の
 *     指示で追加。鍵レーンの並びとキー割り当ては変えず、プレイ
 *     画面でスクラッチレーンの置き場所だけを移す。対象は SP の
 *     5/7keys のみで、PMS・DP には対応する設定は無い）、
 *     auto_open_library（タイトル画面でのライブラリ読み込み完了
 *     時に選曲画面へ自動遷移するか 0/1、既定 0=遷移しない。
 *     2026-12-10 に本人の指示で追加。OFF でも先行読み込み自体は
 *     行い、Start（Enter）で選曲画面へ進む）、
 *     gen_bga（BGA 無し譜面への生成映像 0/1、既定 1=ON。
 *     2026-12-19 に別形態で再実装し、同日にリアルタイム描画
 *     方式へ変更: シェル側がプレイ中に描画したフレームを
 *     「疑似・土台 BGA」として BGA バンクへ流し込む
 *     （src/render/bga.c の bga_inject_genbga_live）。SEED は
 *     プレイごとにランダム。読み込めた土台 BGA がある譜面
 *     には注入しない）
 *   - 廃止した項目: genbga（旧 GENBGA / ZIDOIEZO 由来の生成
 *     BGA。2026-12-10 の本人指示により機能ごと撤廃し、上記
 *     gen_bga として別形態で再実装した。旧キー genbga は
 *     廃止済みで、保存済みファイルに残っていても未知キーと
 *     して無視される。新キーは gen_bga）、
 *     gauge_orientation（グルーヴゲージの向き。
 *     横ゲージ自体を 2026-12-06 の本人指示で撤廃し縦に一本化
 *     したため設定も廃止。保存済みファイルにキーが残っていて
 *     も未知キーとして無視される（後方互換）
 *   - 外した項目（Miyoo固有）: headphone_mode / scratch_left は当面
 *     保留として残置せず削除。brightness / backlight_path は macOS に
 *     対応物が無いため削除
 *   - キー割り当てはキー数モード別×レーン別に「キー名文字列」で
 *     保持する（key_bind。フェーズ2のキーコンフィグで追加）。
 *     キー名は SDL のキー名（SDL_GetKeyName の表記。"Left Shift" /
 *     "Space" / "Z" 等）で、SDL_Keycode への解決は入力層
 *     （src/platform/keycfg.c）が担う。設定ファイルでは
 *     key_<キー数>_<レーン>=<キー名> の行で読み書きする
 *
 * 保存先は呼び出し側が決める（macOS では
 * ~/Library/Application Support/FUEKEY169/fuekey169.cfg を想定。
 * design.md §2.1 config の項参照）。
 */

#ifndef F169_CONFIG_H
#define F169_CONFIG_H

#include "i18n.h"   /* LANG_* （表示言語） */

/* キーコンフィグの次元。レーン番号は bms.h の BMS_LANE_* と同じ
 * 番号体系（SP 0..7 / PMS 0..8 / DP 2P 9..16）を使う */
#define CONFIG_KEY_MODE_COUNT 5   /* 5 / 7 / 9(PMS) / 10 / 14 */
#define CONFIG_KEY_LANES 18       /* BMS_LANE_COUNT_MAX と同値 */
#define CONFIG_KEY_NAME_LEN 24    /* キー名の最大長（"Left Shift" 等） */

/* HS（ハイスピード）のスクロールモデル定数。playview のレーン形状
 * （レーン高さ = HS_LANE_HEIGHT_PX px、判定ラインはレーン下端）と対で、
 * ノートの落下速度 px_per_ms は次の2方式から選ぶ:
 *   旧式（倍率、hs_mode=0）: px_per_ms = HS_BASE_PX_PER_MS × hispeed
 *   新基準（表示時間、hs_mode=1）: px_per_ms =
 *       HS_LANE_HEIGHT_PX / display_time_ms
 * ノートがレーン上端から判定ラインまで見えている時間（表示時間）は
 * 倍率方式では HS_LANE_HEIGHT_PX / (HS_BASE_PX_PER_MS × hispeed) ms、
 * 表示時間方式では display_time_ms そのものになる。表示時間方式は
 * beatoraja の「ノーツ表示時間」（＝ beatoraja の緑数字。ノートが
 * 見えている時間を ms で直接指定し、BPM によらず一定に保つ）の
 * 考え方で、IIDX の緑数字とは単位が違い換算は ×3/5
 * （beatoraja 500ms ＝ IIDX 緑数字 300） */
#define HS_LANE_HEIGHT_PX 800
#define HS_BASE_PX_PER_MS 0.42
#define HS_DISPLAY_MS_MIN 250
#define HS_DISPLAY_MS_MAX 3000
/* 表示時間の既定 = 倍率 1.00 と同じ落下速度
 * （800 / (0.42 × 1.0) = 1904.76 → 1905） */
#define HS_DISPLAY_MS_DEFAULT 1905

typedef struct {
    double hispeed;       /* 0.25 - 4.0（既定 1.0） */
    int    hs_mode;       /* HS方式 0=倍率（旧式）/ 1=表示時間
                           * （新基準。既定 0） */
    int    display_time_ms; /* 新基準のノーツ表示時間 ms
                           * （HS_DISPLAY_MS_MIN..MAX、既定は
                           * HS_DISPLAY_MS_DEFAULT。config にキーが
                           * 無い場合は hispeed から換算して初期化
                           * するので、方式を切り替えても落下速度が
                           * 跳ばない） */
    int    offset_ms;     /* 判定オフセット -200..+200（既定 0） */
    int    master_volume; /* マスターボリューム % 10..100（既定 100） */
    int    show_fast_slow;/* FAST/SLOW 表示 0/1（既定 1=ON。
                             2026-12-19 設定画面へ追加。それまで
                             描画側は常時表示でこの値は未使用
                             だったため、移行印
                             （show_fast_slow_set）が無いファイル
                             の値は信用せず既定 ON に倒す。
                             config.c の移行処理参照） */
    int    random_mode;   /* ランダム配置 0/1（既定 0） */
    int    language;      /* 表示言語（i18n.h の LANG_*。
                           * 既定は LANG_JP。Miyoo版と同じ値体系） */
    int    tile_columns;  /* 選曲タイル列数 3 or 4（既定 3） */
    int    upscale_mode;  /* AIアップスケール 0=OFF / 1=ON（既定 0。
                           * 旧値 2/4 は読み込み時に ON へ移行） */
    int    upscale_model; /* 互換のため保持（変換仕様は固定化され
                           * 現在は参照されない） */
    int    dark_mode;     /* 0=ライト / 1=ダーク（既定 0） */
    int    bga_margin_mode; /* BGA余白 0..4（既定 4=ぼかし拡散） */
    int    header_mode;   /* プレイ画面ヘッダー 0=A（消す）/
                             1=B（移す。既定 1） */
    int    autoplay;      /* オートプレイ 0/1（既定 0。選曲画面の
                             トグルで切り替え、開始時に game_start へ
                             渡す。結果はベストスコアに記録しない） */
    int    judge_y_offset; /* 判定表示の縦位置オフセット px
                             -120..+120（既定 0。2026-12-07 追加。
                             プレイ画面の判定ポップアップ一式が
                             この分だけ上下する。+ が下方向） */
    int    scratch_pos_5; /* 5keys のスクラッチ位置 0=左端 /
                             1=右端（既定 0。2026-12-09 追加） */
    int    scratch_pos_7; /* 7keys のスクラッチ位置 0=左端 /
                             1=右端（既定 0。2026-12-09 追加） */
    int    auto_open_library; /* ロード完了で選曲画面へ自動遷移
                             0/1（既定 0=しない。2026-12-10 追加。
                             キーが無い旧ファイルでも 0 になる） */
    int    play_movie;    /* プレイ動画（BGA 動画再生）0/1
                             （既定 1=ON。2026-12-19 追加。
                             OFF では動画定義のデコーダを開かず
                             黒表示にする。静止画 BGA と生成
                             映像（gen_bga）は別設定で影響
                             しない。キーが無い旧ファイルでも
                             1 になる） */
    int    gen_bga;       /* BGA 無し譜面への生成映像（リアル
                             タイム描画の疑似・土台 BGA 注入）0/1
                             （既定 1=ON。2026-12-19 追加。
                             キーが無い旧ファイルでも 1 になる。
                             旧キー genbga は廃止済みで無視） */
    char   library_path[1024]; /* 曲フォルダ（空 = 未設定） */
    /* キー割り当て [モード][レーン] = SDL キー名。未使用レーンは空 */
    char   key_bind[CONFIG_KEY_MODE_COUNT][CONFIG_KEY_LANES]
                   [CONFIG_KEY_NAME_LEN];
} Config;

/* キー数モード（5/7/9/10/14）→ key_bind のモード添字。対象外は -1 */
int config_key_mode_index(int key_mode);
/* モード添字 → キー数モード。範囲外は -1 */
int config_key_mode_at(int index);
/* そのモード/レーンの既定キー名。未使用レーンは "" を返す */
const char *config_key_default_name(int key_mode, int lane);

/* そのキー数モードでスクラッチを右端に置くか（1=右端）。
 * 対象は 5/7keys のみで、それ以外は常に 0（左端相当） */
int config_scratch_right(const Config *cfg, int key_mode);

/* HS の換算ヘルパー（スクロールモデル定数は上記） */
/* その設定で実際に効く倍率（表示時間方式では換算した倍率） */
double config_effective_hispeed(const Config *cfg);
/* 倍率 → 表示時間 ms（四捨五入） */
int    config_display_ms_for_hispeed(double hispeed);
/* 表示時間 ms → 倍率 */
double config_hispeed_for_display_ms(int display_ms);

void config_defaults(Config *cfg);

/* path から読み込む。ファイルが無くても既定値で 1 を返す。
 * 壊れた行・未知キーは無視する（Miyoo版と同じ契約） */
int config_load(Config *cfg, const char *path);

/* path へ書き出す。成功で 1、失敗で 0 */
int config_save(const Config *cfg, const char *path);

#endif /* F169_CONFIG_H */
