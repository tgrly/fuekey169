/*
 * rewind_test.c - FUEKEY169 フェーズ3先行 リワインド検証ハーネス
 *
 * 使い方: rewind_test <test.bms> <min7k.bms>
 *
 * Miyoo版 charttest の check_rewind_test1 と同じ流儀: 模擬入力を
 * 実機メインループと同じ順序（位置を進める → 判定更新 → POOR 追跡 →
 * スナップショット取得 → 入力イベント）で流し、リワインドは実物の
 * rewind_back() を呼ぶ。
 *
 * シナリオ:
 *   1. 途中まで完璧プレイ → 1小節リワインド → 判定状態が対象小節頭の
 *      スナップショットと完全一致（全ノート state 含む）→ 再演奏すると
 *      直通の完璧プレイと同じ最終結果になる
 *   2. 4小節リワインドの曲頭クランプ、曲頭での再リワインド、
 *      1小節ずつの連続リワインド
 *   3. POOR（LN 見逃し）の後にリワインドすると last_poor_ms も戻る
 *   4. min7k でも同じ往復（スナップショット一致＋再演奏一致）
 *
 * 終了コード: 0 = 全検証パス、1 = 検証失敗、2 = 使い方/ロード失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bms.h"
#include "judge.h"
#include "player.h"
#include "rewind.h"
#include "sound.h"

typedef struct { double time; int lane; int is_release; } SimEvent;

typedef struct { SimEvent *ev; int count; } SimEvents;

static int sim_cmp(const void *a, const void *b)
{
    const SimEvent *x = a, *y = b;
    if (x->time != y->time) return x->time < y->time ? -1 : 1;
    return y->is_release - x->is_release;   /* 同時刻は解放が先 */
}

/* core_test と同じ完璧プレイのイベント列を作る */
static void sim_build(const BmsChart *c, SimEvents *se)
{
    se->ev = malloc(sizeof(SimEvent) * (size_t)(c->note_count * 2 + 1));
    se->count = 0;
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        se->ev[se->count++] = (SimEvent){ n->time_ms, n->lane, 0 };
        double rel = n->is_ln ? n->end_ms + 30.0 : n->time_ms + 30.0;
        for (int k = i + 1; k < c->note_count; k++) {
            if (c->notes[k].lane == n->lane) {
                if (rel > c->notes[k].time_ms) rel = c->notes[k].time_ms;
                break;
            }
        }
        se->ev[se->count++] = (SimEvent){ rel, n->lane, 1 };
    }
    qsort(se->ev, (size_t)se->count, sizeof(SimEvent), sim_cmp);
}

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

/* ------------------------------------------------------------------ */

typedef struct {
    Judge  *jg;
    Rewind *rw;
    Player *pl;
    double  last_poor;
    int     prev_poor;
    double  pos;
} RSim;

static void rsim_track_poor(RSim *s)
{
    if (s->jg->count[JUDGE_POOR] > s->prev_poor) {
        s->prev_poor = s->jg->count[JUDGE_POOR];
        s->last_poor = s->jg->last_pos_ms;
    }
}

static SoundBank empty_bank;

static void rsim_init(RSim *s, Judge *jg, Rewind *rw, Player *pl,
                      const BmsChart *c)
{
    judge_init(jg, c);
    player_init(pl, c, &empty_bank);   /* シークは bank を参照しない */
    rewind_init(rw, c, jg);
    s->jg = jg;
    s->rw = rw;
    s->pl = pl;
    s->last_poor = -1.0;
    s->prev_poor = 0;
    s->pos = 0.0;
}

static void rsim_advance(RSim *s, const SimEvents *se, int *ei, double target)
{
    while (s->pos < target) {
        double pos = s->pos + 10.0;
        if (pos > target) pos = target;
        s->pos = pos;
        judge_update(s->jg, pos);
        rsim_track_poor(s);
        rewind_update(s->rw, s->jg, pos, s->last_poor);
        while (*ei < se->count && se->ev[*ei].time <= pos) {
            const SimEvent *e = &se->ev[*ei];
            (*ei)++;
            judge_update(s->jg, e->time);
            if (e->is_release) {
                judge_release(s->jg, e->lane, e->time);
            } else {
                JudgeEvent jev;
                judge_press(s->jg, e->lane, e->time, &jev);
            }
            rsim_track_poor(s);
        }
    }
}

