/*
 * core_test.c - FUEKEY169 フェーズ1 コア検証ハーネス
 *
 * 使い方: core_test <譜面ファイル>
 *
 * やること:
 *   1. bms_load でパースし、メタ情報とレーン別ノート数を表示する
 *   2. 全ノートを時刻どおりに押す模擬入力（Miyoo版 charttest の
 *      sim_build_play / sim_run と同じ流儀: LN は終端+30ms で解放、
 *      解放は同レーン次ノートの押下時刻でキャップ）を judge に流し、
 *      全PGREAT・スコア200000・EX=ノート数*2・フルコンボを検証する
 *   3. player をオートプレイで最後まで回し、発火数が一致するか見る
 *
 * 終了コード: 0 = 全検証パス、1 = 検証失敗、2 = 使い方/ロード失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bms.h"
#include "bmson.h"
#include "judge.h"
#include "player.h"
#include "sjis.h"

typedef struct { double time; int lane; int is_release; } SimEvent;

static int sim_cmp(const void *a, const void *b)
{
    const SimEvent *x = a, *y = b;
    if (x->time != y->time) return x->time < y->time ? -1 : 1;
    return y->is_release - x->is_release;   /* 同時刻は解放が先 */
}

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <chart.bms>\n", argv[0]);
        return 2;
    }
    char err[256];
    BmsChart *c = chart_load(argv[1], err, sizeof err);
    if (!c) {
        fprintf(stderr, "load failed: %s\n", err);
        return 2;
    }

    char title_u8[BMS_TEXT_LEN * 3];
    sjis_to_utf8(c->title, title_u8, sizeof title_u8);
    printf("chart: %s\n", argv[1]);
    printf("  title(sjis->utf8): %s / artist: %s\n", title_u8, c->artist);
    printf("  key_mode=%d pms_variant=%d lane_count=%d player=%d notes=%d bgm=%d bga=%d ghosts=%d\n",
           c->key_mode, c->pms_variant, c->lane_count, c->player,
           c->note_count, c->bgm_count, c->bga_count, c->ghost_count);
    printf("  duration=%.0fms bpm=%.1f (min %.1f / max %.1f) total=%.0f lntype=%d base62=%d\n",
           c->duration_ms, c->bpm, c->bpm_min, c->bpm_max,
           c->total, c->lntype, c->base62);

    int lane_notes[BMS_LANE_COUNT_MAX] = { 0 };
    int lane_ln[BMS_LANE_COUNT_MAX] = { 0 };
    for (int i = 0; i < c->note_count; i++) {
        lane_notes[c->notes[i].lane]++;
        if (c->notes[i].is_ln) lane_ln[c->notes[i].lane]++;
    }
    int lane_ghost[BMS_LANE_COUNT_MAX] = { 0 };
    for (int i = 0; i < c->ghost_count; i++) lane_ghost[c->ghosts[i].lane]++;
    printf("  per-lane notes (ln) [ghost]:");
    for (int l = 0; l < BMS_LANE_COUNT_MAX; l++)
        printf(" L%d=%d(%d)[%d]", l, lane_notes[l], lane_ln[l], lane_ghost[l]);
    printf("\n");

    /* ---- judge: 全ノート時刻どおり押し ---- */
    SimEvent *ev = malloc(sizeof(SimEvent) * (size_t)(c->note_count * 2 + 1));
    int ec = 0;
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        ev[ec++] = (SimEvent){ n->time_ms, n->lane, 0 };
        double rel = n->is_ln ? n->end_ms + 30.0 : n->time_ms + 30.0;
        for (int k = i + 1; k < c->note_count; k++) {
            if (c->notes[k].lane == n->lane) {
                if (rel > c->notes[k].time_ms) rel = c->notes[k].time_ms;
                break;
            }
        }
        ev[ec++] = (SimEvent){ rel, n->lane, 1 };
    }
    qsort(ev, (size_t)ec, sizeof(SimEvent), sim_cmp);

    Judge jg;
    judge_init(&jg, c);
    int ei = 0;
    double end = c->duration_ms + 1000.0;
    for (double pos = 0.0; pos <= end; pos += 10.0) {
        judge_update(&jg, pos);
        while (ei < ec && ev[ei].time <= pos) {
            judge_update(&jg, ev[ei].time);
            if (ev[ei].is_release) judge_release(&jg, ev[ei].lane, ev[ei].time);
            else { JudgeEvent jev; judge_press(&jg, ev[ei].lane, ev[ei].time, &jev); }
            ei++;
        }
    }
    judge_update(&jg, end);
    printf("judge (perfect play): PGREAT=%d GREAT=%d GOOD=%d BAD=%d POOR=%d EMPTY=%d\n",
           jg.count[JUDGE_PGREAT], jg.count[JUDGE_GREAT], jg.count[JUDGE_GOOD],
           jg.count[JUDGE_BAD], jg.count[JUDGE_POOR], jg.count[JUDGE_EMPTY_POOR]);
    printf("  max_combo=%d score=%d ex=%d gauge=%.1f cleared=%d all_done=%d\n",
           jg.max_combo, judge_score(&jg), judge_ex_score(&jg),
           jg.gauge, judge_cleared(&jg), judge_all_done(&jg));
    CHECK(jg.count[JUDGE_PGREAT] == c->note_count,
          "all PGREAT (%d == %d)", jg.count[JUDGE_PGREAT], c->note_count);
    CHECK(judge_score(&jg) == 200000, "score == 200000 (%d)", judge_score(&jg));
    CHECK(judge_ex_score(&jg) == c->note_count * 2,
          "EX == notes*2 (%d == %d)", judge_ex_score(&jg), c->note_count * 2);
    CHECK(jg.max_combo == c->note_count,
          "max_combo == notes (%d == %d)", jg.max_combo, c->note_count);
    judge_free(&jg);
    free(ev);

    /* ---- player: オートプレイ発火数 ---- */
    /* 実 sound.c 取り込み後は NULL バンク不可（実 mixer_play が
     * bank->loaded を見る）。空バンク（全定義未ロード）を渡すと
     * 発火カウントだけが進み無音になる、従来スタブと同じ観測条件 */
    static SoundBank empty_bank;
    Player pl;
    player_init(&pl, c, &empty_bank);
    pl.autoplay_notes = 1;
    player_start(&pl, 0);
    uint64_t frame = 0;
    while (!pl.finished && frame < (uint64_t)((c->duration_ms + 10000.0) * 44.1)) {
        frame += 441;   /* 10ms @44.1kHz */
        player_update(&pl, frame);
    }
    printf("player: fired_notes=%ld/%d fired_bgm=%ld/%d finished=%d\n",
           pl.fired_notes, c->note_count, pl.fired_bgm, c->bgm_count, pl.finished);
    CHECK(pl.fired_notes == c->note_count, "player fired all notes");
    CHECK(pl.fired_bgm == c->bgm_count, "player fired all bgm");
    CHECK(pl.finished == 1, "player finished");

    bms_free(c);
    printf("%s: %s\n", argv[1], failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
