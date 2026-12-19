/*
 * judge.c - 判定エンジン実装。方針と仕様は judge.h 参照。
 */

#include "judge.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/* 調整定数（判定・ゲージの数値はすべてここに集約する）                 */
/* ------------------------------------------------------------------ */

/* 判定窓（ms、±）。LR2 の RANK 2 相当を目安にした固定値。
 * #RANK 補正は初期版では入れない（将来入れるならここを係数化する）。 */
#define JUDGE_WIN_PGREAT_MS 18.0
#define JUDGE_WIN_GREAT_MS  40.0
#define JUDGE_WIN_GOOD_MS   100.0
#define JUDGE_WIN_BAD_MS    200.0

/* LN 終端よりこの時間だけ手前で離した場合は成功として扱う（離しの甘さ） */
#define JUDGE_LN_GRACE_MS   150.0

/* ゲージ（GROOVE ゲージ、LR2 の感覚を目安にした固定値）:
 *   PGREAT/GREAT = TOTAL 配分の満額、GOOD = 半額を加算。
 *   BAD/POOR は固定 % を減算する。空 POOR は POOR より軽い「微減」。 */
#define GAUGE_BAD_LOSS         2.0
#define GAUGE_POOR_LOSS        4.0
#define GAUGE_EMPTY_POOR_LOSS  2.0
#define GAUGE_DEFAULT_TOTAL    160.0  /* #TOTAL が無い/0 の譜面での既定値 */
#define GAUGE_CLEAR_LINE       80.0   /* この % 以上で CLEAR */

/* ------------------------------------------------------------------ */

static int judge_kind_for_diff(double diff_ms)
{
    double a = fabs(diff_ms);
    if (a <= JUDGE_WIN_PGREAT_MS) return JUDGE_PGREAT;
    if (a <= JUDGE_WIN_GREAT_MS)  return JUDGE_GREAT;
    if (a <= JUDGE_WIN_GOOD_MS)   return JUDGE_GOOD;
    if (a <= JUDGE_WIN_BAD_MS)    return JUDGE_BAD;
    return -1;
}

/* 判定1件を集計へ反映し、描画用 last_* とコールバックを更新する */
static void apply_result(Judge *j, int lane, int kind, int dir, double diff_ms,
                         double pos_ms)
{
    j->count[kind]++;

    if (kind == JUDGE_PGREAT || kind == JUDGE_GREAT || kind == JUDGE_GOOD) {
        j->combo++;
        if (j->combo > j->max_combo) j->max_combo = j->combo;
    } else {
        j->combo = 0;
    }

    /* 20万点満点スコア（IIDX マネースコア方式、ボーナス類は Lincle 以降の
     * 本家に倣い無し）: 基礎点プール15万（PGREAT 1.5B / GREAT 1.0B /
     * GOOD 0.2B、B = 100000/ノート数）＋コンボボーナスプール5万
     * （min(コンボ-1, 10) * V、V = 50000/(10*ノート数-55)）。
     * オール PGREAT のフルコンボでちょうど 200,000 点になる */
    if (kind == JUDGE_PGREAT || kind == JUDGE_GREAT || kind == JUDGE_GOOD) {
        double base = kind == JUDGE_PGREAT ? 1.5
                    : kind == JUDGE_GREAT  ? 1.0 : 0.2;
        int cb = j->combo - 1;
        if (cb > 10) cb = 10;
        j->money += base * j->money_b + (double)cb * j->money_v;
    }

    switch (kind) {
    case JUDGE_PGREAT:
    case JUDGE_GREAT: j->gauge += j->gauge_gain;        break;
    case JUDGE_GOOD:  j->gauge += j->gauge_gain * 0.5;  break;
    case JUDGE_BAD:   j->gauge -= GAUGE_BAD_LOSS;       break;
    case JUDGE_POOR:  j->gauge -= GAUGE_POOR_LOSS;      break;
    case JUDGE_EMPTY_POOR: j->gauge -= GAUGE_EMPTY_POOR_LOSS; break;
    default: break;
    }
    if (j->gauge > 100.0) j->gauge = 100.0;
    if (j->gauge < 0.0)   j->gauge = 0.0;

    j->last_kind = kind;
    j->last_dir = dir;
    j->last_lane = lane;
    j->last_pos_ms = pos_ms;
    if (j->on_judge) j->on_judge(j->ud, lane, kind, dir, diff_ms);
}

