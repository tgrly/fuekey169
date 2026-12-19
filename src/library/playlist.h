/*
 * playlist.h - プレイリスト再生（ラウンドK）
 *
 * 複数のプレイリストを pak 内の playlists/ フォルダにテキスト
 * ファイルとして保持する。ファイル名 = プレイリスト名で、書式は
 * 「1行に1曲分の BMS ファイルパス」。'#' で始まる行はコメント、
 * 空行は無視する。相対パスはアプリの実行フォルダ（pak ルート）
 * からの相対として解釈する。
 *
 * SDL に依存しない純粋なモジュールとして実装し、--test で
 * 保存/読込/追加/削除/並び替え/ソートを検証できるようにしてある。
 * 表示用のタイトル/レベルは browser.c と同じ流儀で譜面ヘッダを
 * 軽く走査してキャッシュする。
 */

#ifndef PLAYLIST_H
#define PLAYLIST_H

#include <stddef.h>

#define PLAYLIST_NAME_LEN  64
#define PLAYLIST_PATH_LEN  1024
#define PLAYLIST_TITLE_LEN 256

typedef struct {
    char path[PLAYLIST_PATH_LEN];
    char title[PLAYLIST_TITLE_LEN];   /* UTF-8。無ければファイル名 */
    int  playlevel;                   /* #PLAYLEVEL。無ければ -1 */
} PlaylistEntry;

typedef struct {
    char name[PLAYLIST_NAME_LEN];
    PlaylistEntry *entries;
    int count;
    int cap;
} Playlist;

typedef struct {
    char (*names)[PLAYLIST_NAME_LEN];
    int count;
    int cap;
} PlaylistSet;

/* ソート方式 */
enum {
    PL_SORT_FILENAME = 0,
    PL_SORT_TITLE,
    PL_SORT_LEVEL,
    PL_SORT_COUNT
};

/* プレイリスト名として有効か（空でない、先頭が '.' でない、
 * パス区切りを含まない） */
int playlist_name_valid(const char *name);

/* dir 内のプレイリストファイル一覧を名前順に読み直す。
 * dir が無ければ 0 件で成功扱い（戻り値 1）。 */
int  playlist_set_scan(PlaylistSet *set, const char *dir);
void playlist_set_free(PlaylistSet *set);

/* dir/name のプレイリストを読む。ファイルが無ければ空のリストで
 * 成功（戻り値 1）。名前が不正なら 0。エントリの title/playlevel は
 * 読込時に走査して埋める（存在しないファイルはファイル名表示） */
int  playlist_load(Playlist *pl, const char *dir, const char *name);
/* dir/name へ書き出す（1行1パス）。成功で 1 */
int  playlist_save(const Playlist *pl, const char *dir);
void playlist_free(Playlist *pl);

/* 曲を追加する。追加できたら 1、既に同じパスがあれば 0 */
int  playlist_add(Playlist *pl, const char *path);
/* idx の曲を削除する。成功で 1 */
int  playlist_remove(Playlist *pl, int idx);
/* idx の曲を delta（-1=上 / +1=下）へ動かす。新しい idx を返す。
 * 端で動けない場合は元の idx、範囲外は -1 */
int  playlist_move(Playlist *pl, int idx, int delta);
/* mode (PL_SORT_*) で並び替える */
void playlist_sort(Playlist *pl, int mode);

/* 新規プレイリストを自動名（"PLAYLIST N"、空いている最小の N）で
 * 作り、空ファイルとして保存する。作れたら out_name に名前を書き、
 * set を読み直して 1 を返す */
int  playlist_create(PlaylistSet *set, const char *dir,
                     char *out_name, size_t out_size);

/* プレイリスト名を変更する。new_name が playlist_name_valid を
 * 満たし、既存プレイリスト名と重複せず（大文字小文字違いも重複と
 * みなす。ただし old_name 自身との大文字小文字違いだけの改名は
 * 許す）、old_name のファイルが存在する場合に rename(2) で改名し、
 * set を読み直して 1 を返す。old_name == new_name は、ファイルが
 * 存在すれば成功扱い（改名はしない）。失敗は 0 で、元のファイルは
 * 壊さない（改名先に既存ファイルがあれば上書きしない） */
int  playlist_rename(PlaylistSet *set, const char *dir,
                     const char *old_name, const char *new_name);

/* エントリの表示情報（title/playlevel）を譜面ヘッダから埋め直す */
void playlist_scan_entry(PlaylistEntry *e);

#endif /* PLAYLIST_H */
