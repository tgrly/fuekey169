/*
 * library.h - FUEKEY169 ライブラリ層（曲フォルダ走査＋メタデータ）
 *
 * Miyoo版 browser.c から「走査・メタデータ抽出」だけを分離して
 * 取り込んだもの。browser.c 本体は持たない:
 *   - 持ってきたもの: 譜面ヘッダの軽走査（#TITLE / #ARTIST /
 *     #GENRE / #PLAYLEVEL / #BPM / #RANK、SJIS→UTF-8 変換、
 *     タイトルが無ければファイル名で代替）、拡張子判定
 *     （.bms/.bme/.bml）、再帰ディレクトリ走査
 *   - 持ってこなかったもの（Miyoo固有・画面側の関心事）:
 *     Browser 状態機械（カーソル/スクロール/フォルダ階層移動）、
 *     SP5keys フィルタ、動画コーデック分類（codecprobe /
 *     moviecache 変換キャッシュ）、分類キャッシュと scanstate
 *     永続化、一覧キャッシュ、起動時 prescan。FUEKEY169 では
 *     DP/7keys も表示対象なので SP5keys フィルタは入れない
 *
 * メタデータは2段構え:
 *   - library_scan(): ヘッダ軽走査のみ（高速、タイル一覧用）
 *   - library_enrich(): 既存コア bms_load で全件パースし、
 *     キー数（key_mode）・ノート数・演奏時間を埋める（重いので
 *     呼び出し側がタイミングを選ぶ。失敗した譜面は parsed=0）
 *
 * SDL 非依存の純粋モジュール（sjis と bms にのみ依存）。
 */

#ifndef F169_LIBRARY_H
#define F169_LIBRARY_H

#include <stddef.h>

#define LIB_NAME_LEN 256
#define LIB_PATH_LEN 1024
#define LIB_TEXT_LEN 256

typedef struct {
    char path[LIB_PATH_LEN];      /* フルパス */
    char name[LIB_NAME_LEN];      /* ファイル名 */
    /* ヘッダ軽走査（UTF-8 変換済み） */
    int  has_info;
    char title[LIB_TEXT_LEN];     /* 無ければファイル名（拡張子なし） */
    char artist[LIB_TEXT_LEN];
    char genre[LIB_TEXT_LEN];
    int  playlevel;               /* #PLAYLEVEL。無ければ -1 */
    double bpm;                   /* #BPM 初期値。無ければ 0 */
    int  rank;                    /* #RANK。無ければ 2（BMS既定） */
    /* library_enrich() で埋める譜面種別（選曲の譜面選択 UI 用） */
    int  difficulty;              /* #DIFFICULTY (1-5)。無ければ 0 */
    char chart_name[LIB_TEXT_LEN]; /* bmson info.chart_name
                                      （例 "ANOTHER"）。BMS では空 */
    /* library_enrich() で埋める（parsed が立ったものだけ有効） */
    int  parsed;
    int  key_mode;                /* 5 / 7（将来 10 / 14） */
    int  lane_count;
    int  player;                  /* #PLAYER */
    int  total_notes;
    double duration_ms;           /* 演奏時間 */
    /* 走査ルートからの相対フォルダパス（'/' 区切り、ルート直下は ""）。
     * グループ（フォルダ階層）列挙の照合キー。ディスク上の生バイト列 */
    char folder[LIB_PATH_LEN];
    /* library_enrich() がパース結果から計算する静止画サムネイル
     * 候補のフルパス（無ければ空）。表示側が同じ選定のために
     * 再パースする二重コストを避けるための共有フィールド */
    char thumb_path[LIB_PATH_LEN];
    /* 土台 BGA イベントが実在ファイルを参照しているか
     * （library_enrich がパース結果から計算。parsed が立った
     * ものだけ有効。選曲画面の ZIDOEIZO チップ判定用で、
     * ブリッジ側 chart_has_base_bga_loaded と同じ条件） */
    int  has_base_bga;
    /* ディスクキャッシュ照合用（library_scan が stat で埋める） */
    long long file_mtime;
    long long file_size;
    int  from_cache;   /* キャッシュから復元済み（再パース不要） */
} SongEntry;

