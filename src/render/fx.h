/*
 * fx.h - ノートを叩いた後の視覚演出（Miyoo版 FUEKEY の src/fx.h
 * から移植。2026-12-07、プレイ画面のヒットエフェクト追加）
 *
 * 判定が確定するたびに judge の on_judge コールバックから fx_hit()
 * を呼び、判定ラインでのリング拡大＋粒子バーストと、レーンの
 * フラッシュを発生させる。参考にしたのは BMS プレイヤーの標準的な
 * 判定演出（判定ラインの爆発/フラッシュ＋レーンフラッシュ）と、
 * Tone Sphere の「スフィアが弾けて光の輪と粒子が広がる」演出の
 * 組み合わせ（Miyoo版の出自そのまま）。
 *
 * SDL に依存しない純粋な状態管理として実装し、描画は playview が
 * fx の中身を読んで行う。粒子・リング数には上限がある
 * （粒子最大 144、リング最大 10）。乱数は決定的な xorshift
 * （初期シード固定）で、同じ入力列には同じ演出列が返る。
 *
 * Miyoo版との差分: レーン配列の次元を BMS_LANE_COUNT_MAX（18、
 * DP 含む全モード最大）に広げた点のみ。パラメータ・挙動は同一。
 */

#ifndef F169_FX_H
#define F169_FX_H

#include "bms.h"   /* BMS_LANE_COUNT_MAX */
#include "judge.h" /* JUDGE_* */

#define FX_LANE_COUNT    BMS_LANE_COUNT_MAX
#define FX_MAX_PARTICLES 144
#define FX_MAX_RINGS     10

typedef struct {
    float x, y;          /* 位置 (px) */
    float vx, vy;        /* 速度 (px/ms) */
    float life, max_life;/* 残り/初期の寿命 (ms) */
    unsigned char cr, cg, cb;
    int size;            /* 一辺 (px) */
} FxParticle;

typedef struct {
    float cx, cy;        /* 中心 (px) */
    float radius;        /* 現在の半径 (px) */
    float life, max_life;
    unsigned char cr, cg, cb;
} FxRing;

typedef struct {
    FxParticle parts[FX_MAX_PARTICLES];
    int part_count;
    FxRing rings[FX_MAX_RINGS];
    int ring_count;
    float flash[FX_LANE_COUNT];        /* レーンフラッシュ 0..1 */
    unsigned char flash_r[FX_LANE_COUNT];
    unsigned char flash_g[FX_LANE_COUNT];
    unsigned char flash_b[FX_LANE_COUNT];
    int lane_cx[FX_LANE_COUNT];        /* レーン中心 x (px) */
    int judge_y;                        /* 判定ライン y (px) */
    unsigned int rng;                   /* xorshift32 の状態 */
    int dark_mode;                      /* 判定色表の選択 0=ライト / 1=ダーク */
} Fx;

/* 判定色の正本（[0]=ライト / [1]=ダーク、添字は JUDGE_*）。
 * 判定ポップアップのフォント色（playview）と、ヒット演出
 * （粒子・リング・フラッシュ）の色はこの表を唯一の定義とし、
 * 両者がずれないようにする（2026-12-09 本人指示: 爆発
 * エフェクトの色を判定フォントカラーに同期させる）。
 * PGREAT は両モード共通のオレンジ、GREAT はライトでインク
 * （白背景で白文字が読めないため）・ダークで白。判定
 * ポップアップでは PGREAT / GREAT とも「GREAT」表記で色だけ
 * で区別する（2026-12-19 本人決定の色分け案）。GOOD 以下の
 * グレー系は暗背景でも読める明度へダーク側で引き上げる */
static const int FX_JUDGE_COL[2][JUDGE_KIND_COUNT][3] = {
    {   /* ライト */
        { 234, 88, 12 }, { 26, 21, 18 }, { 26, 21, 18 },
        { 122, 118, 113 }, { 122, 118, 113 }, { 122, 118, 113 }
    },
    {   /* ダーク */
        { 234, 88, 12 }, { 255, 255, 255 }, { 238, 234, 229 },
        { 166, 160, 152 }, { 166, 160, 152 }, { 166, 160, 152 }
    }
};

/* lane_cx / judge_y は描画側のレイアウトから渡す */
void fx_init(Fx *fx, const int lane_cx[FX_LANE_COUNT], int judge_y);
/* 演出を全て消す（リワインド復元時など） */
void fx_clear(Fx *fx);
/* 判定確定時に呼ぶ。kind は JUDGE_*。判定種別で粒子数・色・
 * リングの有無が変わる。空打ち (JUDGE_EMPTY_POOR) は粒子なしで
 * 弱いフラッシュのみ */
void fx_hit(Fx *fx, int lane, int kind);
/* dt_ms だけ状態を進める（dt は呼び出し側で実測。50ms で頭打ち） */
void fx_update(Fx *fx, double dt_ms);
/* 判定色表（FX_JUDGE_COL）のライト/ダークを切り替える。
 * fx_init では保持される（レイアウト再初期化で色選択が
 * 戻らないようにするため） */
void fx_set_dark_mode(Fx *fx, int dark);

#endif /* F169_FX_H */
