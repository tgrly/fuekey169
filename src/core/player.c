/*
 * player.c - オートプレイ再生エンジン実装。方針は player.h 参照。
 */

#include "player.h"
#include <string.h>

/* （旧 END_TAIL_MS の固定余白はラウンドCQ で「最終小節＋1小節」へ
 * 置き換えた。player_update の終了条件を参照） */
#define FLASH_MS 90.0

void player_init(Player *pl, const BmsChart *chart, const SoundBank *bank)
{
    memset(pl, 0, sizeof(*pl));
    pl->chart = chart;
    pl->bank = bank;
    pl->lead_in_ms = 1000.0;
    pl->autoplay_notes = 1;
    for (int i = 0; i < BMS_LANE_COUNT_MAX; i++) pl->flash_until[i] = -1.0;
}

void player_start(Player *pl, uint64_t clock_frames)
{
    pl->start_frame = clock_frames;
    pl->next_note = 0;
    pl->next_bgm = 0;
    pl->fired_notes = 0;
    pl->fired_bgm = 0;
    pl->finished = 0;
}

void player_seek(Player *pl, uint64_t clock_frames, double pos_ms)
{
    const BmsChart *c = pl->chart;
    /* player_pos_ms(clock_frames) が pos_ms になるよう start_frame を解く:
     * (clock - start) * 1000 / RATE - lead_in = pos_ms */
    int64_t frames = (int64_t)((pos_ms + pl->lead_in_ms) * SOUND_RATE / 1000.0 + 0.5);
    pl->start_frame = (uint64_t)((int64_t)clock_frames - frames);
    /* カーソルは「pos_ms 以降の最初のイベント」へ（ちょうどのイベントは
     * 次の update で発火させる。それより前は再発火させない） */
    pl->next_note = 0;
    while (pl->next_note < c->note_count && c->notes[pl->next_note].time_ms < pos_ms)
        pl->next_note++;
    pl->next_bgm = 0;
    while (pl->next_bgm < c->bgm_count && c->bgm[pl->next_bgm].time_ms < pos_ms)
        pl->next_bgm++;
    pl->fired_notes = 0;
    pl->fired_bgm = 0;
    pl->finished = 0;
    for (int i = 0; i < BMS_LANE_COUNT_MAX; i++) pl->flash_until[i] = -1.0;
}

double player_pos_ms(const Player *pl, uint64_t clock_frames)
{
    double elapsed = (double)((int64_t)clock_frames - (int64_t)pl->start_frame)
                     * 1000.0 / SOUND_RATE;
    return elapsed - pl->lead_in_ms;
}

void player_update(Player *pl, uint64_t clock_frames)
{
    if (pl->finished) return;
    const BmsChart *c = pl->chart;
    double pos = player_pos_ms(pl, clock_frames);
    float gain = (float)(c->volwav > 0 ? c->volwav : 100) / 100.0f;

    while (pl->next_bgm < c->bgm_count && c->bgm[pl->next_bgm].time_ms <= pos) {
        const BmsBgmEvent *e = &c->bgm[pl->next_bgm];
        mixer_play_slice(pl->bank, e->wav, gain,
                         e->wav_offset_ms, e->cont, e->wav_end_ms);
        if (pl->on_bgm) pl->on_bgm(pl->ud, e, pos);
        pl->next_bgm++;
        pl->fired_bgm++;
    }
    while (pl->next_note < c->note_count && c->notes[pl->next_note].time_ms <= pos) {
        const BmsNote *n = &c->notes[pl->next_note];
        if (pl->autoplay_notes) {
            mixer_play_slice(pl->bank, n->wav, gain,
                             n->wav_offset_ms, n->cont, n->wav_end_ms);
            pl->flash_until[n->lane] = pos + FLASH_MS;
            if (pl->on_note) pl->on_note(pl->ud, n, pos);
            pl->fired_notes++;
        }
        pl->next_note++;
    }
    if (pl->next_note >= c->note_count && pl->next_bgm >= c->bgm_count) {
        /* ラウンドCQ: 終了位置は「最終小節の終端（duration_ms）＋
         * 1小節」。1小節の長さは最終小節自身の実時間（小節頭テーブル
         * の差分。BPM 変更・STOP も織り込み済み）で取る。
         * ラウンドCR: BGM の鳴り終わりは待たない（本人の仕様変更）。
         * フェードアウト用の長い BGM サンプルが鳴り続けていても
         * ここでリザルトへ移る。音そのものは止めない: リザルト画面は
         * バンク解放より前に表示されるため、鳴っている音はリザルト
         * 画面でもそのまま鳴り続ける（run_play_impl の終了順序） */
        double last_measure_ms = c->duration_ms;
        if (c->measure_count > 0)
            last_measure_ms =
                c->duration_ms - c->measure_start_ms[c->measure_count - 1];
        if (pos > c->duration_ms + last_measure_ms)
            pl->finished = 1;
    }
}