/* ノート1個の判定を確定させる（state 更新＋カーソル前進＋集計） */
static void finalize_note(Judge *j, int lane, int note_idx, int kind,
                          double diff_ms, double pos_ms)
{
    int dir = diff_ms < 0.0 ? JUDGE_DIR_FAST
            : diff_ms > 0.0 ? JUDGE_DIR_SLOW : JUDGE_DIR_JUST;
    j->state[note_idx] = JUDGE_NOTE_DONE;
    j->lane_cursor[lane]++;
    j->judged++;
    apply_result(j, lane, kind, dir, diff_ms, pos_ms);
}

void judge_init(Judge *j, const BmsChart *chart)
{
    memset(j, 0, sizeof(*j));
    j->chart = chart;
    j->last_kind = -1;

    int n = chart->note_count;
    j->state        = calloc((size_t)(n > 0 ? n : 1), sizeof(unsigned char));
    j->ghost_fired  = calloc((size_t)(chart->ghost_count > 0 ?
                                      chart->ghost_count : 1),
                             sizeof(unsigned char));
    j->ln_head_kind = calloc((size_t)(n > 0 ? n : 1), sizeof(int));
    j->ln_head_diff = calloc((size_t)(n > 0 ? n : 1), sizeof(double));

    /* レーン別ノート列（譜面は時刻昇順なので抽出するだけでレーン内も昇順） */
    for (int i = 0; i < n; i++) j->lane_count[chart->notes[i].lane]++;
    for (int l = 0; l < BMS_LANE_COUNT_MAX; l++)
        j->lane_notes[l] = malloc(sizeof(int) *
                                  (size_t)(j->lane_count[l] > 0 ? j->lane_count[l] : 1));
    int fill[BMS_LANE_COUNT_MAX] = { 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < n; i++) {
        int l = chart->notes[i].lane;
        j->lane_notes[l][fill[l]++] = i;
    }

    double total = chart->total > 0.0 ? chart->total : GAUGE_DEFAULT_TOTAL;
    j->gauge_gain = n > 0 ? total / (double)n : 0.0;
    j->gauge = 0.0;
    j->money_b = n > 0 ? 100000.0 / (double)n : 0.0;
    /* コンボボーナスの分母は「フルコンボ時の cb 合計」。
     * n >= 10 では 10n-55 と一致し従来どおり。n < 10 でも
     * オール PGREAT フルコンボでちょうど 200,000 点になる
     * （以前は n=6 でボーナスが過剰加点され 300,000 点級に
     * なっていた）。n=1 は cb が常に 0 なので基礎点側へ寄せる */
    {
        double cb_sum = 0.0;
        for (int i = 1; i <= n; i++) {
            int cb = i - 1;
            if (cb > 10) cb = 10;
            cb_sum += (double)cb;
        }
        j->money_v = cb_sum > 0.0 ? 50000.0 / cb_sum : 0.0;
        if (n == 1) j->money_b = 200000.0 / 1.5;
    }
}

void judge_reindex(Judge *j)
{
    const BmsChart *chart = j->chart;
    int n = chart->note_count;
    for (int l = 0; l < BMS_LANE_COUNT_MAX; l++) {
        free(j->lane_notes[l]);
        j->lane_notes[l] = NULL;
        j->lane_count[l] = 0;
        j->lane_cursor[l] = 0;
    }
    for (int i = 0; i < n; i++) j->lane_count[chart->notes[i].lane]++;
    int fill[BMS_LANE_COUNT_MAX] = { 0 };
    for (int l = 0; l < BMS_LANE_COUNT_MAX; l++) {
        j->lane_notes[l] = malloc(sizeof(int) *
            (size_t)(j->lane_count[l] > 0 ? j->lane_count[l] : 1));
        if (!j->lane_notes[l]) { j->lane_count[l] = 0; continue; }
    }
    for (int i = 0; i < n; i++) {
        int l = chart->notes[i].lane;
        if (j->lane_notes[l]) j->lane_notes[l][fill[l]++] = i;
    }
    /* カーソルは「そのレーンで最初に未確定（DONE でない）ノート」の
     * 位置。確定はレーン内で時系列順なので、これで整合する。
     * LN_ACTIVE のノートは未確定としてカーソルが指す */
    for (int l = 0; l < BMS_LANE_COUNT_MAX; l++) {
        int cur = j->lane_count[l];
        for (int k = 0; k < j->lane_count[l]; k++) {
            if (j->state[j->lane_notes[l][k]] != JUDGE_NOTE_DONE) {
                cur = k;
                break;
            }
        }
        j->lane_cursor[l] = cur;
    }
}

