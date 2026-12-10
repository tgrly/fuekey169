/*
 * player.h - オートプレイ再生エンジン（Phase 1）
 *
 * マスタークロックは sound の再生フレーム数。player_update() を毎フレーム
 * 呼び、譜面位置（ms）に到達したノート/BGM を発音させる。
 * on_note / on_bgm フックで発火を観測できる（検証用）。
 *
 * ロングノートは開始時にキー音を1回鳴らすだけの簡易扱い（Phase 1）。
 * 判定は Phase 2 でこの上に載せる。
 */

#ifndef PLAYER_H
#define PLAYER_H

#include <stdint.h>
#include "bms.h"
#include "sound.h"

typedef struct Player {
    const BmsChart  *chart;
    const SoundBank *bank;
    double lead_in_ms;          /* 開始前の余白（ノートが見えてから始まる分） */
    uint64_t start_frame;       /* 譜面位置 = -lead_in_ms に対応するクロック */
    int next_note;
    int next_bgm;
    long fired_notes;
    long fired_bgm;
    int autoplay_notes;         /* 1: ノートを自動発音（Phase 1 オートプレイ）。
                                   0: ノートは鳴らさず読み飛ばすだけ（Phase 2 の
                                   プレイモード。発音は入力＋判定側の責務） */
    int finished;               /* 曲終了（最終小節＋1小節を通過。
                                   BGM が鳴り続けていても終了する） */
    double flash_until[BMS_LANE_COUNT_MAX];  /* レーン発光の終了位置(ms) */
    void (*on_note)(void *ud, const BmsNote *note, double fired_pos_ms);
    void (*on_bgm)(void *ud, const BmsBgmEvent *ev, double fired_pos_ms);
    void *ud;
} Player;

void   player_init(Player *pl, const BmsChart *chart, const SoundBank *bank);
void   player_start(Player *pl, uint64_t clock_frames);
double player_pos_ms(const Player *pl, uint64_t clock_frames);
void   player_update(Player *pl, uint64_t clock_frames);
/* 指定した譜面位置へシークする（Phase 4 リワインド用）。
 * 現在のクロック（clock_frames）が pos_ms に対応するよう start_frame を
 * 付け替え、ノート/BGM のカーソルを「pos_ms 以降の最初のイベント」へ
 * 進める。pos_ms ちょうどのイベントは次の player_update で発火する。
 * 発火カウンタはリセットし、finished も解除する。鳴っている音の停止は
 * 呼び出し側が mixer_stop_all() で行うこと。 */
void   player_seek(Player *pl, uint64_t clock_frames, double pos_ms);

#endif /* PLAYER_H */
