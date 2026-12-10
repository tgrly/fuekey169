/*
 * rewind.c - リワインド実装。仕組みと仕様は rewind.h 参照。
 */

#include "rewind.h"

#include <stdlib.h>
#include <string.h>

#include "sound.h"   /* mixer_stop_all */

static void capture_point(Rewind *rw, int measure, Judge *jg,
                          double last_poor_ms)
{
    RewindPoint *p = &rw->points[measure];
    judge_snapshot_free(&p->judge);   /* 再取得時は古い分を解放する */
    judge_snapshot(jg, &p->judge);
    p->last_poor_ms = last_poor_ms;
    p->taken = 1;
}

void rewind_init(Rewind *rw, const BmsChart *chart, Judge *jg)
{
    memset(rw, 0, sizeof(*rw));
    rw->chart = chart;
    rw->point_count = chart->measure_count > 0 ? chart->measure_count : 1;
    rw->points = calloc((size_t)rw->point_count, sizeof(RewindPoint));
    rw->cur_measure = 0;
    rw->used = 0;
    /* 小節0は曲頭（measure_start_ms[0] = 0）で、判定の初期状態がそのまま
     * スナップショットになる。リードイン中（pos < 0）にリワインドされ
     * ても復元できるよう、ここで先に取得しておく */
    if (rw->points && chart->measure_count > 0)
        capture_point(rw, 0, jg, -1.0);
}

void rewind_free(Rewind *rw)
{
    if (rw->points) {
        for (int m = 0; m < rw->point_count; m++)
            judge_snapshot_free(&rw->points[m].judge);
        free(rw->points);
    }
    memset(rw, 0, sizeof(*rw));
}

void rewind_update(Rewind *rw, Judge *jg, double pos_ms, double last_poor_ms)
{
    if (!rw->points) return;
    const BmsChart *c = rw->chart;
    int cur = -1;
    int n = rw->point_count < c->measure_count ? rw->point_count
                                               : c->measure_count;
    for (int m = 0; m < n; m++) {
        if (c->measure_start_ms[m] <= pos_ms) {
            if (!rw->points[m].taken)
                capture_point(rw, m, jg, last_poor_ms);
            cur = m;
        }
    }
    if (cur >= 0) rw->cur_measure = cur;
}

int rewind_back(Rewind *rw, Judge *jg, Player *pl, int back,
                uint64_t clock_frames, double *out_last_poor_ms)
{
    if (!rw->points || back < 1) return -1;
    int target = rw->cur_measure - back;
    if (target < 0) target = 0;                 /* 曲頭より前には戻らない */
    if (target >= rw->point_count) return -1;
    RewindPoint *p = &rw->points[target];
    if (!p->taken) return -1;
    if (p->judge.note_count != jg->chart->note_count) return -1;
    double head = rw->chart->measure_start_ms[target];

    /* 1. 鳴っている音を全て止める */
    mixer_stop_all();
    /* 2. 判定状態を復元する（小節頭を跨ぐ LN はここで POOR 確定） */
    int ln_failed = judge_restore(jg, &p->judge, head);
    if (ln_failed < 0) return -1;
    /* 3. 再生位置を小節頭へ戻す（ノート/BGM はここから再発火する） */
    player_seek(pl, clock_frames, head);

    if (out_last_poor_ms) {
        /* 跨ぎ LN の POOR が確定した場合は、その時刻を last_poor とする
         * （ミスレイヤーが復元直後に短く出るのは、失敗の確定として正しい） */
        *out_last_poor_ms = ln_failed > 0 ? head : p->last_poor_ms;
    }

    /* 対象より後のスナップショットは破棄する（再演奏で取り直す）。
     * 対象自身は残す: 復元直後の状態はそのスナップショットと一致する */
    for (int m = target + 1; m < rw->point_count; m++) {
        if (rw->points[m].taken) {
            judge_snapshot_free(&rw->points[m].judge);
            rw->points[m].taken = 0;
        }
    }
    rw->cur_measure = target;
    rw->used = 1;
    return target;
}