void judge_free(Judge *j)
{
    free(j->state);
    free(j->ghost_fired);
    free(j->ln_head_kind);
    free(j->ln_head_diff);
    for (int l = 0; l < BMS_LANE_COUNT_MAX; l++) free(j->lane_notes[l]);
    memset(j, 0, sizeof(*j));
}

/* レーンの現在の対象ノート index（無ければ -1） */
static int current_note(const Judge *j, int lane)
{
    if (j->lane_cursor[lane] >= j->lane_count[lane]) return -1;
    return j->lane_notes[lane][j->lane_cursor[lane]];
}

/* ラウンドDS: 描画側用（LN 発光はレーン先頭だけ見れば足りる） */
int judge_current_note(const Judge *j, int lane)
{
    if (!j || lane < 0 || lane >= BMS_LANE_COUNT_MAX) return -1;
    return current_note(j, lane);
}

void judge_press(Judge *j, int lane, double pos_ms, JudgeEvent *ev)
{
    ev->kind = -1;
    ev->counted = 0;
    ev->dir = JUDGE_DIR_JUST;
    ev->diff_ms = 0.0;
    ev->wav = -1;
    ev->wav_offset_ms = 0.0;
    ev->wav_cont = 0;
    ev->wav_end_ms = 0.0;
    ev->add_count = 0;

    /* 全ノートの判定が確定した後の押下は完全な無反応にする。
     * 判定表示・カウント・コンボ・ゲージだけでなく、キー音と
     * ゴーストも鳴らさない。レーン点灯は呼び出し側の視覚反応
     * として残る。リワインドで judged が巻き戻れば通常どおり
     * 反応する。最後のノートが LN 保持中なら judged はまだ
     * note_count に達していないため、従来どおり処理される */
    if (j->chart->note_count > 0 &&
        j->judged >= j->chart->note_count) return;

    /* ラウンドCU: 不可視オブジェクト（ゴースト）の発音。その
     * レーンの押下位置から BAD 窓内にある未発火ゴーストのうち、
     * 最も近いもの（同時刻に重なったものはまとめて）を鳴らす。
     * 押さなければ一切鳴らない。リワインド時は judge が作り
     * 直されるため発火済みもリセットされる */
    if (j->ghost_fired) {
        const BmsChart *c = j->chart;
        double best = 0.0;
        int found = 0;
        for (int i = 0; i < c->ghost_count; i++) {
            if (j->ghost_fired[i] || c->ghosts[i].lane != lane) continue;
            double d = pos_ms - c->ghosts[i].time_ms;
            if (d < 0.0) d = -d;
            if (d > JUDGE_WIN_BAD_MS) continue;
            if (!found || d < best) { best = d; found = 1; }
        }
        if (found) {
            for (int i = 0; i < c->ghost_count &&
                            ev->add_count < 4; i++) {
                if (j->ghost_fired[i] || c->ghosts[i].lane != lane)
                    continue;
                double d = pos_ms - c->ghosts[i].time_ms;
                if (d < 0.0) d = -d;
                if (d == best) {
                    j->ghost_fired[i] = 1;
                    ev->add_wav[ev->add_count++] = c->ghosts[i].wav;
                }
            }
        }
    }

    /* リードイン中（pos_ms < 0）でも、BAD 窓内にノートがあれば通常に判定する。
     * 窓内にノートが無い押下は空 POOR になる（曲開始直前の空打ちも同様）。 */
    int idx = current_note(j, lane);
    if (idx >= 0) {
        const BmsNote *n = &j->chart->notes[idx];
        if (j->state[idx] == JUDGE_NOTE_LN_ACTIVE) {
            /* LN を押さえ直しても何もしない（キー音も鳴らさない） */
            return;
        }
        /* キー音はタイミングに関わらず「次ノートの音」を鳴らす（LR2 と同じ） */
        ev->wav = n->wav;
        ev->wav_offset_ms = n->wav_offset_ms;
        ev->wav_cont = n->cont;
        ev->wav_end_ms = n->wav_end_ms;

        double diff = pos_ms - n->time_ms;
        int kind = judge_kind_for_diff(diff);
        ev->diff_ms = diff;
        if (kind >= 0) {
            ev->kind = kind;
            ev->dir = diff < 0.0 ? JUDGE_DIR_FAST
                    : diff > 0.0 ? JUDGE_DIR_SLOW : JUDGE_DIR_JUST;
            if (n->is_ln) {
                /* LN 開始: 集計は終端で確定する。ここでは表示だけ先行させる */
                j->state[idx] = JUDGE_NOTE_LN_ACTIVE;
                j->ln_head_kind[idx] = kind;
                j->ln_head_diff[idx] = diff;
                j->last_kind = kind;
                j->last_dir = ev->dir;
                j->last_lane = lane;
                j->last_pos_ms = pos_ms;
            } else {
                finalize_note(j, lane, idx, kind, diff, pos_ms);
                ev->counted = 1;
            }
            return;
        }
        /* BAD 窓の外側だった → 空 POOR に落とす */
    }

    /* 窓内に当たるノートが無い押下 = 空 POOR（キー音は上で設定済み） */
    ev->kind = JUDGE_EMPTY_POOR;
    ev->counted = 1;
    apply_result(j, lane, JUDGE_EMPTY_POOR, JUDGE_DIR_JUST, 0.0, pos_ms);
}