/* フォルダ階層の1ノード（グループ）。
 * library_scan() がエントリの folder から自動構築する。
 * 祖先フォルダも（直下に譜面が無くても）ノードとして含むので、
 * UI は parent を辿るだけでドリルダウンの木を描ける */
typedef struct {
    char rel[LIB_PATH_LEN];    /* ルートからの相対パス（"" はルート自体） */
    char name[LIB_NAME_LEN];   /* 表示名（末尾要素、SJIS→UTF-8 変換済み。
                                  ルートは ""） */
    int  depth;                /* 階層の深さ（ルート = 0） */
    int  chart_count;          /* このフォルダ直下の譜面数 */
    int  total_charts;         /* サブフォルダ以下を含む譜面数 */
    int  subfolder_count;      /* 直下のサブフォルダ数 */
} LibGroup;

typedef struct {
    SongEntry *entries;
    int count;
    int cap;
    LibGroup *groups;
    int group_count;
    int group_cap;
} Library;

/* ソート方式（Miyoo版 browser の BSORT_* と同じキー構成） */
enum {
    LIB_SORT_ARTIST = 0,   /* アーティスト → タイトル → パス */
    LIB_SORT_TITLE,        /* タイトル → アーティスト → パス */
    LIB_SORT_LEVEL         /* レベル昇順（無しは最後）→ タイトル */
};

/* root 以下を再帰走査（深さ上限 6）して譜面ファイルを集め、
 * ヘッダ軽走査でメタデータを埋め、ARTIST 順に並べて返す。
 * root が開けなければ 0。隠しファイル/フォルダ（'.' 始まり）は
 * 除外する（Miyoo版 prescan と同じ流儀） */
int  library_scan(Library *lib, const char *root);
void library_free(Library *lib);
void library_sort(Library *lib, int mode);

/* 全エントリを bms_load でパースして key_mode/total_notes/
 * duration_ms 等を埋める。成功件数を返す */
int  library_enrich(Library *lib);

/* メタデータのディスクキャッシュ（任意）。ファイルパスを設定すると、
 * library_scan は (パス, 更新時刻, サイズ) が一致するエントリの
 * ヘッダ＋enrich 結果をキャッシュから復元し、library_enrich は
 * 復元済みエントリのパースを省略して、終わりにキャッシュを
 * 書き直す。未設定（NULL）なら従来どおり毎回パースする。
 * 初回や譜面差し替え時はフルパースになるが、2回目以降の起動は
 * 走査＋stat だけで済む（実測の根拠は design.md 参照） */
void library_set_cache_file(const char *path);

/* idx 番目のエントリ。範囲外は NULL */
const SongEntry *library_at(const Library *lib, int idx);

/* パス完全一致で探す。無ければ NULL */
const SongEntry *library_find(const Library *lib, const char *path);

/* ---- フォルダグループ（階層）列挙 ----
 * グループは rel の辞書順（祖先が子より前に来る）で並ぶ */
int library_group_count(const Library *lib);
const LibGroup *library_group_at(const Library *lib, int idx);

/* rel 完全一致でグループを探す。無ければ NULL */
const LibGroup *library_group_find(const Library *lib, const char *rel);

/* rel の親フォルダの rel を out に書く（ルートの親はルート自身 ""）。
 * 戻り値: out へのポインタ */
const char *library_group_parent(const char *rel, char *out, size_t out_size);

/* フォルダ rel 配下のエントリのライブラリ内 index を out_indices に
 * 書く（現在のソート順を保つ）。recursive=0 は直下のみ、1 は
 * サブフォルダ以下も含む。戻り値は一致した総数（max を超えた分は
 * 書き込まれないが総数には数える） */
int library_group_entries(const Library *lib, const char *rel,
                            int recursive, int *out_indices, int max);

/* 単一ファイルのヘッダ軽走査（browser_read_header の後継）。
 * title/artist は UTF-8。タイトルが無ければファイル名で代替 */
void library_read_header(const char *path, char *title, size_t title_size,
                         char *artist, size_t artist_size, int *playlevel);

#endif /* F169_LIBRARY_H */
