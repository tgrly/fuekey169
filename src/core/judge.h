/*
 * judge.h - 判定エンジン（Phase 2、設計メモ §5）
 *
 * 入力の抽象は「レーン押下 / 解放イベント＋譜面位置（ms）」に統一する。
 * 実機の SDL 入力も --test の模擬入力も、この API にイベント列を流す
 * （テスト専用の近道判定は作らない）。
 *
 *   judge_press(j, lane, pos_ms, &ev)   レーンを押した
 *   judge_release(j, lane, pos_ms)      レーンを離した
 *   judge_update(j, pos_ms)             毎フレーム呼ぶ（見逃し・LN 終端処理）
 *
 * pos_ms は「判定に使う時刻」。判定オフセットは呼び出し側で pos に加算して
 * 渡す（例: 入力遅延の補正として jpos = pos + offset_ms）。
 *
 * 判定幅は LR2 標準相当の目安値を定数に集約した（judge.c 冒頭）。
 * LR2 本来の判定幅は #RANK で変わるが、初期版では #RANK 補正を入れず
 * RANK 2 相当の固定値とする（将来、補正を入れるなら窓定数を係数化する）。
 *
 * キー音の扱いは LR2 と同じ: 押下した時点で、そのレーンの次のノートの
 * キー音を鳴らす（JudgeEvent.wav）。タイミングの良し悪しに関わらず鳴り、
 * ノートが残っていないレーンでは鳴らない。実際に鳴らすのは呼び出し側。
 *
 * ロングノートの簡易仕様（LR2 の感覚に寄せた初期版）:
 *   - 頭は通常ノートと同じ判定窓で判定する。BAD 以内で押せれば LN 開始。
 *   - 終端まで押し続けると成功。LN の判定は「頭の判定」で確定し、
 *     コンボとゲージへの反映は成功/失敗が決まった時点で行う。
 *   - 途中で離したら、その時点で失敗（POOR 扱い）。ただし終端の
 *     JUDGE_LN_GRACE_MS 手前で離した場合は成功として扱う（離しの甘さ）。
 *   - 一度離して失敗した LN は、押し直しても復活しない。
 *   - 見逃した LN は全体で POOR 1回分として数える。
 *
 * スナップショット（Phase 4 リワインド用）:
 *   judge_snapshot() で判定状態の全体を JudgeSnapshot に複製し、
 *   judge_restore() で書き戻す。復元位置を跨いで継続中だった LN
 *   （スナップショット時点で JUDGE_NOTE_LN_ACTIVE のもの）は、復元時に
 *   失敗（POOR 1回分）として確定させる。巻き戻しで「押さえ直し」を
 *   認めると保持状態との整合が取れないためで、戻り値で確定数を返す。
 *   LN の頭判定は LN ノート分だけを圧縮して保持する（後述のメモリ見積）。
 */

#ifndef JUDGE_H
#define JUDGE_H

#include "bms.h"

/* 判定種別 */
enum {
    JUDGE_PGREAT = 0,
    JUDGE_GREAT,
    JUDGE_GOOD,
    JUDGE_BAD,
    JUDGE_POOR,         /* 見逃し / LN 失敗 */
    JUDGE_EMPTY_POOR,   /* 窓内にノートの無い空打ち */
    JUDGE_KIND_COUNT
};

/* 早押し/遅押し */
enum {
    JUDGE_DIR_FAST = -1,
    JUDGE_DIR_JUST = 0,
    JUDGE_DIR_SLOW = 1
};

/* ノートの処理状態（描画用） */
enum {
    JUDGE_NOTE_PENDING = 0,   /* 未処理 */
    JUDGE_NOTE_LN_ACTIVE,     /* LN を押さえ中 */
    JUDGE_NOTE_DONE           /* 判定確定（成功/失敗とも） */
};

typedef struct {
    int    kind;       /* JUDGE_*。何も起きなければ -1 */
    int    counted;    /* 集計（コンボ/ゲージ/カウント）に反映済みか。
                          LN の頭判定は表示のみで counted=0、終端で確定する */
    int    dir;        /* JUDGE_DIR_* */
    double diff_ms;    /* 押下時刻 - ノート時刻（+ が遅押し） */
    int    wav;        /* 押下時に鳴らすべきキー音の #WAV ID。-1 = 鳴らさない */
    /* bmson スライス再生用（BmsNote からの複写。BMS では 0 / 0） */
    double wav_offset_ms;
    int    wav_cont;
    double wav_end_ms;   /* スライス終了位置（BMS では 0 = 末尾まで） */
    /* ラウンドCU: 不可視オブジェクト（ゴースト）の追加キー音。
     * この押下で発火したゴーストの #WAV ID（最大4件） */
    int    add_wav[4];
    int    add_count;
} JudgeEvent;