void judge_release(Judge *j, int lane, double pos_ms)
{
    int idx = current_note(j, lane);
    if (idx < 0) return;
    if (j->state[idx] != JUDGE_NOTE_LN_ACTIVE) return;

    const BmsNote *n = &j->chart->notes[idx];
    double remaining = n->end_ms - pos_ms;
    if (remaining <= JUDGE_LN_GRACE_MS) {
        /* 終端間際の離しは成功扱い（頭の判定で確定） */
        finalize_note(j, lane, idx, j->ln_head_kind[idx], j->ln_head_diff[idx], pos_ms);
    } else {
        /* 途中で離した = LN 失敗（POOR 扱い）。押し直しても復活しない */
        finalize_note(j, lane, idx, JUDGE_POOR, 0.0, pos_ms);
    }
}

void judge_update(Judge *j, double pos_ms)
{
    for (int lane = 0; lane < BMS_LANE_COUNT_MAX; lane++) {
        for (;;) {
            int idx = current_note(j, lane);
            if (idx < 0) break;
            const BmsNote *n = &j->chart->notes[idx];
            if (j->state[idx] == JUDGE_NOTE_LN_ACTIVE) {
                if (pos_ms >= n->end_ms) {
                    /* 押し続けて終端到達 = 成功（頭の判定で確定） */
                    finalize_note(j, lane, idx, j->ln_head_kind[idx],
                                  j->ln_head_diff[idx], pos_ms);
                    continue;
                }
                break;
            }
            if (pos_ms - n->time_ms > JUDGE_WIN_BAD_MS) {
                /* 見逃し: 通常ノートも LN も全体で POOR 1回分 */
                finalize_note(j, lane, idx, JUDGE_POOR, 0.0, pos_ms);
                continue;
            }
            break;
        }
    }
}

int judge_note_state(const Judge *j, int note_index)
{
    return j->state[note_index];
}

int judge_ex_score(const Judge *j)
{
    return j->count[JUDGE_PGREAT] * 2 + j->count[JUDGE_GREAT];
}

int judge_score(const Judge *j)
{
    double m = j->money;
    if (m > 200000.0) m = 200000.0;
    if (m < 0.0) m = 0.0;
    /* 四捨五入で返す: 浮動小数の蓄積誤差でオール PGREAT が
     * 199,999 に落ちるのを防ぐ（本家 IIDX の「1点足りない」癖は採らない） */
    return (int)(m + 0.5);
}

int judge_cleared(const Judge *j)
{
    return j->gauge >= GAUGE_CLEAR_LINE;
}

int judge_all_done(const Judge *j)
{
    return j->judged >= j->chart->note_count;
}

/* ------------------------------------------------------------------ */
/* スナップショット（Phase 4 リワインド用）。仕様は judge.h 参照。     */
/* LN の頭判定は「LN ノート分だけ、ノート順」で詰める。詰める側と     */
/* 戻す側が同じ走査順を使うので、対応付けは自明に一致する。           */
/* ------------------------------------------------------------------ */

static int count_ln_notes(const Judge *j)
{
    int n = 0;
    for (int i = 0; i < j->chart->note_count; i++)
        if (j->chart->notes[i].is_ln) n++;
    return n;
}

