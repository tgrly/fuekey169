/*
 * playview.h - プレイ画面の描画（FUEKEY169 製品描画モジュール）
 *
 * tests/realtime_test.c で検証した描画（左レーン／右 BGA 16:9、
 * BGA 余白モード 0..4、判定・コンボ・ゲージ・スコア帯）を製品側へ
 * 切り出したもの。描画ロジックは realtime_test と同一で、差分は
 *   - ハイスピードを引数で受ける（px_per_ms = 0.42 × hispeed）
 *   - ポーズ表示（paused のとき中央に PAUSED を重ねる）
 *   - タイトル等の文字列は chart から内部で SJIS→UTF-8 変換する
 * の3点のみ。
 *
 * 余白モードの生成方法・低頻度更新・時間方向平滑化は realtime_test
 * （phase2-log.md「BGA余白 案4の既定化」）と同一。
 */
#ifndef F169_PLAYVIEW_H
#define F169_PLAYVIEW_H

#include <SDL.h>
#include "bms.h"
#include "judge.h"
#include "player.h"
#include "bga.h"
#include "config.h"

typedef struct PlayView PlayView;

/* レンダラに紐付けて生成する。フォントは fontpath で解決する
 * （失敗しても NULL フォントで描画継続する） */
PlayView *playview_create(SDL_Renderer *ren);
void      playview_destroy(PlayView *pv);

/* BGA 余白モード（config の bga_margin_mode と同じ 0..4） */
void playview_set_margin_mode(PlayView *pv, int mode);
int  playview_margin_mode(const PlayView *pv);

/* グルーヴゲージはレーン右の縦バーのみ（横ゲージと
 * gauge_orientation 設定は 2026-12-06 の本人指示で撤廃） */

/* プレイ画面のヘッダーレス化 A/B（config の header_mode と同じ
 * 0=A（消す）/ 1=B（移す、既定））。どちらのパターンでも上部
 * ヘッダーバーは描かず、BGA 下にタイトルブロック（曲名／
 * アーティスト／ジャンル／BPM／ノーツ数／演奏時間）を置く。
 * A はヘッダーにしか無かった要素（ロゴ、キーモード・難易度）を
 * 表示せず、B はキーモード・難易度をタイトルブロック内へ移す */
void playview_set_header_mode(PlayView *pv, int mode);
int  playview_header_mode(const PlayView *pv);

/* ダークモード（config の dark_mode と同じ 0=ライト / 1=ダーク）。
 * 背景・レーン・文字・ゲージ等の配色パレットを切り替える。
 * BGA 映像そのものと判定色・アクセントは両モード共通 */
void playview_set_dark_mode(PlayView *pv, int dark);
int  playview_dark_mode(const PlayView *pv);

/* 判定表示（PGREAT 等のポップアップ＋コンボ）の縦位置オフセット
 * px（config の judge_y_offset と同じ -120..+120、既定 0） */
void playview_set_judge_y_offset(PlayView *pv, int offset_px);
int  playview_judge_y_offset(const PlayView *pv);

/* FAST/SLOW 表示（config の show_fast_slow と同じ 0/1、既定 1）。
 * OFF では判定ポップアップ脇の FAST / SLOW を描かない */
void playview_set_show_fast_slow(PlayView *pv, int on);
int  playview_show_fast_slow(const PlayView *pv);

/* トースト（操作フィードバック）: 文字列を譜面位置 now_ms から
 * 1.2 秒間、画面上端中央に表示する（HS変更・オートプレイ切替用） */
void playview_toast(PlayView *pv, const char *text, double now_ms);

/* ノートヒット演出（Miyoo版 fx の移植）: 判定確定時に judge の
 * on_judge から呼ばれる。リワインド復元時は clear で消す */
void playview_fx_hit(PlayView *pv, int lane, int kind);
void playview_fx_clear(PlayView *pv);

/* 生成映像へのミス割り込みレイヤーの意匠（0=A タイポ帯 /
 * 1=D 警告ストライプ枠）。通常はプレイ開始（PlayView 生成）
 * 時にランダムで決まり、そのプレイ中は固定される。これは
 * テスト等の直接指定用 */
void playview_set_miss_style(PlayView *pv, int style);
int  playview_miss_style(const PlayView *pv);

/* キーコンフィグを反映する（キーキャップのラベル表示用）。
 * レーン配置そのものは譜面の key_mode で決まる（5/7/9/10/14）。
 * 未設定時は config の既定配置で初期化される */
void playview_set_key_config(PlayView *pv, const Config *cfg);

/* スクラッチの画面位置（config の scratch_pos_5 / _7 と同じ
 * 0=左端 / 1=右端、既定 0）。対象は 5/7keys のみで、それ以外の
 * key_mode は無視される（getter は 0 を返す）。通常は
 * playview_set_key_config が Config から取り込むため、これは
 * テスト等の直接指定用 */
void playview_set_scratch_pos(PlayView *pv, int key_mode, int right);
int  playview_scratch_pos(const PlayView *pv, int key_mode);

/* 1:1 BGA 向けレイアウト（案W修正版、2026-12-11 本人採用）を
 * 適用するか。対象は 7keys のみで、土台レイヤーの代表画像
 * （最初の土台イベントで読み込めたもの）のアスペクト比が
 * 0.9〜1.1 のとき 1。演奏中に枠を切り替えないため、現在の
 * 表示画像ではなく代表画像で判定する。out_w/out_h には代表
 * 画像の寸法（無ければ 0）を返す。診断ログ用に公開する */
int playview_square_bga_layout(const BmsChart *c, const BgaBank *bank,
                               int *out_w, int *out_h);

/* 1フレーム描画する。論理座標は 1920x1080 固定
 * （呼び出し側で SDL_RenderSetLogicalSize を設定すること） */
void playview_draw(PlayView *pv, const BmsChart *c, Judge *jg, Player *pl,
                   BgaBank *bank, double pos, double last_poor_ms,
                   double hispeed, int paused);

/* ロード中画面（game_start の読み込み中に game.c から呼ぶ）。
 * パレット背景の中央に曲名／アーティスト／工程名／進捗バーを
 * 描く。意匠は選曲画面の生成中ステータス帯（GenerationStatusBar）
 * に合わせる: バーは hairline 系トラック＋オレンジの進捗、
 * 文字は muted 系、アクセントは進捗部のみ。total <= 0 のときは
 * 工程名のみでバーは枠だけにする。内部で SDL_RenderPresent
 * まで行う（呼び出し側はメインスレッドで同期ロード中） */
void playview_draw_loading(PlayView *pv, const BmsChart *c,
                           const char *stage, int done, int total);

#endif /* F169_PLAYVIEW_H */
