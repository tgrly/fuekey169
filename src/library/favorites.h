/*
 * favorites.h - お気に入り（ラウンドAR）
 *
 * お気に入りに登録した譜面のパスを、fuekey.cfg と同じアプリ
 * フォルダの favorites.txt に「1行に1曲のパス」で保持する。
 * 書式・同一性の流儀はプレイリスト（playlist.h）に合わせる:
 *   - 相対パスはアプリの実行フォルダ（pak ルート）からの相対
 *   - 曲の同一性はパス文字列の完全一致（strcmp）
 *   - '#' で始まる行と空行は読み込み時に無視する
 *
 * SDL に依存しない純粋なモジュールとして実装し、--test で
 * トグル/保存/再読込を検証できるようにしてある。
 * 存在しないファイルのエントリは読み込み時に落とさない
 * （表示側で存在チェックする）。
 */

#ifndef FAVORITES_H
#define FAVORITES_H

#include <stddef.h>

#define FAV_PATH_LEN 1024

typedef struct {
    char (*paths)[FAV_PATH_LEN];   /* 登録順を保持する */
    int count;
    int cap;
    char file[FAV_PATH_LEN];       /* fav_load で覚えた保存先。
                                      fav_toggle/fav_remove はここへ即保存する */
} Favorites;

/* file から読み込む。ファイルが無ければ空で成功（戻り値 1）。
 * 重複行は最初の1件だけ残す。file のパスを構造体に覚える */
int  fav_load(Favorites *f, const char *file);
/* file へ書き出す（1行1パス）。成功で 1 */
int  fav_save(const Favorites *f, const char *file);
void fav_free(Favorites *f);

/* path が登録済みなら 1 */
int  fav_is(const Favorites *f, const char *path);
/* 登録されていれば解除、なければ追加し、変更後の状態を返す
 * （追加されたら 1、解除されたら 0）。変更があったら fav_load で
 * 覚えた保存先へ即保存する（保存先が無い/失敗でも状態は変わる） */
int  fav_toggle(Favorites *f, const char *path);
/* 登録されていれば解除して 1（即保存する）。なければ 0 */
int  fav_remove(Favorites *f, const char *path);
/* 登録数 */
int  fav_count(const Favorites *f);
/* idx 番目のパス。範囲外は NULL */
const char *fav_path_at(const Favorites *f, int idx);

#endif /* FAVORITES_H */