static int rsim_rewind(RSim *s, const SimEvents *se, int *ei, int back)
{
    double out_poor = s->last_poor;
    int t = rewind_back(s->rw, s->jg, s->pl, back,
                        sound_clock_frames(), &out_poor);
    if (t < 0) return -1;
    s->last_poor = out_poor;
    s->prev_poor = s->jg->count[JUDGE_POOR];
    s->pos = s->rw->chart->measure_start_ms[t];
    *ei = 0;
    while (*ei < se->count && se->ev[*ei].time < s->pos) (*ei)++;
    return t;
}

/* 判定状態がスナップショットと一致するか（集計＋全ノート state） */
static int state_matches_snapshot(const Judge *jg, const JudgeSnapshot *snap)
{
    if (jg->judged != snap->judged || jg->combo != snap->combo ||
        jg->max_combo != snap->max_combo || jg->gauge != snap->gauge ||
        jg->money != snap->money)
        return 0;
    for (int k = 0; k < JUDGE_KIND_COUNT; k++)
        if (jg->count[k] != snap->count[k]) return 0;
    for (int i = 0; i < snap->note_count; i++)
        if (judge_note_state(jg, i) != snap->state[i]) return 0;
    return 1;
}

static void check_perfect_final(const Judge *jg, const BmsChart *c,
                                const char *tag)
{
    CHECK(jg->count[JUDGE_PGREAT] == c->note_count &&
          judge_score(jg) == 200000 &&
          judge_ex_score(jg) == c->note_count * 2 &&
          jg->max_combo == c->note_count && judge_all_done(jg),
          "%s: replay == straight perfect run (pgreat=%d score=%d ex=%d max=%d)",
          tag, jg->count[JUDGE_PGREAT], judge_score(jg),
          judge_ex_score(jg), jg->max_combo);
}

/* ------------------------------------------------------------------ */

