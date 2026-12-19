/*
 * movie.h - 動画BGA デコーダ（FUEKEY169 新規実装、2026-12-06）
 *
 * 方式選定（design.md §5.3 / phase2-log.md の記録も参照）:
 *   対応すべき素材は2形式ある:
 *     (a) 原素材の MPEG-1 (.mpg/.mpeg/.m1v) — BMS の動画BGAの主流
 *     (b) アップスケール済みキャッシュの H.264 (.mp4) — フェーズ4成果物
 *
 *   採用した組み合わせ:
 *     (a) pl_mpeg（MIT、単一ヘッダ、C99）で自前デコードする。
 *         Miyoo版 FUEKEY の movie.c でも採用実績のあるデコーダで、
 *         MPEG-1 のデコード＋時刻同期の実績が既にある。
 *     (b) macOS では AVFoundation（OS 標準フレームワーク、
 *         src/platform/movie_avf.m）でデコードする。同梱物ゼロで
 *         H.264 のハードウェアデコードが使える。デコード用途での
 *         FFmpeg 等の外部ライブラリ同梱（libavc+minimp4 等）は
 *         ビルド/保守コストに見合わず不採用とした。
 *     (b') macOS 以外（Linux VM の検証環境）では .mp4 バックエンドが
 *         無いため、movie_open_bga は原素材 (a) へ自動フォールバック
 *         する。製品ターゲット（macOS）では両形式とも再生できる。
 *
 *   アップスケール済みキャッシュの解決（movie_open_bga）:
 *     tools/upscale/upscale_cached.py の命名規則
 *     {stem}__{model}__x{scale}__{sha256先頭16}.mp4 に一致するファイルを
 *     キャッシュディレクトリから探し、あればそちらを優先して開く。
 *     開けなければ（未対応プラットフォーム/破損）原素材へフォール
 *     バックする。キャッシュディレクトリの探索順:
 *       1. movie_set_upscale_cache_dir で知らされた置き場所
 *          （アプリ側が App Support 配下のキャッシュを渡す）
 *       2. 環境変数 FUEKEY169_UPSCALE_CACHE（開発ビルドのみ）
 *       3. <原素材のディレクトリ>/cache/upscale
 *       4. <原素材のディレクトリ>/../cache/upscale
 *       5. カレントディレクトリの cache/upscale
 *     注: C 側は sha256 を再計算しないため、一致判定は stem 前方一致＋
 *     拡張子まで（同 stem で内容が違うファイルが同居する場合は
 *     最初に見つかったものを使う）。完全なキー照合は残件。
 *
 *   静止画版の解決（bga_image_find_upscaled）:
 *     同じ命名規則・探索順で、拡張子だけ .png にしたもの。変換側
 *     （CoreUpscale / upscale_convert.py の image 出力）は静止画の
 *     キャッシュを常に PNG で書くため、原素材が BMP/PNG のどちら
 *     でも {stem}__*__.png が変換済み画像になる。実際の読み込みと
 *     フォールバックは bga.c の bga_bank_load が担う。
 *
 *   再生セマンティクス:
 *     - 動画は #BMP イベント発生時刻を 0 として再生する（呼び出し側が
 *       相対時刻を渡す）
 *     - 終端に達したら最終フレームを保持する（黒には戻さない）
 *     - 逆方向シーク（リワインド）はデコーダを作り直す/シークして
 *       対応する
 */

#ifndef F169_MOVIE_H
#define F169_MOVIE_H

#include <SDL.h>
#include <stddef.h>

typedef struct Movie Movie;

/* アップスケール済みキャッシュの置き場所をアプリ側から知らせる。
 * NULL / 空文字で解除（探索順1位が無くなる）。スレッドセーフ */
void movie_set_upscale_cache_dir(const char *dir);

/* 単一ファイルを拡張子で振り分けて開く。失敗は NULL */
Movie *movie_open_file(const char *path);

/* BGA 用: アップスケール済みキャッシュを優先して開く。
 * 実際に開いたパスを used_path へ、キャッシュ使用時は
 * *out_upscaled に 1 を書く（NULL 可）。失敗は NULL */
Movie *movie_open_bga(const char *orig_path, char *used_path,
                      size_t used_size, int *out_upscaled);

/* キャッシュ探索だけを行う（開かない）。見つかれば out に書いて 1 */
int movie_find_upscaled(const char *orig_path, char *out, size_t out_size);

/* 静止画版のキャッシュ探索（拡張子 .png）。規則は movie_find_upscaled
 * と同一で、bga.c が土台/レイヤー静止画の解決に使う */
int bga_image_find_upscaled(const char *orig_path, char *out,
                            size_t out_size);

void movie_close(Movie *mv);

int    movie_width(const Movie *mv);
int    movie_height(const Movie *mv);
double movie_fps(const Movie *mv);
int    movie_upscaled(const Movie *mv);
const char *movie_backend_name(const Movie *mv); /* "pl_mpeg"/"avfoundation" */

/* t_ms（動画先頭からの相対時刻）時点のフレームを target
 * （movie_width x movie_height の RGBA32 サーフェス）へ書く。
 * 戻り値: 1 = 新しいフレームを書いた / 0 = 前回と同じフレーム
 *         -1 = デコード不能（未提示含む）。終端では最終フレームを
 *         保持し、以降は 0 を返し続ける */
int movie_frame_at(Movie *mv, double t_ms, SDL_Surface *target);

/* 最後に提示したフレームの時刻（ms、動画相対）。未提示は -1 */
double movie_presented_ms(const Movie *mv);
/* これまでに提示した distinct フレーム数 */
long movie_frames_presented(const Movie *mv);

#endif /* F169_MOVIE_H */