typedef struct Judge {
    const BmsChart *chart;

    unsigned char *state;          /* JUDGE_NOTE_* [note_count] */
    unsigned char *ghost_fired;    /* ゴースト発火済み [ghost_count] */
    int           *ln_head_kind;   /* LN 頭の判定（LN 中のみ有効） */
    double        *ln_head_diff;
    int           *lane_notes[BMS_LANE_COUNT_MAX];  /* レーン別ノート index 列 */
    int            lane_count[BMS_LANE_COUNT_MAX];
    int            lane_cursor[BMS_LANE_COUNT_MAX]; /* レーン内の未処理先頭 */

    /* 集計 */
    int    count[JUDGE_KIND_COUNT];
    int    combo;
    int    max_combo;
    int    judged;                 /* 判定が確定したノート数 */
    double gauge;                  /* 0..100 (GROOVE ゲージ) */
    double gauge_gain;             /* 1ノート満額のゲージ増加量 = TOTAL / ノート数 */
    double money;                  /* 20万点満点スコアの累計（IIDX マネースコア方式） */
    double money_b;                /* 基礎点単価 = 100000 / ノート数 */
    double money_v;                /* コンボボーナス単価 = 50000 / (10*ノート数 - 55) */

    /* 描画用: 最新の判定 */
    int    last_kind;              /* JUDGE_*。無ければ -1 */
    int    last_dir;
    int    last_lane;
    double last_pos_ms;            /* 最新判定が発生した譜面位置 */

    /* 判定が確定するたびに呼ばれる（LN 頭では呼ばれない） */
    void (*on_judge)(void *ud, int lane, int kind, int dir, double diff_ms);
    void *ud;
} Judge;

void judge_init(Judge *j, const BmsChart *chart);
/* レーン別インデックスを現在の chart->notes のレーンで作り直す
 * （演奏中のランダム切替用。判定済み state はそのまま引き継ぐ） */
void judge_reindex(Judge *j);
void judge_free(Judge *j);

void judge_press(Judge *j, int lane, double pos_ms, JudgeEvent *ev);
void judge_release(Judge *j, int lane, double pos_ms);
void judge_update(Judge *j, double pos_ms);

int judge_note_state(const Judge *j, int note_index);
int judge_current_note(const Judge *j, int lane);   /* レーン先頭のノート index（無ければ -1） */
int judge_ex_score(const Judge *j);              /* PGREAT*2 + GREAT*1 */
int judge_score(const Judge *j);                 /* 20万点満点スコア（IIDX マネースコア方式） */
int judge_cleared(const Judge *j);               /* 最終ゲージ 80% 以上で CLEAR */
int judge_all_done(const Judge *j);              /* 全ノートの判定が確定したか */

/* ------------------------------------------------------------------ */
/* スナップショット（Phase 4 リワインド用）                            */
/*                                                                      */
/* 1件あたりのメモリ: state が 1B/ノート、LN 頭判定が 12B/LN ノート、  */
/* 集計類が約120B。LN 配列は LN ノート分だけをノート順に詰めて保持    */
/* するので、全ノート分（12B/ノート）を持つより小さくなる。           */
/* 例: 3000ノート / LN 300 / 120小節 → 120 × 約6.7KB ≒ 0.8MB。        */
/* 大型譜面（6000ノート / LN 600 / 200小節）でも約2.7MB に収まる。     */
/* ------------------------------------------------------------------ */

typedef struct {
    int            note_count;   /* 整合性チェック用（譜面のノート数） */
    int            ln_count;     /* ln_head_* の要素数 */
    int            ghost_count;  /* ghost_fired の要素数 */
    unsigned char *state;        /* [note_count] JUDGE_NOTE_* の複製 */
    unsigned char *ghost_fired;  /* [ghost_count] ゴースト発火済みの複製 */
    int           *ln_head_kind; /* [ln_count] LN ノート分だけ（ノート順） */
    double        *ln_head_diff; /* [ln_count] 同上 */
    int            lane_cursor[BMS_LANE_COUNT_MAX];
    int            count[JUDGE_KIND_COUNT];
    int            combo;
    int            max_combo;
    int            judged;
    double         gauge;
    double         money;
    int            last_kind;    /* 描画用: 最新の判定 */
    int            last_dir;
    int            last_lane;
    double         last_pos_ms;
} JudgeSnapshot;

/* 判定状態の全体を snap に複製する。snap はゼロ初期化済みか
 * judge_snapshot_free() 済みのものを使うこと（内部で新規に確保する）。 */
void judge_snapshot(const Judge *j, JudgeSnapshot *snap);
/* snap の状態を j に書き戻す。復元位置（restore_pos_ms）を跨いで継続中
 * だった LN は失敗（POOR）として確定させ、その数を返す。
 * ノート数が一致しない場合は何もせず -1 を返す。 */
int  judge_restore(Judge *j, const JudgeSnapshot *snap, double restore_pos_ms);
void judge_snapshot_free(JudgeSnapshot *snap);

#endif /* JUDGE_H */