static void run_test_bms(const char *path)
{
    char err[256];
    BmsChart *c = bms_load(path, err, sizeof err);
    CHECK(c != NULL, "load %s (%s)", path, c ? "ok" : err);
    if (!c) return;
    printf("-- rewind scenarios on %s (notes=%d measures=%d) --\n",
           path, c->note_count, c->measure_count);

    SimEvents se;
    sim_build(c, &se);
    Judge jg;
    Rewind rw;
    Player pl;
    RSim s;
    int ei, t;

    /* --- シナリオ1: 1小節リワインドとスナップショット一致、再演奏 --- */
    rsim_init(&s, &jg, &rw, &pl, c);
    ei = 0;
    rsim_advance(&s, &se, &ei, 6000.0);
    CHECK(jg.judged == 14 && jg.count[JUDGE_PGREAT] == 14,
          "s1 pre: judged=%d pgreat=%d at 6000ms (Miyoo charttest hand values)",
          jg.judged, jg.count[JUDGE_PGREAT]);
    CHECK(rw.used == 0, "s1 pre: REWIND USED not set");
    int cur_before = rw.cur_measure;
    t = rsim_rewind(&s, &se, &ei, 1);
    CHECK(t == cur_before - 1 && t == 2,
          "s1: rewind 1 from measure %d -> %d", cur_before, t);
    CHECK(rw.used == 1, "s1: REWIND USED flag set");
    CHECK(t >= 0 && state_matches_snapshot(&jg, &rw.points[t].judge),
          "s1: judge state == snapshot at measure head %d "
          "(judged=%d combo=%d gauge=%.1f)",
          t, jg.judged, jg.combo, jg.gauge);
    CHECK(jg.judged == 10 && jg.count[JUDGE_PGREAT] == 10 && jg.combo == 10,
          "s1: hand-check judged=10 pgreat=10 combo=10");
    rsim_advance(&s, &se, &ei, c->duration_ms + 1000.0);
    check_perfect_final(&jg, c, "s1");
    rewind_free(&rw);
    judge_free(&jg);

    /* --- シナリオ2: 4小節クランプと連続リワインド --- */
    rsim_init(&s, &jg, &rw, &pl, c);
    ei = 0;
    rsim_advance(&s, &se, &ei, 10000.0);
    t = rsim_rewind(&s, &se, &ei, 4);
    CHECK(t == 0 && jg.judged == 0 && jg.gauge == 0.0,
          "s2: rewind 4 from measure 4 -> song start (judged=%d)", jg.judged);
    t = rsim_rewind(&s, &se, &ei, 1);
    CHECK(t == 0 && jg.judged == 0,
          "s2: rewind at measure 0 clamps to 0 (state kept)");
    rewind_free(&rw);
    judge_free(&jg);

    rsim_init(&s, &jg, &rw, &pl, c);
    ei = 0;
    rsim_advance(&s, &se, &ei, 10000.0);
    t = rsim_rewind(&s, &se, &ei, 1);
    CHECK(t == 3 && jg.judged == 14, "s2: chain 4->3 (judged=%d)", jg.judged);
    t = rsim_rewind(&s, &se, &ei, 1);
    CHECK(t == 2 && jg.judged == 10, "s2: chain 3->2 (judged=%d)", jg.judged);
    t = rsim_rewind(&s, &se, &ei, 1);
    CHECK(t == 1 && jg.judged == 7, "s2: chain 2->1 (judged=%d)", jg.judged);
    rewind_free(&rw);
    judge_free(&jg);

    /* --- シナリオ3: POOR の後のリワインドで last_poor も戻る --- */
    {
        /* スクラッチ LN（@6700、終端 @7700）の押下/解放だけを除いた
         * イベント列を作る（charttest と同じ手口） */
        SimEvents f;
        f.ev = malloc(sizeof(SimEvent) * (size_t)(se.count + 1));
        f.count = 0;
        for (int i = 0; i < se.count; i++) {
            const SimEvent *e = &se.ev[i];
            if (e->lane == BMS_LANE_SCRATCH &&
                ((e->time > 6699.0 && e->time < 6701.0) ||
                 (e->time > 7729.0 && e->time < 7731.0)))
                continue;
            f.ev[f.count++] = *e;
        }
        rsim_init(&s, &jg, &rw, &pl, c);
        ei = 0;
        rsim_advance(&s, &f, &ei, 8000.0);
        CHECK(jg.count[JUDGE_POOR] == 1 && s.last_poor > 6700.0,
              "s3 pre: scratch LN missed (POOR=1, last_poor=%.0f)",
              s.last_poor);
        t = rsim_rewind(&s, &f, &ei, 1);
        CHECK(t == 2 && jg.count[JUDGE_POOR] == 0 && s.last_poor < 0.0,
              "s3: rewind restores counts and last_poor (last_poor=%.0f)",
              s.last_poor);
        rewind_free(&rw);
        judge_free(&jg);
        free(f.ev);
    }

    free(se.ev);
    bms_free(c);
}

static void run_min7k(const char *path)
{
    char err[256];
    BmsChart *c = bms_load(path, err, sizeof err);
    CHECK(c != NULL, "load %s (%s)", path, c ? "ok" : err);
    if (!c) return;
    printf("-- rewind round-trip on %s (notes=%d measures=%d) --\n",
           path, c->note_count, c->measure_count);

    SimEvents se;
    sim_build(c, &se);
    Judge jg;
    Rewind rw;
    Player pl;
    RSim s;
    int ei = 0;
    rsim_init(&s, &jg, &rw, &pl, c);
    /* 小節1の途中（4500ms）まで進めてから 1 小節戻る */
    rsim_advance(&s, &se, &ei, 4500.0);
    int cur_before = rw.cur_measure;
    int t = rsim_rewind(&s, &se, &ei, 1);
    CHECK(t == cur_before - 1 && t >= 0,
          "min7k: rewind 1 from measure %d -> %d", cur_before, t);
    CHECK(t >= 0 && state_matches_snapshot(&jg, &rw.points[t].judge),
          "min7k: judge state == snapshot (judged=%d combo=%d)",
          jg.judged, jg.combo);
    rsim_advance(&s, &se, &ei, c->duration_ms + 1000.0);
    check_perfect_final(&jg, c, "min7k");
    rewind_free(&rw);
    judge_free(&jg);
    free(se.ev);
    bms_free(c);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <test.bms> <min7k.bms>\n", argv[0]);
        return 2;
    }
    sound_init_manual();
    run_test_bms(argv[1]);
    run_min7k(argv[2]);
    sound_shutdown();
    printf("rewind_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