void judge_snapshot(const Judge *j, JudgeSnapshot *snap)
{
    int n = j->chart->note_count;
    int ln = count_ln_notes(j);
    memset(snap, 0, sizeof(*snap));
    snap->note_count = n;
    snap->ln_count = ln;
    snap->ghost_count = j->chart->ghost_count;
    snap->state = malloc(sizeof(unsigned char) * (size_t)(n > 0 ? n : 1));
    snap->ghost_fired = malloc(sizeof(unsigned char) *
        (size_t)(snap->ghost_count > 0 ? snap->ghost_count : 1));
    if (snap->ghost_fired && snap->ghost_count > 0 && j->ghost_fired)
        memcpy(snap->ghost_fired, j->ghost_fired,
               sizeof(unsigned char) * (size_t)snap->ghost_count);
    snap->ln_head_kind = malloc(sizeof(int) * (size_t)(ln > 0 ? ln : 1));
    snap->ln_head_diff = malloc(sizeof(double) * (size_t)(ln > 0 ? ln : 1));
    if (snap->state && n > 0)
        memcpy(snap->state, j->state, sizeof(unsigned char) * (size_t)n);
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!j->chart->notes[i].is_ln) continue;
        if (snap->ln_head_kind) snap->ln_head_kind[k] = j->ln_head_kind[i];
        if (snap->ln_head_diff) snap->ln_head_diff[k] = j->ln_head_diff[i];
        k++;
    }
    memcpy(snap->lane_cursor, j->lane_cursor, sizeof(snap->lane_cursor));
    memcpy(snap->count, j->count, sizeof(snap->count));
    snap->combo = j->combo;
    snap->max_combo = j->max_combo;
    snap->judged = j->judged;
    snap->gauge = j->gauge;
    snap->money = j->money;
    snap->last_kind = j->last_kind;
    snap->last_dir = j->last_dir;
    snap->last_lane = j->last_lane;
    snap->last_pos_ms = j->last_pos_ms;
}

int judge_restore(Judge *j, const JudgeSnapshot *snap, double restore_pos_ms)
{
    if (!snap || snap->note_count != j->chart->note_count) return -1;
    int n = j->chart->note_count;
    if (snap->state && n > 0)
        memcpy(j->state, snap->state, sizeof(unsigned char) * (size_t)n);
    /* ゴースト発火状態も巻き戻す（戻さないと巻き戻し後に
     * ゴーストのキー音が二度と鳴らなくなる） */
    if (j->ghost_fired && j->chart->ghost_count > 0) {
        if (snap->ghost_fired &&
            snap->ghost_count == j->chart->ghost_count)
            memcpy(j->ghost_fired, snap->ghost_fired,
                   sizeof(unsigned char) * (size_t)snap->ghost_count);
        else
            memset(j->ghost_fired, 0,
                   sizeof(unsigned char) * (size_t)j->chart->ghost_count);
    }
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!j->chart->notes[i].is_ln) {
            j->ln_head_kind[i] = 0;   /* LN 以外の欄は使わないが決定的にする */
            j->ln_head_diff[i] = 0.0;
            continue;
        }
        j->ln_head_kind[i] = snap->ln_head_kind ? snap->ln_head_kind[k] : 0;
        j->ln_head_diff[i] = snap->ln_head_diff ? snap->ln_head_diff[k] : 0.0;
        k++;
    }
    memcpy(j->lane_cursor, snap->lane_cursor, sizeof(j->lane_cursor));
    memcpy(j->count, snap->count, sizeof(j->count));
    j->combo = snap->combo;
    j->max_combo = snap->max_combo;
    j->judged = snap->judged;
    j->gauge = snap->gauge;
    j->money = snap->money;
    j->last_kind = snap->last_kind;
    j->last_dir = snap->last_dir;
    j->last_lane = snap->last_lane;
    j->last_pos_ms = snap->last_pos_ms;

    /* 復元位置を跨いで継続中だった LN は失敗（POOR 1回分）として確定
     * させる。保持は巻き戻しを跨いで引き継がない（押し直しが必要）。
     * LN_ACTIVE なノートは各レーンのカーソル先頭にしか存在しない。 */
    int failed = 0;
    for (int lane = 0; lane < BMS_LANE_COUNT_MAX; lane++) {
        int idx = current_note(j, lane);
        if (idx >= 0 && j->state[idx] == JUDGE_NOTE_LN_ACTIVE) {
            finalize_note(j, lane, idx, JUDGE_POOR, 0.0, restore_pos_ms);
            failed++;
        }
    }
    return failed;
}

void judge_snapshot_free(JudgeSnapshot *snap)
{
    free(snap->state);
    free(snap->ghost_fired);
    free(snap->ln_head_kind);
    free(snap->ln_head_diff);
    memset(snap, 0, sizeof(*snap));
}
