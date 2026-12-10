/*
 * score_test.c - ベストスコア永続化（src/library/score.c）の検証
 *
 * 使い方: score_test [作業フォルダ]
 *
 * やること:
 *   1. 初記録 → 即保存 → 再読込でベストが一致すること
 *   2. 低いスコアでは更新されず、高いスコアでは更新されること
 *   3. 同点 SCORE では EX が高い方が勝ち、完全同点は先勝ち
 *   4. 判定内訳・CLEAR/FAILED・日時が往復すること
 *   5. 壊れた行・コメント行を無視すること、重複行はベストを残すこと
 *   6. config の upscale_model が保存→再読込で保持されること
 *
 * 終了コード: 0 = 全検証パス、1 = 検証失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "score.h"
#include "config.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static ScoreEntry make_entry(const char *path, int score, int ex,
                             int cleared, long long at)
{
    ScoreEntry e;
    memset(&e, 0, sizeof e);
    snprintf(e.path, sizeof e.path, "%s", path);
    e.score = score;
    e.ex_score = ex;
    e.max_combo = score / 1000;
    e.cleared = cleared;
    e.full_combo = 0;
    e.played_at = at;
    e.count[0] = 100; e.count[1] = 20; e.count[2] = 3;
    e.count[3] = 1;   e.count[4] = 0;  e.count[5] = 2;
    return e;
}

int main(int argc, char **argv)
{
    const char *work = argc > 1 ? argv[1] : "/tmp/f169scoretest";
    char cmd[1200];
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", work);
    if (system(cmd) != 0) { fprintf(stderr, "mkdir failed\n"); return 2; }
    char file[1200];
    snprintf(file, sizeof file, "%s/scores.txt", work);
    remove(file);   /* 再実行でも素の状態から始める */

    /* ---- 1. 初記録と往復 ---- */
    ScoreBook book;
    score_load(&book, file);
    CHECK(score_count(&book) == 0, "starts empty (%d)", score_count(&book));
    ScoreEntry e1 = make_entry("/charts/a.bms", 150000, 240, 1, 1765000000LL);
    CHECK(score_record(&book, &e1) == 1, "first record is a new best");
    CHECK(score_count(&book) == 1, "one entry stored");
    score_free(&book);

    score_load(&book, file);
    const ScoreEntry *best = score_best(&book, "/charts/a.bms");
    CHECK(best != NULL, "best found after reload");
    if (best) {
        CHECK(best->score == 150000 && best->ex_score == 240,
              "score/ex round trip (%d/%d)", best->score, best->ex_score);
        CHECK(best->count[0] == 100 && best->count[5] == 2,
              "judge counts round trip (PGREAT=%d EMPTY=%d)",
              best->count[0], best->count[5]);
        CHECK(best->cleared == 1 && best->played_at == 1765000000LL,
              "cleared/date round trip (%d/%lld)",
              best->cleared, best->played_at);
        CHECK(best->max_combo == 150, "max combo round trip (%d)",
              best->max_combo);
    }
    CHECK(score_best(&book, "/charts/none.bms") == NULL,
          "unknown chart has no best");

    /* ---- 2. 更新規則 ---- */
    ScoreEntry low = make_entry("/charts/a.bms", 120000, 200, 1, 1765000100LL);
    CHECK(score_record(&book, &low) == 0, "lower score does not replace");
    best = score_best(&book, "/charts/a.bms");
    CHECK(best && best->score == 150000, "best unchanged (%d)",
          best ? best->score : -1);

    ScoreEntry high = make_entry("/charts/a.bms", 150000, 260, 1, 1765000200LL);
    CHECK(score_record(&book, &high) == 1, "same score, higher EX replaces");
    best = score_best(&book, "/charts/a.bms");
    CHECK(best && best->ex_score == 260 && best->played_at == 1765000200LL,
          "EX tie-break applied (%d)", best ? best->ex_score : -1);

    ScoreEntry tie = make_entry("/charts/a.bms", 150000, 260, 0, 1765000300LL);
    CHECK(score_record(&book, &tie) == 0, "exact tie keeps the earlier record");
    best = score_best(&book, "/charts/a.bms");
    CHECK(best && best->played_at == 1765000200LL,
          "earlier date kept on tie (%lld)", best ? best->played_at : -1);

    ScoreEntry failed = make_entry("/charts/b.bms", 80000, 130, 0, 1765000400LL);
    CHECK(score_record(&book, &failed) == 1, "FAILED result also recorded");
    score_free(&book);

    /* ---- 3. 壊れた行・重複行への耐性 ---- */
    FILE *fp = fopen(file, "a");
    CHECK(fp != NULL, "scores file appendable");
    if (fp) {
        fputs("garbage line without tabs\n", fp);
        fputs("# comment\n", fp);
        /* a.bms の重複行（低いスコア）は読み込み時に負ける */
        fputs("90000\t150\t90\t1\t0\t1765000500\t1,2,3,4,5,6\t/charts/a.bms\n", fp);
        fclose(fp);
    }
    score_load(&book, file);
    CHECK(score_count(&book) == 2, "two charts after messy reload (%d)",
          score_count(&book));
    best = score_best(&book, "/charts/a.bms");
    CHECK(best && best->score == 150000, "best survives duplicate rows (%d)",
          best ? best->score : -1);
    score_free(&book);

    /* ---- 4. config の upscale_model 往復 ---- */
    char cfgpath[1200];
    snprintf(cfgpath, sizeof cfgpath, "%s/fuekey169.cfg", work);
    remove(cfgpath);
    Config cfg;
    config_defaults(&cfg);
    cfg.upscale_model = 2;
    cfg.upscale_mode = 4;
    CHECK(config_save(&cfg, cfgpath) == 1, "config saved");
    Config back;
    config_load(&back, cfgpath);
    CHECK(back.upscale_model == 2, "upscale_model round trip (%d)",
          back.upscale_model);
    /* upscale_mode は ON/OFF のみ（2026-12-08 本人指示）で、旧値 4 は
     * 読み込み時に ON=1 へ移行する（library_test の移行チェックと
     * 同じ期待値） */
    CHECK(back.upscale_mode == 1,
          "upscale_mode legacy 4 migrated to ON (%d)",
          back.upscale_mode);

    printf(failures ? "score_test: FAIL (%d)\n" : "score_test: ALL PASS\n",
           failures);
    return failures ? 1 : 0;
}
