/*
 * score.h - ベストスコアの永続化（フェーズ5）
 *
 * 譜面ごとのベスト記録を、favorites.txt と同じアプリフォルダの
 * scores.txt に保持する。1譜面1エントリ（ベストのみ）で、保持する
 * のは SCORE（20万点満点）/ EXスコア / 最大コンボ / 判定内訳
 * （PGREAT/GREAT/GOOD/BAD/POOR/EMPTY_POOR）/ CLEAR・FAILED /
 * フルコンボ / その記録を出したプレイ日時。
 *
 * ファイル書式（1行1エントリ、タブ区切り。パスは最後のフィールド
 * なので空白を含んでもよい）:
 *   score \t ex \t max_combo \t cleared \t full_combo \t played_at
 *         \t c0,c1,c2,c3,c4,c5 \t path
 * '#' で始まる行と空行は読み込み時に無視する（favorites と同じ流儀）。
 * 曲の同一性はパス文字列の完全一致（strcmp）。
 *
 * ベストの更新規則: SCORE が高い方を残す。同点なら EX が高い方、
 * それも同点なら先に記録した方（日時もそのまま）。score_record は
 * favorites の流儀で、変更があったら score_load で覚えた保存先へ
 * 即保存する。
 *
 * SDL に依存しない純粋なモジュール。
 */

#ifndef F169_SCORE_H
#define F169_SCORE_H

#include <stddef.h>

#define SCORE_PATH_LEN 1024
#define SCORE_COUNT_KINDS 6   /* judge の JUDGE_PGREAT..JUDGE_EMPTY_POOR */

typedef struct {
    char      path[SCORE_PATH_LEN];
    int       score;                    /* 20万点満点スコア */
    int       ex_score;
    int       count[SCORE_COUNT_KINDS]; /* 判定内訳 */
    int       max_combo;
    int       cleared;                  /* 1=CLEAR / 0=FAILED */
    int       full_combo;               /* 1=フルコンボ */
    long long played_at;                /* unix time（秒）。0=不明 */
} ScoreEntry;

typedef struct {
    ScoreEntry *entries;
    int count;
    int cap;
    char file[SCORE_PATH_LEN];   /* score_load で覚えた保存先。
                                    score_record はここへ即保存する */
} ScoreBook;

/* file から読み込む。ファイルが無ければ空で成功（戻り値 1）。
 * 同じパスの行が複数あればベストの方を残す。file のパスを
 * 構造体に覚える */
int  score_load(ScoreBook *b, const char *file);
/* file へ書き出す。成功で 1 */
int  score_save(const ScoreBook *b, const char *file);
void score_free(ScoreBook *b);

/* path のベスト記録。無ければ NULL */
const ScoreEntry *score_best(const ScoreBook *b, const char *path);

/* 1プレイの結果を記録する。ベストが更新されたら 1（初記録を含む）、
 * 更新されなければ 0。更新があった場合は保存先へ即保存する
 * （保存先が無い/失敗でもメモリ上の状態は変わる） */
int  score_record(ScoreBook *b, const ScoreEntry *entry);

/* 登録数 */
int  score_count(const ScoreBook *b);

#endif /* F169_SCORE_H */
