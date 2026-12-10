/*
 * fx.c - ノートヒット演出の状態管理。方針は fx.h 参照。
 * Miyoo版 FUEKEY の src/fx.c からの移植（レーン次元のみ
 * FX_LANE_COUNT へ読み替え。他は同一）。
 */

#include "fx.h"

#include <string.h>
#include <math.h>

/* 判定種別ごとの演出パラメータ。色は持たない: 粒子・リング・
 * フラッシュの色は判定フォントカラーの正本 FX_JUDGE_COL
 * （fx.h）から引く（2026-12-09 本人指示で同期。Miyoo版は
 * 種別ごとに水色/黄/緑/紫等の固有色だった） */
typedef struct {
    int   particles;     /* 粒子の数（0 = バーストなし） */
    int   ring;          /* リングを出すか */
    float flash;         /* レーンフラッシュの初期値 */
    float life_ms;       /* 粒子寿命の中心 */
    float speed;         /* 粒子初速の中心 (px/ms) */
} FxKindParam;

static const FxKindParam KIND_PARAM[JUDGE_KIND_COUNT] = {
    /* PGREAT: 大きなバースト＋リング */
    { 12, 1, 1.00f, 380.0f, 0.20f },
    /* GREAT: バースト＋リング */
    { 9, 1, 0.85f, 340.0f, 0.18f },
    /* GOOD: 小バースト */
    { 6, 0, 0.60f, 300.0f, 0.15f },
    /* BAD: 小バースト */
    { 4, 0, 0.45f, 260.0f, 0.12f },
    /* POOR（見逃し/LN失敗）: 弱いバースト */
    { 3, 0, 0.50f, 220.0f, 0.09f },
    /* EMPTY_POOR（空打ち）: 粒子なし、弱いフラッシュだけ */
    { 0, 0, 0.30f, 0.0f, 0.0f },
};

static unsigned int fx_rand(Fx *fx)
{
    unsigned int x = fx->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fx->rng = x;
    return x;
}

/* 0..1 の乱数 */
static float fx_randf(Fx *fx)
{
    return (float)(fx_rand(fx) >> 8) / 16777216.0f;
}

void fx_init(Fx *fx, const int lane_cx[FX_LANE_COUNT], int judge_y)
{
    int dark_mode = fx->dark_mode;   /* 色表の選択は再初期化で保持する */
    memset(fx, 0, sizeof(*fx));
    for (int i = 0; i < FX_LANE_COUNT; i++) fx->lane_cx[i] = lane_cx[i];
    fx->judge_y = judge_y;
    fx->rng = 0x9E3779B9u;   /* 固定シード（決定的な演出列） */
    fx->dark_mode = dark_mode;
}

void fx_set_dark_mode(Fx *fx, int dark)
{
    if (fx) fx->dark_mode = dark ? 1 : 0;
}

void fx_clear(Fx *fx)
{
    fx->part_count = 0;
    fx->ring_count = 0;
    memset(fx->flash, 0, sizeof(fx->flash));
}

void fx_hit(Fx *fx, int lane, int kind)
{
    if (lane < 0 || lane >= FX_LANE_COUNT) return;
    if (kind < 0 || kind >= JUDGE_KIND_COUNT) return;
    const FxKindParam *p = &KIND_PARAM[kind];
    /* 色は判定フォントカラーの正本から引く（ライト/ダークは
     * fx_set_dark_mode の選択に従う） */
    const int *jc = FX_JUDGE_COL[fx->dark_mode][kind];
    unsigned char cr = (unsigned char)jc[0];
    unsigned char cg = (unsigned char)jc[1];
    unsigned char cb = (unsigned char)jc[2];

    fx->flash[lane] = p->flash;
    fx->flash_r[lane] = cr;
    fx->flash_g[lane] = cg;
    fx->flash_b[lane] = cb;

    float cx = (float)fx->lane_cx[lane];
    float cy = (float)fx->judge_y;

    if (p->ring && fx->ring_count < FX_MAX_RINGS) {
        FxRing *rg = &fx->rings[fx->ring_count++];
        rg->cx = cx;
        rg->cy = cy;
        rg->radius = 6.0f;
        rg->life = rg->max_life = 200.0f;
        rg->cr = cr;
        rg->cg = cg;
        rg->cb = cb;
    }

    for (int i = 0; i < p->particles; i++) {
        if (fx->part_count >= FX_MAX_PARTICLES) break;
        FxParticle *pt = &fx->parts[fx->part_count++];
        double ang = (double)fx_randf(fx) * 6.283185307179586;
        float spd = p->speed * (0.45f + 0.9f * fx_randf(fx));
        pt->x = cx + (fx_randf(fx) - 0.5f) * 22.0f;
        pt->y = cy + (fx_randf(fx) - 0.5f) * 4.0f;
        pt->vx = (float)(cos(ang) * spd);
        pt->vy = (float)(sin(ang) * spd) - 0.05f;   /* 少し上向き */
        pt->life = pt->max_life =
            p->life_ms * (0.6f + 0.7f * fx_randf(fx));
        pt->cr = cr;
        pt->cg = cg;
        pt->cb = cb;
        pt->size = 2 + (int)(fx_randf(fx) * 3.0f);   /* 2..4 px */
    }
}

void fx_update(Fx *fx, double dt_ms)
{
    if (dt_ms < 0.0) dt_ms = 0.0;
    if (dt_ms > 50.0) dt_ms = 50.0;
    float dt = (float)dt_ms;

    /* 粒子: 減速しながら漂い、寿命で消える（詰め直し） */
    int w = 0;
    for (int i = 0; i < fx->part_count; i++) {
        FxParticle *pt = &fx->parts[i];
        pt->life -= dt;
        if (pt->life <= 0.0f) continue;
        float drag = 1.0f - 0.0016f * dt;
        pt->vx *= drag;
        pt->vy = pt->vy * drag + 0.00012f * dt;   /* わずかに沈む */
        pt->x += pt->vx * dt;
        pt->y += pt->vy * dt;
        fx->parts[w++] = *pt;
    }
    fx->part_count = w;

    /* リング: 広がりながら消える */
    w = 0;
    for (int i = 0; i < fx->ring_count; i++) {
        FxRing *rg = &fx->rings[i];
        rg->life -= dt;
        if (rg->life <= 0.0f) continue;
        rg->radius += 0.38f * dt;   /* 約 200ms で 82px まで */
        fx->rings[w++] = *rg;
    }
    fx->ring_count = w;

    /* フラッシュ: 約 110ms で減衰 */
    for (int i = 0; i < FX_LANE_COUNT; i++) {
        fx->flash[i] -= dt / 110.0f;
        if (fx->flash[i] < 0.0f) fx->flash[i] = 0.0f;
    }
}
