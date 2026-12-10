/*
 * rewind.h - リワインド（Phase 4、設計メモ §8）
 *
 * 仕組み（小節頭スナップショット方式）:
 *   演奏中、小節頭を通過するたびに rewind_update() がその時点の判定状態
 *   （JudgeSnapshot）と BGA 用の last_poor_ms を小節番号に紐付けて保存
 *   する。L2/R2 が押されたら rewind_back() が対象小節のスナップショット
 *   へ復元する:
 *     1. 鳴っている音を全て止める（mixer_stop_all）
 *     2. 判定状態を復元する（judge_restore。小節頭を跨ぐ LN は POOR 確定）
 *     3. 再生位置を小節頭へシークする（player_seek。BGM/ノートはその
 *        位置から再発火する）
 *   BGA は復元先の譜面位置と復元した last_poor_ms から bga_state_at()
 *   で再計算されるので、ここでは保持しない。
 *
 * 小節の数え方と対象の決め方:
 *   cur_measure は「現在いる小節」（通過済みの最後の小節頭の番号）。
 *   rewind_back(back) の対象は cur_measure - back（L2: back=1 で前の
 *   小節の頭、R2: back=4）。0 未満にはならず曲頭にクランプする。
 *   復元後は cur_measure = 対象小節になるため、連打すれば続けて
 *   1小節ずつ（4小節ずつ）戻れる。
 *
 * スナップショットの寿命:
 *   復元した小節より後のスナップショットは破棄する。再演奏で小節頭を
 *   通過するときに取り直される。対象小節自身のスナップショットは残す
 *   （復元直後の状態はそのスナップショットと一致するため、再取得して
 *   も同じ内容になる）。
 *
 * メモリ見積もり:
 *   1小節あたり JudgeSnapshot（state 1B/ノート + LN頭判定 12B/LN +
 *   約120B）+ 数十B。3000ノート/120小節の譜面で約0.8MB、大型譜面
 *   （6000ノート/200小節）でも約2.7MB。Miyoo の 128MB でも問題ない。
 *
 * 注意:
 *   - スナップショットは「呼び出し側が小節頭を通過したと判断した
 *     フレームの判定状態」で、フレーム粒度の近似である（実機は約16ms、
 *     検証用シミュレーションは10ms刻みで小節頭ちょうどに一致する）。
 *   - 判定オフセット（--offset）はリワインドの時刻計算には織り込ま
 *     ない。スナップショットは判定時刻（jpos）が小節頭を通過した時点
 *     で取得し、シーク先は譜面上の小節頭ちょうどにする割り切り。
 *   - リワインドを使った演奏は練習扱いとし、used フラグをリザルトの
 *     「REWIND USED」表示に使う（設計メモ §8）。
 */

#ifndef REWIND_H
#define REWIND_H

#include <stdint.h>
#include "bms.h"
#include "judge.h"
#include "player.h"

typedef struct {
    JudgeSnapshot judge;       /* その小節頭時点の判定状態 */
    double        last_poor_ms;/* その時点で最後に POOR が確定した譜面位置。
                                  無ければ負値 */
    int           taken;       /* 取得済みか */
} RewindPoint;

typedef struct {
    const BmsChart *chart;
    RewindPoint *points;       /* [measure_count] 小節番号で引く */
    int          point_count;  /* 確保した要素数（= measure_count、最低1） */
    int          cur_measure;  /* 現在いる小節（通過済みの最後の小節頭） */
    int          used;         /* リワインドを使ったか（REWIND USED） */
} Rewind;

/* 小節0（曲頭）のスナップショットを、初期化直後の判定状態で即時に
 * 取得する。以後の小節は rewind_update() が通過時に取得する。 */
void rewind_init(Rewind *rw, const BmsChart *chart, Judge *jg);
void rewind_free(Rewind *rw);

/* 毎フレーム、判定更新の後に呼ぶ。pos_ms（判定時刻）が未取得の小節頭を
 * 通過していたら、その時点の状態でスナップショットを取得し、
 * cur_measure を進める。last_poor_ms は呼び出し側が追跡している
 * 「最後に POOR が確定した譜面位置」（無ければ負値）。 */
void rewind_update(Rewind *rw, Judge *jg, double pos_ms, double last_poor_ms);

/* back 小節分リワインドする（L2=1 / R2=4）。成功したら対象の小節番号、
 * 失敗（スナップショットが無い等）なら -1 を返す。
 * 成功時: 音を全停止し、判定状態を復元し（跨ぎ LN は POOR 確定）、
 * プレイヤーを小節頭へシークする。out_last_poor_ms には復元後の
 * last_poor_ms を書く（跨ぎ LN の POOR が確定した場合は、その POOR が
 * 小節頭で確定したものとして小節頭の時刻を入れる）。 */
int rewind_back(Rewind *rw, Judge *jg, Player *pl, int back,
                uint64_t clock_frames, double *out_last_poor_ms);

#endif /* REWIND_H */
