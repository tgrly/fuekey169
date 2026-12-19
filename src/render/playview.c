/*
 * playview.c - プレイ画面の描画。tests/realtime_test.c の draw_frame と
 * 余白（マージン）合成を製品モジュールへ切り出したもの。
 * 検証済みの数値・式は realtime_test と同一に保つこと。
 */
#include "playview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "sjis.h"
#include "fontjp.h"
#include "fontpath.h"
#include "keycfg.h"
#include "fx.h"

#define W 1920
#define H 1080

#define COL_ORANGE  249, 115, 22
/* インク/ミュートはダークモードで切り替わるパレット参照
 * （playview_set_dark_mode で pal_* を差し替える。使う側は従来
 * どおり COL_INK / COL_MUTED と書ける） */
#define COL_INK     pv->pal_ink[0], pv->pal_ink[1], pv->pal_ink[2]
#define COL_MUTED   pv->pal_muted[0], pv->pal_muted[1], pv->pal_muted[2]

struct PlayView {
    SDL_Renderer *ren;
    FontJp *font, *bold;
    int margin_mode;
    int header_mode;        /* 0=A（消す）/ 1=B（移す、既定） */
    int dark_mode;          /* 0=ライト（従来）/ 1=ダーク */
    /* 配色パレット（ライト/ダークで playview_set_dark_mode が
     * 一括で差し替える。BGA 映像そのものと判定色・アクセント
     * （オレンジ）は両モード共通で変えない） */
    Uint8 pal_bg[3], pal_ink[3], pal_muted[3];
    Uint8 pal_lane_white[3], pal_lane_black[3], pal_lane_scratch[3];
    Uint8 pal_line[3], pal_measure[3], pal_keycap[3], pal_gauge_bg[3];
    Uint8 pal_timebar[3], pal_note_white[3], pal_note_black[3];
    Uint8 pal_ln_wbody[3], pal_ln_wrail[3], pal_ln_bbody[3];
    Uint8 pal_pause[4];
    /* ノートヒット演出（Miyoo版 fx の移植）。レイアウト確定後に
     * fx_init し、judge の on_judge から playview_fx_hit で駆動する */
    Fx  fx;
    int fx_key_mode;        /* fx_init 済みの key_mode（-1=未初期化） */
    double fx_last_pos;     /* 前回描画の譜面位置（dt 算出用） */
    /* 判定表示の縦位置オフセット px（config の judge_y_offset） */
    int judge_y_offset;
    /* FAST/SLOW 表示 0/1（config の show_fast_slow。既定 1） */
    int show_fast_slow;
    /* 生成映像ミス割り込みの状態。判定時刻は jpos（判定
     * オフセット込み）基準で描画位置とずれるため、ミス
     * カウントの増加を描画側で検出して譜面位置で計時する。
     * 次の判定が GREAT 等でも 200ms 完走させる */
    int miss_seen_count;
    int miss_seen_bad;
    int miss_kind;          /* -1=なし */
    double miss_start_pos;
    /* ミス割り込みレイヤーの意匠（2026-12-19 本人決定:
     * A=タイポ帯 / D=警告ストライプ枠）。PlayView はプレイ
     * 開始（game_begin_load）ごとに生成されるため、生成時に
     * ランダムに選び、そのプレイ中は固定する */
    int miss_style;         /* 0=A / 1=D */
    /* 割り込み発火時点の生成映像の2色（2026-12-19 本人要望:
     * 完全に2値化された zidoeizo に同期させる）。表示中
     * フレームを発火時に1回だけ間引きサンプルして支配色
     * （地）と第2色（要素色）を拾い、この2色だけを使う。
     * 拾えなければ valid=0 で割り込み自体を出さない */
    Uint8 miss_pal_dom[3];  /* 支配色（地） */
    Uint8 miss_pal_fg[3];   /* 第2色（要素色） */
    int miss_pal_valid;
    /* スクラッチの画面位置（config の scratch_pos_5 / _7。
     * 0=左端（既定）/ 1=右端。対象は 5/7keys のみ）。
     * playview_set_key_config で Config から取り込む */
    int scratch_pos_5, scratch_pos_7;
    /* トースト（HS変更・オートプレイ切替のフィードバック表示）。
     * playview_toast で文字列と表示期限（譜面位置 ms）を入れる */
    char   toast[96];
    double toast_until_ms;
    /* 1:1 BGA レイアウトの判定カウント文字色（平滑化した
     * 背景輝度 counts_lum_smooth から連続補間する。-1=未判定） */
    double counts_lum_smooth;
    /* 余白モード4（ぼかし拡散）の状態。ambient の寸法は表示
     * 領域のアスペクト比に合わせて決める（16:9 領域で 88x50、
     * 1:1 レイアウトの右パネルで約 76x58）。バッファは上限
     * 128x128 分を確保する */
    SDL_Texture *ambient_tex;
    unsigned char ambient_px[128 * 128 * 4];
    int    ambient_w, ambient_h;
    int    ambient_valid;
    int    ambient_src_id;
    double ambient_src_since;
    long   margin_frame;
    long   ambient_next_update;
    /* 直近フレームの所要（診断用） */
    double bga_ms, margin_ms;
    /* キーキャップ表示ラベル [モード][レーン]（keycfg で短縮済み） */
    char key_label[CONFIG_KEY_MODE_COUNT][CONFIG_KEY_LANES]
                  [CONFIG_KEY_NAME_LEN];
};

static void fill_rect(PlayView *pv, int x, int y, int w, int h,
                      Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    SDL_SetRenderDrawColor(pv->ren, r, g, b, a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderFillRect(pv->ren, &rc);
}

/* ---------------- 数値の等幅（タブラー）描画 ----------------
 * フォントの数字はプロポーショナルで、桁ごとに前進幅もインクの
 * 寄り方も違う。そのまま描くと SCORE や判定カウントが加算の
 * たびに僅かに位置が動いて見える（2026-12-09 本人指摘）。
 * 数字だけを「全桁同じ幅（最大の数字前進幅）のセルへ
 * センタリング」して描くことで、値が変わっても各桁の位置が
 * 動かないようにする。数字以外の文字は通常の幅で1文字ずつ
 * 描く（カーニングは捨てる。対象は数値主体の短い文字列のみ） */
static int pv_digit_adv(FontJp *f, int size)
{
    int m = 0;
    for (char d = '0'; d <= '9'; d++) {
        char s[2] = { d, 0 };
        int w = fontjp_text_width(f, s, size);
        if (w > m) m = w;
    }
    return m;
}

static int pv_utf8_len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

/* pv_draw_tab と同じレイアウトでの文字列幅 */
static int pv_tab_width(FontJp *f, const char *s, int size)
{
    if (!f || !s) return 0;
    int adv = pv_digit_adv(f, size);
    int w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p >= '0' && *p <= '9') { w += adv; p++; continue; }
        int n = pv_utf8_len(*p);
        char tmp[8];
        int m = 0;
        while (m < n && p[m]) { tmp[m] = (char)p[m]; m++; }
        tmp[m] = 0;
        w += fontjp_text_width(f, tmp, size);
        p += m;
    }
    return w;
}

static void pv_draw_tab(FontJp *f, SDL_Renderer *ren, int x, int y,
                        const char *s, int size,
                        Uint8 r, Uint8 g, Uint8 b)
{
    if (!f || !s) return;
    int adv = pv_digit_adv(f, size);
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p >= '0' && *p <= '9') {
            char tmp[2] = { (char)*p, 0 };
            /* テクスチャ（幅=advance）ではなくインク自体をセル中央に
             * 置く。数字は advance が等幅でもインク位置が字形ごとに
             * ずれる（ヒラギノの "1" はセル左寄り等）ため、テクスチャ
             * 基準の中央寄せでは値が変わるたびに見た目が動く */
            int icx = fontjp_text_ink_center_x(f, tmp, size);
            fontjp_draw(f, ren, x + adv / 2 - icx, y, tmp, size,
                        r, g, b);
            x += adv;
            p++;
            continue;
        }
        int n = pv_utf8_len(*p);
        char tmp[8];
        int m = 0;
        while (m < n && p[m]) { tmp[m] = (char)p[m]; m++; }
        tmp[m] = 0;
        fontjp_draw(f, ren, x, y, tmp, size, r, g, b);
        x += fontjp_text_width(f, tmp, size);
        p += m;
    }
}

/* ---------------- レーンレイアウト（キー数別） ----------------
 * 物理順と幅は key_mode で決まる:
 *   5keys : スクラッチ＋5鍵（幅は従来 7keys と同じ単レーン幅）
 *     5/7keys は設定 scratch_pos_5 / _7 が 1 のときスクラッチを
 *     右端へ移せる（鍵レーンの並び・幅・キー割り当ては不変）
 *   7keys : スクラッチ＋7鍵（従来どおり）
 *   9keys PMS: 9レーン均等・スクラッチなし。色はポップン系の
 *     ボタン色（白/黄/緑/青/赤/青/緑/黄/白）
 *   10/14keys DP: 1P（左、スクラッチ左端）＋24px ギャップ＋
 *     2P（右、鏡像でスクラッチが右端）。全体が広いため単レーン幅は
 *     SP より細くする。2P レーン番号は 1P + BMS_LANE_2P_OFFSET */
enum { COL_WHITE = 0, COL_BLACK, COL_SCRATCH, COL_PMS };

typedef struct {
    int lane;   /* BMS レーン番号 */
    int x, w;   /* 絶対 x と幅 */
    int kind;   /* COL_* */
    int pms;    /* COL_PMS のときの色番号 0..8、それ以外は -1 */
} LaneCol;

typedef struct {
    LaneCol cols[16];
    int ncols;
    int total_w;                    /* ギャップ込みの全体幅 */
    int span_x[2], span_w[2], nspans; /* 小節線・区切り線を引く区間 */
    int is_dp;
} LaneLayout;

/* PMS ボタン色（左白/左黄/左緑/左青/赤/右青/右緑/右黄/右白） */
static const int PMS_COL[9][3] = {
    { 255, 255, 255 }, { 255, 213, 74 }, { 94, 196, 96 },
    { 84, 150, 246 },  { 240, 84, 76 },  { 84, 150, 246 },
    { 94, 196, 96 },   { 255, 213, 74 }, { 255, 255, 255 }
};

/* SP 1セットの物理順（左→右）と幅（広い版=SP用 / 細い版=DP用）。
 * この表はスクラッチ幅と「鍵レーン合計幅」の基準として使う。
 * 本人指示（2026-12-06）: 黒鍵（2,4,6）だけ細いピアノ式をやめ、
 * スクラッチ以外の鍵レーンは全て同じ幅にする。全体幅は変えない
 * ため、鍵レーンの幅は従来の白鍵＋黒鍵の合計を鍵数で割り直す。
 * 割り切れない余りは累積丸めで分散し、幅のばらつきは最大1px */
static const int SP_ORDER[8] = {
    BMS_LANE_SCRATCH, BMS_LANE_WHITE1, BMS_LANE_BLACK1, BMS_LANE_WHITE2,
    BMS_LANE_BLACK2, BMS_LANE_WHITE3, BMS_LANE_BLACK3, BMS_LANE_WHITE4
};
static const int SP_W_WIDE[8]   = { 96, 66, 42, 66, 42, 66, 42, 66 };
static const int SP_W_NARROW[8] = { 62, 44, 30, 44, 30, 44, 30, 44 };

/* total を n 等分したときの pos 番目（0始まり）の幅（累積丸め） */
static int eq_width(int total, int n, int pos)
{
    return (pos + 1) * total / n - pos * total / n;
}

/* widths[0..n-1]（先頭=スクラッチ）の鍵合計（スクラッチ除く） */
static int sp_key_total(const int *widths, int n)
{
    int s = 0;
    for (int i = 1; i < n; i++) s += widths[i];
    return s;
}

static int lane_kind_sp(int lane)
{
    if (lane == BMS_LANE_SCRATCH || lane == BMS_LANE_2P_SCRATCH)
        return COL_SCRATCH;
    if (lane == BMS_LANE_BLACK1 || lane == BMS_LANE_BLACK2 ||
        lane == BMS_LANE_BLACK3 || lane == BMS_LANE_2P_BLACK1 ||
        lane == BMS_LANE_2P_BLACK2 || lane == BMS_LANE_2P_BLACK3)
        return COL_BLACK;
    return COL_WHITE;
}

/* scratch_right は SP（5/7keys）専用: 1 のときスクラッチ列を
 * 鍵レーンの並び（白1・黒1・白2…、順序・幅は不変）の右端へ移す。
 * 鍵レーン同士の幅配分（eq_width の累積丸め）も左端配置と同一に
 * 保つため、右端配置では鍵レーンを先に並べてから最後に
 * スクラッチ幅を足す。PMS / DP では無視される */
static void layout_build(int key_mode, int lane_x, int scratch_right,
                         LaneLayout *L)
{
    memset(L, 0, sizeof *L);
    int x = lane_x;
    if (key_mode == 9) {
        for (int k = 0; k < 9; k++) {
            LaneCol *col = &L->cols[L->ncols++];
            col->lane = k; col->x = x; col->w = 54;
            col->kind = COL_PMS; col->pms = k;
            x += col->w;
        }
        L->span_x[0] = lane_x; L->span_w[0] = x - lane_x; L->nspans = 1;
    } else if (key_mode == 10 || key_mode == 14) {
        int n = (key_mode == 14) ? 8 : 6;   /* スクラッチ込み列数/側 */
        int kt = sp_key_total(SP_W_NARROW, n);  /* 鍵合計（片側） */
        L->is_dp = 1;
        L->span_x[0] = x;
        for (int i = 0, kp = 0; i < n; i++) {
            LaneCol *col = &L->cols[L->ncols++];
            col->lane = SP_ORDER[i]; col->x = x;
            col->w = (i == 0) ? SP_W_NARROW[0]
                              : eq_width(kt, n - 1, kp++);
            col->kind = lane_kind_sp(col->lane); col->pms = -1;
            x += col->w;
        }
        L->span_w[0] = x - L->span_x[0];
        x += 24;    /* セット間ギャップ */
        L->span_x[1] = x;
        for (int i = n - 1, kp = 0; i >= 0; i--) {  /* 2P は鏡像（SCR が右端） */
            LaneCol *col = &L->cols[L->ncols++];
            col->lane = SP_ORDER[i] + BMS_LANE_2P_OFFSET;
            col->x = x;
            col->w = (i == 0) ? SP_W_NARROW[0]
                              : eq_width(kt, n - 1, kp++);
            col->kind = lane_kind_sp(col->lane); col->pms = -1;
            x += col->w;
        }
        L->span_w[1] = x - L->span_x[1];
        L->nspans = 2;
    } else {
        int n = (key_mode == 5) ? 6 : 8;
        int kt = sp_key_total(SP_W_WIDE, n);
        if (scratch_right) {
            /* 鍵レーン（SP_ORDER[1..n-1]）を先に並べ、スクラッチを
             * 右端へ。鍵の幅配分は左端配置と同一（kp の進み方を
             * 変えない） */
            for (int i = 1, kp = 0; i < n; i++) {
                LaneCol *col = &L->cols[L->ncols++];
                col->lane = SP_ORDER[i]; col->x = x;
                col->w = eq_width(kt, n - 1, kp++);
                col->kind = lane_kind_sp(col->lane); col->pms = -1;
                x += col->w;
            }
            LaneCol *col = &L->cols[L->ncols++];
            col->lane = SP_ORDER[0]; col->x = x;
            col->w = SP_W_WIDE[0];
            col->kind = lane_kind_sp(col->lane); col->pms = -1;
            x += col->w;
        } else {
            for (int i = 0, kp = 0; i < n; i++) {
                LaneCol *col = &L->cols[L->ncols++];
                col->lane = SP_ORDER[i]; col->x = x;
                col->w = (i == 0) ? SP_W_WIDE[0]
                                  : eq_width(kt, n - 1, kp++);
                col->kind = lane_kind_sp(col->lane); col->pms = -1;
                x += col->w;
            }
        }
        L->span_x[0] = lane_x; L->span_w[0] = x - lane_x; L->nspans = 1;
    }
    L->total_w = x - lane_x;
}

/* その key_mode でスクラッチを右端に置くか（対象は 5/7keys
 * のみ。それ以外は 0） */
static int pv_scratch_right(const PlayView *pv, int key_mode)
{
    if (key_mode == 5) return pv->scratch_pos_5 ? 1 : 0;
    if (key_mode == 7) return pv->scratch_pos_7 ? 1 : 0;
    return 0;
}

static const LaneCol *layout_col_of(const LaneLayout *L, int lane)
{
    for (int i = 0; i < L->ncols; i++)
        if (L->cols[i].lane == lane) return &L->cols[i];
    return NULL;
}

/* ---------------- LN（ロングノート）配色 ----------------
 * 本人指示（2026-12-06）: LN を一律オレンジにせず、通常ノートと同じ
 * 基調で鍵ごとに分ける。スクラッチの LN は対象外として従来どおり
 * オレンジ。PMS はレーン色基調（本体=色を淡く、端部=レーン色）。
 * 白ボタンは白鍵と同じ扱いにする。基調の実色はパレット依存で、
 * 2026-12-09 の本人指示によりライトでは白鍵=黒基調・黒鍵=青基調、
 * ダークでは白鍵=白基調・黒鍵=青基調になっている */

/* 白鍵の LN 本体（関数名の white は鍵の種類を指す）。色は
 * pal_ln_wbody（本体）＋ pal_ln_wrail（両側 2px のレール）で、
 * ライトでは黒基調、ダークでは暖灰基調になる（パレット参照） */
static void ln_body_white(PlayView *pv, int x, int y, int w, int h)
{
    fill_rect(pv, x, y, w, h,
              pv->pal_ln_wbody[0], pv->pal_ln_wbody[1], pv->pal_ln_wbody[2], 255);
    fill_rect(pv, x, y, 2, h,
              pv->pal_ln_wrail[0], pv->pal_ln_wrail[1], pv->pal_ln_wrail[2], 255);
    fill_rect(pv, x + w - 2, y, 2, h,
              pv->pal_ln_wrail[0], pv->pal_ln_wrail[1], pv->pal_ln_wrail[2], 255);
}

/* 白基調の LN 端部キャップ (8px): 通常の白ノートと同じ白＋インク輪郭 */
static void ln_cap_white(PlayView *pv, int x, int y, int w)
{
    fill_rect(pv, x, y, w, 8,
              pv->pal_note_white[0], pv->pal_note_white[1],
              pv->pal_note_white[2], 255);
    fill_rect(pv, x, y, w, 2, COL_INK, 255);
    fill_rect(pv, x, y + 6, w, 2, COL_INK, 255);
    fill_rect(pv, x, y, 1, 8, COL_INK, 255);
    fill_rect(pv, x + w - 1, y, 1, 8, COL_INK, 255);
}
static const char *JUDGE_NAME[JUDGE_KIND_COUNT] = {
    /* PGREAT も「GREAT」表記で、色（オレンジ）だけで区別する
     * （2026-12-19 本人決定の色分け案。判定カウント・リザルト
     * の内訳表記は PGREAT のまま） */
    "GREAT", "GREAT", "GOOD", "BAD", "POOR", "POOR"
};
/* 判定色は fx.h の FX_JUDGE_COL が正本（判定フォント色と
 * ヒット演出の色を一元化。2026-12-09 に playview 内の
 * JUDGE_COL / JUDGE_COL_DARK をそちらへ移した） */

/* ---------------- 余白（マージン）合成 ---------------- */
/* ambient（ぼかし拡散の縮小画像）の画素数目安。寸法は表示
 * 領域のアスペクト比に合わせてこの画素数前後で決める */
#define AMBIENT_PIXELS 4400
#define AMBIENT_MAX_DIM 128
#define AMBIENT_UPDATE_INTERVAL_FRAMES 10
#define AMBIENT_NEW_WEIGHT 0.35

static int pv_image_ok(const BgaBank *bank, int id)
{
    /* 動画は最新フレームが surf に入っていれば対象にする
     * （余白モード4の拡散面は前フレームの surf から作る） */
    return id >= 0 && id < BMS_MAX_DEFS && bank->loaded[id] &&
           bank->images[id].surf != NULL;
}

static const BgaImage *pv_primary_image(const BgaBank *bank,
                                        const BgaState *st, int *out_id)
{
    int ids[3];
    ids[0] = st->base_bmp;
    ids[1] = st->layer_bmp;
    ids[2] = st->miss_visible ? st->miss_bmp : -1;
    for (int i = 0; i < 3; i++) {
        if (pv_image_ok(bank, ids[i])) {
            if (out_id) *out_id = ids[i];
            return &bank->images[ids[i]];
        }
    }
    if (out_id) *out_id = -1;
    return NULL;
}

static void pv_fit_rect(const BgaImage *img, const SDL_Rect *area,
                        SDL_Rect *dst)
{
    int iw = img->w, ih = img->h;
    if (iw < 1 || ih < 1) { *dst = *area; return; }
    int dw = area->w;
    int dh = (int)((double)dw * ih / iw);
    if (dh > area->h) {
        dh = area->h;
        dw = (int)((double)dh * iw / ih);
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    dst->x = area->x + (area->w - dw) / 2;
    dst->y = area->y + (area->h - dh) / 2;
    dst->w = dw;
    dst->h = dh;
}

/* 矩形計算用: フレーム未デコードの動画も寸法があれば含める
 * （含めないと初回フレームで bga_render が呼ばれず動画が始まらない） */
static int pv_image_rect_ok(const BgaBank *bank, int id)
{
    if (pv_image_ok(bank, id)) return 1;
    return id >= 0 && id < BMS_MAX_DEFS && bank->loaded[id] &&
           bank->images[id].is_movie && bank->images[id].movie != NULL &&
           bank->images[id].w > 0 && bank->images[id].h > 0;
}

static int pv_content_union(const BgaBank *bank, const BgaState *st,
                            const SDL_Rect *area, SDL_Rect *out)
{
    int ids[3];
    ids[0] = st->base_bmp;
    ids[1] = st->layer_bmp;
    ids[2] = st->miss_visible ? st->miss_bmp : -1;
    int have = 0;
    for (int i = 0; i < 3; i++) {
        if (!pv_image_rect_ok(bank, ids[i])) continue;
        SDL_Rect d;
        pv_fit_rect(&bank->images[ids[i]], area, &d);
        if (!have) {
            *out = d;
            have = 1;
        } else {
            int x1 = out->x < d.x ? out->x : d.x;
            int y1 = out->y < d.y ? out->y : d.y;
            int x2 = out->x + out->w > d.x + d.w ? out->x + out->w
                                                 : d.x + d.w;
            int y2 = out->y + out->h > d.y + d.h ? out->y + out->h
                                                 : d.y + d.h;
            out->x = x1; out->y = y1; out->w = x2 - x1; out->h = y2 - y1;
        }
    }
    return have;
}

static void pv_box_blur_rgba(unsigned char *px, int w, int h, int radius)
{
    unsigned char *tmp = malloc((size_t)w * h * 4);
    if (!tmp) return;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int k = -radius; k <= radius; k++) {
                int xx = x + k;
                if (xx < 0) xx = 0;
                if (xx >= w) xx = w - 1;
                const unsigned char *p = px + ((size_t)y * w + xx) * 4;
                sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3]; n++;
            }
            unsigned char *q = tmp + ((size_t)y * w + x) * 4;
            q[0] = (Uint8)(sr / n); q[1] = (Uint8)(sg / n);
            q[2] = (Uint8)(sb / n); q[3] = (Uint8)(sa / n);
        }
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int k = -radius; k <= radius; k++) {
                int yy = y + k;
                if (yy < 0) yy = 0;
                if (yy >= h) yy = h - 1;
                const unsigned char *p = tmp + ((size_t)yy * w + x) * 4;
                sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3]; n++;
            }
            unsigned char *q = px + ((size_t)y * w + x) * 4;
            q[0] = (Uint8)(sr / n); q[1] = (Uint8)(sg / n);
            q[2] = (Uint8)(sb / n); q[3] = (Uint8)(sa / n);
        }
    }
    free(tmp);
}

static void pv_sample(const BgaImage *img, int x, int y, int out[4])
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= img->w) x = img->w - 1;
    if (y >= img->h) y = img->h - 1;
    bga_image_pixel(img, x, y, &out[0], &out[1], &out[2], &out[3]);
}

static void pv_ambient_candidate(const BgaImage *img, unsigned char *small,
                                 int sw, int sh)
{
    const int iw = img->w, ih = img->h;
    double sc = (double)sw / iw > (double)sh / ih
                    ? (double)sw / iw : (double)sh / ih;
    double cw = sw / sc, chh = sh / sc;
    double ox = (iw - cw) / 2.0, oy = (ih - chh) / 2.0;
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            double fx = ox + (x + 0.5) / sc - 0.5;
            double fy = oy + (y + 0.5) / sc - 0.5;
            int x0 = (int)floor(fx), y0 = (int)floor(fy);
            double tx = fx - x0, ty = fy - y0;
            int v[4][4];
            pv_sample(img, x0,     y0,     v[0]);
            pv_sample(img, x0 + 1, y0,     v[1]);
            pv_sample(img, x0,     y0 + 1, v[2]);
            pv_sample(img, x0 + 1, y0 + 1, v[3]);
            unsigned char *q = small + ((size_t)y * sw + x) * 4;
            for (int ch = 0; ch < 4; ch++) {
                double val = (v[0][ch] * (1 - tx) + v[1][ch] * tx) * (1 - ty)
                           + (v[2][ch] * (1 - tx) + v[3][ch] * tx) * ty;
                q[ch] = (Uint8)lrint(val < 0 ? 0 : val > 255 ? 255 : val);
            }
        }
    }
    for (int i = 0; i < 3; i++) pv_box_blur_rgba(small, sw, sh, 4);
    for (int i = 0; i < sw * sh; i++) {
        unsigned char *q = small + (size_t)i * 4;
        double lum = 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2];
        for (int ch = 0; ch < 3; ch++) {
            double v = (lum + (q[ch] - lum) * 0.82) * 0.95;
            q[ch] = (Uint8)lrint(v < 0 ? 0 : v > 255 ? 255 : v);
        }
        q[3] = 255;
    }
}

static void pv_ambient_update(PlayView *pv, const BgaImage *img, int src_id,
                              double src_since, const SDL_Rect *area)
{
    if (!img || !img->surf) { pv->ambient_valid = 0; return; }
    /* ambient の寸法は表示領域のアスペクト比に合わせる。固定
     * 88x50（16:9）を 1:1 レイアウトの右パネル（1212x914）へ
     * 引き伸ばすと縦に潰れてぼかし拡散に見えなくなるため
     * （2026-12-12 本人指摘「左右のボカシが効いてない」） */
    double aspect = area->h > 0 ? (double)area->w / area->h : 16.0 / 9.0;
    int sw = (int)lrint(sqrt(AMBIENT_PIXELS * aspect));
    if (sw < 16) sw = 16;
    if (sw > AMBIENT_MAX_DIM) sw = AMBIENT_MAX_DIM;
    int sh = (int)lrint(AMBIENT_PIXELS / (double)sw);
    if (sh < 16) sh = 16;
    if (sh > AMBIENT_MAX_DIM) sh = AMBIENT_MAX_DIM;
    int dims_changed = sw != pv->ambient_w || sh != pv->ambient_h;
    int changed = !pv->ambient_valid || dims_changed ||
                  src_id != pv->ambient_src_id ||
                  src_since != pv->ambient_src_since;
    /* 動画 BGA は同一イベント中もフレームが変わるため、静止画
     * と同じ「イベントが変わるまで更新しない」条件だと最初の
     * フレーム（黒やフェードイン途中）でぼかしが固まる。
     * 動画だけ更新間隔ごとに作り直す（ブレンドで滑らかに
     * 追従する。候補生成は約4400画素のサンプリング＋ぼかしで
     * 10フレームに1回だけ） */
    int periodic = (img->movie != NULL || img->is_live) &&
                   pv->margin_frame >= pv->ambient_next_update;
    if (!changed && !periodic) return;
    if (pv->ambient_valid && !dims_changed &&
        pv->margin_frame < pv->ambient_next_update)
        return;

    unsigned char candidate[AMBIENT_MAX_DIM * AMBIENT_MAX_DIM * 4];
    pv_ambient_candidate(img, candidate, sw, sh);
    if (pv->ambient_valid && !dims_changed) {
        for (int i = 0; i < sw * sh * 4; i++) {
            if ((i & 3) == 3) { pv->ambient_px[i] = 255; continue; }
            pv->ambient_px[i] = (Uint8)lrint(
                candidate[i] * AMBIENT_NEW_WEIGHT +
                pv->ambient_px[i] * (1.0 - AMBIENT_NEW_WEIGHT));
        }
    } else {
        memcpy(pv->ambient_px, candidate, (size_t)sw * sh * 4);
    }
    if (dims_changed && pv->ambient_tex) {
        SDL_DestroyTexture(pv->ambient_tex);
        pv->ambient_tex = NULL;
    }
    pv->ambient_w = sw;
    pv->ambient_h = sh;
    if (!pv->ambient_tex) {
        pv->ambient_tex = SDL_CreateTexture(
            pv->ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
            sw, sh);
        if (pv->ambient_tex)
            SDL_SetTextureScaleMode(pv->ambient_tex, SDL_ScaleModeLinear);
    }
    if (pv->ambient_tex)
        SDL_UpdateTexture(pv->ambient_tex, NULL, pv->ambient_px, sw * 4);
    pv->ambient_valid = 1;
    pv->ambient_src_id = src_id;
    pv->ambient_src_since = src_since;
    pv->ambient_next_update = pv->margin_frame + AMBIENT_UPDATE_INTERVAL_FRAMES;
}

static void pv_draw_margin_background(PlayView *pv, BgaBank *bank,
                                      const BgaState *st, const SDL_Rect *area)
{
    if (pv->margin_mode == 1) {
        fill_rect(pv, area->x, area->y, area->w, area->h, 249, 115, 22, 255);
        return;
    }
    if (pv->margin_mode == 2) {
        static const int stops[4][3] = {
            { 255, 159, 213 }, { 165, 122, 237 },
            { 249, 115, 22 },  { 255, 187, 69 }
        };
        for (int x = 0; x < area->w; x++) {
            double t = area->w > 1 ? (double)x / (area->w - 1) : 0.0;
            double seg = t * 3.0;
            int si = (int)seg;
            if (si > 2) si = 2;
            double ft = seg - si;
            int r = (int)lrint(stops[si][0] + (stops[si + 1][0] - stops[si][0]) * ft);
            int g = (int)lrint(stops[si][1] + (stops[si + 1][1] - stops[si][1]) * ft);
            int b = (int)lrint(stops[si][2] + (stops[si + 1][2] - stops[si][2]) * ft);
            fill_rect(pv, area->x + x, area->y, 1, area->h,
                      (Uint8)r, (Uint8)g, (Uint8)b, 255);
        }
        return;
    }
    if (pv->margin_mode == 3) {
        /* 外観に追従: ライト=白 / ダーク=黒（2026-12-19 本人指示で
         * 旧「平均色淡色」を置換。設定値 3 のまま読み替える。
         * 画像情報を使わないため取得より前に分岐する） */
        Uint8 v = pv->dark_mode ? 0 : 255;
        fill_rect(pv, area->x, area->y, area->w, area->h, v, v, v, 255);
        return;
    }
    int src_id = -1;
    const BgaImage *img = pv_primary_image(bank, st, &src_id);
    double src_since = src_id == st->base_bmp ? st->base_since_ms
                                              : st->layer_since_ms;
    /* モード 4: ぼかし拡散 */
    if (img) pv_ambient_update(pv, img, src_id, src_since, area);
    if (pv->ambient_valid && pv->ambient_tex) {
        SDL_RenderCopy(pv->ren, pv->ambient_tex, NULL, area);
    } else {
        fill_rect(pv, area->x, area->y, area->w, area->h, 16, 13, 11, 255);
    }
}

static void pv_draw_fit_shadow(PlayView *pv, SDL_Rect d)
{
    const int depth = 20;
    for (int i = depth; i >= 1; i--) {
        Uint8 a = (Uint8)((depth - i + 1) * 3);
        SDL_SetRenderDrawColor(pv->ren, 0, 0, 0, a);
        SDL_Rect r = { d.x - i, d.y - i, d.w + 2 * i, d.h + 2 * i };
        SDL_RenderDrawRect(pv->ren, &r);
    }
}

static void pv_render_bga(PlayView *pv, BgaBank *bank, const BgaState *st,
                          const SDL_Rect *area)
{
    /* BGA 由来の描画は表示領域の外へ一切出さない（2026-12-08
     * 本人指摘「プレイ画面の端に BGA の何かが見える」への対応）。
     * 案4のフィット影（pv_draw_fit_shadow）は fit 矩形の外側へ
     * 最大 20px 描くため、fit 矩形が領域の上下端と一致する
     * BGA では影が領域外へはみ出し、画面端に灰色の帯として
     * 見えていた。描画全体を area でクリップする */
    SDL_RenderSetClipRect(pv->ren, area);
    pv->margin_frame++;
    if (pv->margin_mode == 0) {
        bga_render(pv->ren, bank, st, area);
        SDL_RenderSetClipRect(pv->ren, NULL);
        return;
    }
    pv_draw_margin_background(pv, bank, st, area);
    SDL_Rect content;
    if (pv_content_union(bank, st, area, &content)) {
        bga_render(pv->ren, bank, st, &content);
        if (pv->margin_mode == 4) {
            int pid = -1;
            const BgaImage *primary = pv_primary_image(bank, st, &pid);
            if (primary) {
                SDL_Rect fit;
                pv_fit_rect(primary, area, &fit);
                pv_draw_fit_shadow(pv, fit);
            }
        }
    }
    SDL_RenderSetClipRect(pv->ren, NULL);
}

/* 生成映像（ZIDOEIZO）へのミス割り込みレイヤー（2026-12-19
 * 本人指示）: BAD / POOR / EMPTY POOR の判定直後 200ms だけ、
 * 1:1 生成映像の上に同じ比率で割り込み要素を重ねて、BGA 側
 * でもミスが分かるようにする。意匠は本人選定の2案をプレイ
 * 開始時にランダムで選び、そのプレイ中は固定する（判定ごと
 * には変えない。選択は playview_create）:
 *   A=タイポ帯（斜め色帯に POOR / BAD 大文字）
 *   D=警告ストライプ枠（斜線フレーム＋角ラベル）
 * 色は発火時点の生成映像の2色だけを使い、その反転で
 * 構成する完全2値化（2026-12-19 本人要望。警告色の混色や
 * 濃度差は目立ちすぎるため使わない。POOR/BAD の区別は
 * 文字と形状の差のみ）。2色が拾えない場合（ほぼ一色）は
 * 割り込み自体を出さない。表示側の矩形・
 * テキスト描画のみで生成映像の描画スレッド・テキスト面積
 * 予算には触れないため負荷はほぼ増えない。連続ミスでは
 * 最新判定で再発火するだけで、要素数・不透明度に上限が
 * あるため破綻しない。
 * 通常 BGA（土台がライブ注入画像でない）では出さない */

/* --- 割り込み色の生成映像2色への同期 ---
 * zidoeizo は2色パレット＋濃度（要素の不透明度）で描かれ、
 * 色変化は8拍フェードで混ざる。パレット自体を Swift/JS
 * 側から受け渡す代わりに、表示中フレーム（ライブ注入
 * サーフェス）を発火時に1回だけ間引きサンプルして支配色と
 * 第2色を拾う。濃度でブレンド済みの実表示色なので、フェード
 * 中でもその瞬間の濃さに追随し、描画・判定スレッドを
 * 塞がない（約96×96点の走査のみ、発火時のみ） */

static double pv_rgb_lum(const Uint8 c[3])
{
    double v[3];
    for (int i = 0; i < 3; i++) {
        double s = c[i] / 255.0;
        v[i] = s <= 0.03928 ? s / 12.92
                            : pow((s + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

static double pv_rgb_contrast(const Uint8 a[3], const Uint8 b[3])
{
    double x = pv_rgb_lum(a), y = pv_rgb_lum(b);
    if (x < y) { double t = x; x = y; y = t; }
    return (x + 0.05) / (y + 0.05);
}

/* 表示中フレームから支配色（地）と第2色（要素色）を拾う。
 * 4bit/成分のヒストグラムで最頻色と、それから十分離れた
 * 中で最も多い色を選ぶ。2色のコントラストが弱い場合
 * （濃度が薄くほぼ一色、初期の黒フレーム等）は valid=0
 * とし、割り込み自体を出さない（固定色は使わない） */
static void pv_miss_sample_palette(PlayView *pv, const BgaImage *img)
{
    pv->miss_pal_valid = 0;
    if (!img || !img->surf || !img->surf->pixels) return;
    SDL_Surface *s = img->surf;
    if (s->format->BytesPerPixel != 4 || s->w < 8 || s->h < 8)
        return;
    /* 描画スレッド専用の作業域（発火時のみ使う） */
    static int cnt[4096];
    static int sum[4096][3];
    static int touched[4096];
    int nt = 0;
    long total = 0;
    int step_x = s->w > 96 ? s->w / 96 : 1;
    int step_y = s->h > 96 ? s->h / 96 : 1;
    for (int y = 0; y < s->h; y += step_y) {
        const unsigned char *row =
            (const unsigned char *)s->pixels + (size_t)y * s->pitch;
        for (int x = 0; x < s->w; x += step_x) {
            Uint32 px;
            memcpy(&px, row + (size_t)x * 4, 4);
            Uint8 r, g, b, a;
            SDL_GetRGBA(px, s->format, &r, &g, &b, &a);
            if (a < 128) continue;
            int bin = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
            if (cnt[bin] == 0) touched[nt++] = bin;
            cnt[bin]++;
            sum[bin][0] += r;
            sum[bin][1] += g;
            sum[bin][2] += b;
            total++;
        }
    }
    if (total > 0) {
        int bin1 = -1;
        for (int i = 0; i < nt; i++)
            if (bin1 < 0 || cnt[touched[i]] > cnt[bin1])
                bin1 = touched[i];
        Uint8 dom[3], fg[3];
        for (int i = 0; i < 3; i++)
            dom[i] = (Uint8)(sum[bin1][i] / cnt[bin1]);
        /* 第2色: 一定量以上ある中で支配色から最も離れた色。
         * 濃度ブレンドの中間色（面積は大きいが地に近い）では
         * なく、濃度100%の純色を拾うため。まず面積2%以上で
         * 探し、無ければ0.5%以上まで緩める（候補選択と確定
         * 条件のしきい値が食い違うと、ノイズ色が本命を
         * 押しのけて割り込みが不発になるため統一する） */
        int bin2 = -1;
        for (int pass = 0; pass < 2 && bin2 < 0; pass++) {
            long denom = pass == 0 ? 50 : 200;
            double best = 4900.0;   /* 距離70の二乗 */
            for (int i = 0; i < nt; i++) {
                int bin = touched[i];
                if (bin == bin1 || cnt[bin] * denom < total)
                    continue;
                double d2 = 0.0;
                for (int k = 0; k < 3; k++) {
                    double d = sum[bin][k] / (double)cnt[bin] - dom[k];
                    d2 += d * d;
                }
                if (d2 > best) { best = d2; bin2 = bin; }
            }
        }
        if (bin2 >= 0) {
            for (int i = 0; i < 3; i++)
                fg[i] = (Uint8)(sum[bin2][i] / cnt[bin2]);
            if (pv_rgb_contrast(dom, fg) >= 1.7) {
                memcpy(pv->miss_pal_dom, dom, 3);
                memcpy(pv->miss_pal_fg, fg, 3);
                pv->miss_pal_valid = 1;
            }
        }
    }
    for (int i = 0; i < nt; i++) {
        cnt[touched[i]] = 0;
        sum[touched[i]][0] = sum[touched[i]][1] =
            sum[touched[i]][2] = 0;
    }
}

/* 割り込みの配色は生成映像の2色そのものだけ:
 *   dom = 支配色（地）、fg = 第2色（要素色）
 * A案は fg の帯に dom の文字、D案は dom のフレーム地に
 * fg のストライプ、という反転構成にする。警告色の混色・
 * 濃度差・紙色/インク色への補正はしない（完全2値化） */

/* 任意四角形の塗り（斜め帯・斜線ストライプ用）。失敗時は
 * 外接矩形で代用する（要素が消えるよりはましなため） */
static void pv_fill_quad(PlayView *pv, const SDL_FPoint pts[4],
                         Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    SDL_Vertex v[4];
    for (int i = 0; i < 4; i++) {
        v[i].position = pts[i];
        v[i].color = (SDL_Color){ r, g, b, a };
        v[i].tex_coord = (SDL_FPoint){ 0.0f, 0.0f };
    }
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    if (SDL_RenderGeometry(pv->ren, NULL, v, 4, idx, 6) != 0) {
        float x1 = pts[0].x, x2 = pts[0].x;
        float y1 = pts[0].y, y2 = pts[0].y;
        for (int i = 1; i < 4; i++) {
            if (pts[i].x < x1) x1 = pts[i].x;
            if (pts[i].x > x2) x2 = pts[i].x;
            if (pts[i].y < y1) y1 = pts[i].y;
            if (pts[i].y > y2) y2 = pts[i].y;
        }
        fill_rect(pv, (int)x1, (int)y1, (int)(x2 - x1) + 1,
                  (int)(y2 - y1) + 1, r, g, b, a);
    }
}

/* 割り込み文字を中心 (cx, cy) へ target_h の高さで描く。
 * fontjp は pixel_size が 96 で頭打ちのため、96 で焼いた
 * テクスチャを拡大して描く（線形補間は game.c のヒント）。
 * max_w を超える場合は幅に合わせて縮める */
static void pv_miss_draw_word(PlayView *pv, const char *word,
                              double cx, double cy, double target_h,
                              double max_w, double angle_deg,
                              Uint8 r, Uint8 g, Uint8 b, Uint8 alpha)
{
    if (!pv->bold) return;
    int tex_w = 0, tex_h = 0;
    SDL_Texture *tex = fontjp_texture(pv->bold, pv->ren, word, 96,
                                      &tex_w, &tex_h);
    if (!tex || tex_w <= 0 || tex_h <= 0) return;
    double scale = target_h / tex_h;
    if (tex_w * scale > max_w) scale = max_w / tex_w;
    int dw = (int)(tex_w * scale + 0.5);
    int dh = (int)(tex_h * scale + 0.5);
    if (dw < 1 || dh < 1) return;
    SDL_SetTextureColorMod(tex, r, g, b);
    SDL_SetTextureAlphaMod(tex, alpha);
    SDL_Rect dst = { (int)(cx - dw / 2.0), (int)(cy - dh / 2.0),
                     dw, dh };
    SDL_RenderCopyEx(pv->ren, tex, NULL, &dst, angle_deg, NULL,
                     SDL_FLIP_NONE);
    /* fontjp_texture はキャッシュ共有のため mod を戻す */
    SDL_SetTextureColorMod(tex, 255, 255, 255);
    SDL_SetTextureAlphaMod(tex, 255);
}

/* A案: 斜め帯＋文字。帯は要素色 (fg)、文字と下縁の細帯は
 * 支配色 (dom) の反転構成。帯は従来より細く短くして、
 * 映像に溶け込む強さに留める */
static void pv_miss_overlay_a(PlayView *pv, const SDL_Rect *rect,
                              int poor)
{
    const double u = rect->w < rect->h ? rect->w : rect->h;
    const double cx = rect->x + rect->w / 2.0;
    const double cy = rect->y + rect->h / 2.0;
    const double ang = -8.0 * 3.141592653589793 / 180.0;
    const double dx = cos(ang), dy = sin(ang);   /* 帯の長手方向 */
    const double nx = -dy, ny = dx;              /* 下向き法線 */
    const double band_h = u * 0.17;
    const double half_len = rect->w * 0.56;
    const Uint8 *dom = pv->miss_pal_dom;
    const Uint8 *fg = pv->miss_pal_fg;

    /* 細帯（dom）→ 帯（fg）の順に描く。不透明のまま出し入れ
     * する（フェードは中間色になるため使わない） */
    const double stripe_h = u * 0.016;
    for (int pass = 0; pass < 2; pass++) {
        double off = pass == 0 ? band_h / 2.0 + stripe_h / 2.0 : 0.0;
        double hh = (pass == 0 ? stripe_h : band_h) / 2.0;
        double mx = cx + nx * off, my = cy + ny * off;
        SDL_FPoint pts[4] = {
            { (float)(mx - dx * half_len - nx * hh),
              (float)(my - dy * half_len - ny * hh) },
            { (float)(mx + dx * half_len - nx * hh),
              (float)(my + dy * half_len - ny * hh) },
            { (float)(mx + dx * half_len + nx * hh),
              (float)(my + dy * half_len + ny * hh) },
            { (float)(mx - dx * half_len + nx * hh),
              (float)(my - dy * half_len + ny * hh) },
        };
        const Uint8 *c = pass == 0 ? dom : fg;
        pv_fill_quad(pv, pts, c[0], c[1], c[2], 255);
    }

    /* 文字は帯と同じ角度で回して中央に置く（dom 色） */
    pv_miss_draw_word(pv, poor ? "POOR" : "BAD", cx, cy,
                      band_h * 0.85, rect->w * 0.66, -8.0,
                      dom[0], dom[1], dom[2], 255);
}

/* D案: 斜線ストライプのフレーム＋右上の角ラベル。中央を
 * 塞がない。フレーム地は dom、ストライプと内枠・ラベル
 * 文字は fg。POOR は太枠＋内側の fg 枠、BAD は細枠のみ
 * （区別は形状と文字のみ、色は同じ2色） */
static void pv_miss_overlay_d(PlayView *pv, const SDL_Rect *rect,
                              int poor)
{
    const double u = rect->w < rect->h ? rect->w : rect->h;
    const Uint8 *dom = pv->miss_pal_dom;
    const Uint8 *fg = pv->miss_pal_fg;
    int fw = (int)(u * (poor ? 0.055 : 0.032));
    if (fw < 3) fw = 3;
    if (fw * 2 >= rect->w || fw * 2 >= rect->h) return;

    /* フレーム4辺。まず dom を敷き、辺ごとにクリップして
     * 45度の fg ストライプを重ねる */
    SDL_Rect bars[4] = {
        { rect->x, rect->y, rect->w, fw },
        { rect->x, rect->y + rect->h - fw, rect->w, fw },
        { rect->x, rect->y + fw, fw, rect->h - fw * 2 },
        { rect->x + rect->w - fw, rect->y + fw, fw,
          rect->h - fw * 2 },
    };
    const double period = u * 0.08;
    const double stripe_w = period / 2.0;
    for (int i = 0; i < 4; i++)
        fill_rect(pv, bars[i].x, bars[i].y, bars[i].w, bars[i].h,
                  dom[0], dom[1], dom[2], 255);
    for (int i = 0; i < 4; i++) {
        SDL_RenderSetClipRect(pv->ren, &bars[i]);
        for (double s = rect->x - rect->h; s < rect->x + rect->w;
             s += period) {
            SDL_FPoint pts[4] = {
                { (float)s, (float)rect->y },
                { (float)(s + stripe_w), (float)rect->y },
                { (float)(s + stripe_w + rect->h),
                  (float)(rect->y + rect->h) },
                { (float)(s + rect->h),
                  (float)(rect->y + rect->h) },
            };
            pv_fill_quad(pv, pts, fg[0], fg[1], fg[2], 255);
        }
    }
    SDL_RenderSetClipRect(pv->ren, rect);

    /* POOR のみ内側の fg 枠 */
    if (poor) {
        int inset = fw + (int)(u * 0.018);
        int th = (int)(u * 0.009);
        if (th < 2) th = 2;
        int x = rect->x + inset, y = rect->y + inset;
        int w = rect->w - inset * 2, h = rect->h - inset * 2;
        if (w > th * 2 && h > th * 2) {
            fill_rect(pv, x, y, w, th, fg[0], fg[1], fg[2], 255);
            fill_rect(pv, x, y + h - th, w, th,
                      fg[0], fg[1], fg[2], 255);
            fill_rect(pv, x, y + th, th, h - th * 2,
                      fg[0], fg[1], fg[2], 255);
            fill_rect(pv, x + w - th, y + th, th, h - th * 2,
                      fg[0], fg[1], fg[2], 255);
        }
    }

    /* 角ラベル: dom 地に fg 文字 */
    int box_w = (int)(u * 0.22), box_h = (int)(u * 0.09);
    int box_x = rect->x + rect->w - (int)(u * 0.09) - box_w;
    int box_y = rect->y + (int)(u * 0.11);
    fill_rect(pv, box_x, box_y, box_w, box_h,
              dom[0], dom[1], dom[2], 255);
    pv_miss_draw_word(pv, poor ? "POOR" : "BAD",
                      box_x + box_w / 2.0, box_y + box_h / 2.0,
                      box_h * 0.85, box_w * 0.9, 0.0,
                      fg[0], fg[1], fg[2], 255);
}

static void pv_genbga_miss_overlay(PlayView *pv, BgaBank *bank,
                                   const BgaState *st,
                                   const SDL_Rect *area,
                                   const Judge *jg, double pos)
{
    if (!bank || !jg || !area) return;
    if (area->w <= 0 || area->h <= 0) return;
    /* ミスカウントの増加で発火を検出し、描画側の譜面位置で
     * 計時する（判定オフセットで発火がずれない。リワインド
     * でカウントが減ったら状態を戻す） */
    int miss_total = jg->count[JUDGE_BAD] + jg->count[JUDGE_POOR]
                   + jg->count[JUDGE_EMPTY_POOR];
    if (miss_total != pv->miss_seen_count) {
        if (miss_total > pv->miss_seen_count) {
            /* 同一描画間隔で GOOD 等が後続しても発火漏れしない
             * よう、種別は BAD カウントの増加有無で決める */
            pv->miss_kind = jg->count[JUDGE_BAD] > pv->miss_seen_bad
                ? JUDGE_BAD : JUDGE_POOR;
            pv->miss_start_pos = pos;
            /* 発火時点の表示フレームから2色を拾い、200ms の
             * 表示中は固定する（色変化フェードの途中で色が
             * 泳がない。連続ミスではその都度拾い直す） */
            const BgaImage *live = pv_primary_image(bank, st, NULL);
            if (live && live->is_live)
                pv_miss_sample_palette(pv, live);
            else
                pv->miss_pal_valid = 0;
        } else {
            pv->miss_kind = -1;
        }
        pv->miss_seen_count = miss_total;
        pv->miss_seen_bad = jg->count[JUDGE_BAD];
    }
    if (pv->miss_kind < 0) return;
    double age = pos - pv->miss_start_pos;
    if (age < 0.0 || age >= 200.0) return;
    const BgaImage *primary = pv_primary_image(bank, st, NULL);
    if (!primary || !primary->is_live) return;

    /* 割り込みはパネル全体ではなく 1:1 映像そのものの上に
     * 同じ比率で重ねる（余白のぼかし帯には掛けない） */
    SDL_Rect rect;
    pv_fit_rect(primary, area, &rect);
    if (rect.w <= 0 || rect.h <= 0) return;

    /* 2色が拾えていない（ほぼ一色）場合は出さない。
     * 不透明のまま 200ms 出して消す（フェードは中間色に
     * なるため使わず、zidoeizo の切り替えに寄せる） */
    if (!pv->miss_pal_valid) return;
    int poor = pv->miss_kind != JUDGE_BAD;
    SDL_RenderSetClipRect(pv->ren, &rect);
    if (pv->miss_style == 1)
        pv_miss_overlay_d(pv, &rect, poor);
    else
        pv_miss_overlay_a(pv, &rect, poor);
    SDL_RenderSetClipRect(pv->ren, NULL);
}

/* 現在の小節番号（0 始まり）。measure_start_ms は昇順前提 */
static int pv_current_measure(const BmsChart *c, double pos)
{
    int m = 0;
    for (int i = 0; i < c->measure_count; i++) {
        if (c->measure_start_ms[i] <= pos) m = i;
        else break;
    }
    return m;
}

/* ---------------- 1:1 BGA レイアウト（案W修正版） ----------------
 * 2026-12-11 本人採用。5/7keys で土台 BGA がほぼ正方形のとき
 * （5keys は 2026-12-12 本人指示で追加）、BGA を 914x914 へ
 * 拡大し、曲情報はフッターへ統合する。右パネルはゲージ右端
 * ＋40 から右マージン 1860 まで（7keys: 648..1860 で左右
 * ぼかし余白 149px ずつ、5keys: レーン総幅 378 のため
 * 540..1860 で左右 203px ずつ。BGA 自体はどちらも 914）。
 * PGREAT〜POOR の判定カウントは右ぼかし帯の右下へ縦配置し、
 * 背景輝度に応じて文字色を連続補間する（スクリムは
 * 2026-12-12 本人指示で撤廃）。譜面側は従来レイアウトの
 * まま。16:9 等の従来レイアウトは変更しない。9keys（PMS）と
 * DP（10/14）は対象外（DP はレーンが広く右パネル幅が
 * 大きく変わるため） */

int playview_square_bga_layout(const BmsChart *c, const BgaBank *bank,
                               int *out_w, int *out_h)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!c || !bank || (c->key_mode != 5 && c->key_mode != 7))
        return 0;
    /* 土台レイヤーの代表画像 = 最初の土台イベントで読み込めた
     * もの。譜面内で比率が混在しても演奏中に枠を切り替えない */
    for (int i = 0; i < c->bga_count; i++) {
        const BmsBgaEvent *e = &c->bga[i];
        if (e->kind != BMS_BGA_BASE) continue;
        int id = e->bmp;
        if (id < 0 || id >= BMS_MAX_DEFS || !bank->loaded[id]) continue;
        const BgaImage *img = &bank->images[id];
        int w = img->src_w > 0 ? img->src_w : img->w;
        int h = img->src_h > 0 ? img->src_h : img->h;
        if (w <= 0 || h <= 0) continue;
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        double aspect = (double)w / (double)h;
        return aspect >= 0.9 && aspect <= 1.1;
    }
    return 0;
}

/* 判定カウント背後の背景輝度（0..255）。ぼかし拡散モード
 * では、描画済みの ambient 縮小画像のうちカウント矩形
 * （x=1729..1842 / y=566..926）に対応する部分の平均輝度を
 * 使う。右パネル（area）は 5keys と 7keys で左端・幅が
 * 違うため、area 基準で換算する。画面の読み戻しはせず、
 * 縮小画像の該当画素（約150画素）を読むだけなので
 * 毎フレームでも軽い。ambient が無い／他モードのときは
 * モードごとの地色から決める（オレンジ単色・柑橘グラデは
 * 明るい地、外観追従はライト=白/ダーク=黒、従来モードは
 * 映像が全面に伸びるため暗い地として扱う） */
static double pv_square_counts_bg_lum(PlayView *pv,
                                      const SDL_Rect *area)
{
    if (pv->margin_mode != 4) {
        if (pv->margin_mode == 0) return 0.0;
        if (pv->margin_mode == 3) return pv->dark_mode ? 0.0 : 255.0;
        return 200.0;
    }
    if (!pv->ambient_valid || pv->ambient_w <= 0 || pv->ambient_h <= 0)
        return 0.0;
    const double ax = area->x, ay = area->y;
    const double aw = area->w, ah = area->h;
    int x0 = (int)((1729.0 - ax) / aw * pv->ambient_w);
    int x1 = (int)((1842.0 - ax) / aw * pv->ambient_w);
    int y0 = (int)((566.0 - ay) / ah * pv->ambient_h);
    int y1 = (int)((926.0 - ay) / ah * pv->ambient_h);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > pv->ambient_w) x1 = pv->ambient_w;
    if (y1 > pv->ambient_h) y1 = pv->ambient_h;
    double sum = 0.0;
    int n = 0;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            const unsigned char *q =
                pv->ambient_px + ((size_t)y * pv->ambient_w + x) * 4;
            sum += 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2];
            n++;
        }
    }
    return n > 0 ? sum / n : 0.0;
}

/* 判定カウント縦配置（右ぼかし帯の右下。帯は 7keys で
 * 1711..1860、5keys で 1657..1860。カウント矩形は右端
 * 基準で両者共通）。
 * ラベル17px / 数値30px bold の2段組み x 5行、pitch72、
 * 下端926。数値は等幅描画で右揃えし、値が変わっても
 * 桁位置が動かないようにする。
 * グラデーションスクリムは撤廃し（2026-12-12 本人指示）、
 * 代わりに背後の背景輝度に応じて文字色を連続補間する
 * （同日、2値切替から滑らかな補間へ）。平滑化した輝度を
 * 中心128・幅14のシグモイドに通してブレンド率とし、明地用
 * の濃色系と暗地用の明色系を混ぜる。線形補間だと中間輝度
 * で文字と背景が同化する時間が長くなるため、シグモイドで
 * 中心付近だけ速く横切り、両端では色をほぼ固定する。
 * 従来フッターの判定カウントは判定種別で色分けせず
 * ラベル=muted／数値=ink なので、ここでもその階層を保つ。
 * 色はテクスチャのカラーモジュレーションで付くため、
 * 毎フレーム変えても文字テクスチャの再生成は起きない */
static void pv_draw_square_counts(PlayView *pv, Judge *jg,
                                  const SDL_Rect *area)
{
    static const char *labels[5] = {
        "PGREAT", "GREAT", "GOOD", "BAD", "POOR"
    };
    const int x0 = 1729, x1 = 1842, pitch = 72, top = 566;
    double lum = pv_square_counts_bg_lum(pv, area);
    if (pv->counts_lum_smooth < 0.0)
        pv->counts_lum_smooth = lum;
    else
        pv->counts_lum_smooth += (lum - pv->counts_lum_smooth) * 0.12;
    /* ブレンド率 t: 0=明色文字（暗地）/ 1=濃色文字（明地） */
    const double t = 1.0 / (1.0 + exp(-(pv->counts_lum_smooth - 128.0)
                                      / 14.0));
    const Uint8 lab_r = (Uint8)(222.0 + (90.0 - 222.0) * t + 0.5);
    const Uint8 lab_g = (Uint8)(216.0 + (85.0 - 216.0) * t + 0.5);
    const Uint8 lab_b = (Uint8)(208.0 + (80.0 - 208.0) * t + 0.5);
    const Uint8 val_r = (Uint8)(255.0 + (26.0 - 255.0) * t + 0.5);
    const Uint8 val_g = (Uint8)(255.0 + (21.0 - 255.0) * t + 0.5);
    const Uint8 val_b = (Uint8)(255.0 + (18.0 - 255.0) * t + 0.5);
    for (int i = 0; i < 5; i++) {
        int y = top + i * pitch;
        if (pv->font)
            fontjp_draw(pv->font, pv->ren, x0, y, labels[i], 17,
                        lab_r, lab_g, lab_b);
        if (pv->bold) {
            char buf[32];
            snprintf(buf, sizeof buf, "%d", jg->count[i]);
            int w = pv_tab_width(pv->bold, buf, 30);
            pv_draw_tab(pv->bold, pv->ren, x1 - w, y + 21, buf, 30,
                        val_r, val_g, val_b);
        }
        if (i < 4)
            fill_rect(pv, x0, y + pitch - 10, x1 - x0, 1,
                      val_r, val_g, val_b, 70);
    }
}

/* max_w に収まるまでサイズを落として描く（下限でも入らなければ
 * fontjp_draw_fit で切り詰める）。長い曲名が右情報域へ
 * 食い込まないための対策 */
static void pv_draw_fit_shrink(FontJp *f, SDL_Renderer *ren,
                               int x, int y, int max_w, const char *s,
                               int size, int min_size,
                               Uint8 r, Uint8 g, Uint8 b)
{
    if (!f || !s || !s[0] || max_w <= 0) return;
    while (size > min_size && fontjp_text_width(f, s, size) > max_w)
        size -= 2;
    fontjp_draw_fit(f, ren, x, y, max_w, s, size, r, g, b);
}

/* 1:1 レイアウトのフッター（2026-12-12 本人指示で再整理）:
 * 左は BPM（旧 TIME ラベルの位置）＋進行バー＋経過/総時間、
 * 中央左に曲名44px＋アーティスト24px（左端は BGA パネル
 * 左端。5keys 540 / 7keys 648）、右情報は
 * ジャンル名のみ（右端1660、アーティスト行に右揃え）、
 * 右端 SCORE（1860）。罫線はコンテンツ辺 60..1860（y=954）。
 * モード・難易度と NOTES は 2026-12-12 本人指示で表示を
 * 撤廃した（16:9 側も同様）。演奏時間は左の経過/総時間に
 * 含まれる。
 *
 * デザイン精査（2026-12-12）で揃えたグリッド:
 *   文字サイズ階層は 44（曲名/SCORE値）/ 24（アーティスト）/
 *   20（メタ: BPM・経過時間・ジャンル・MEASURE行）/
 *   17（SCOREラベル・判定カウントのラベル）に統一。
 *   従来は経過時間19px・アーティスト22pxが階層から外れ、
 *   フッター各要素の下端が 1038〜1056 とばらついていた。
 *   上段（BPM / SCOREラベル）はベースラインを揃え
 *   （20px上端970 / 17px上端973）、下段（経過時間20px上端
 *   1027 / アーティスト24px上端1024 / ジャンル20px上端1027）
 *   もベースラインを揃える。進行バーは BPM 行と経過時間行の
 *   間の中央（y=1004、高さ8）。曲名の最大幅は固定760pxを
 *   やめ、SCORE列の左端（右情報の右端1660）から決める */
static void pv_draw_square_footer(PlayView *pv, const BmsChart *c,
                                  Judge *jg, double pos,
                                  const char *title_u8,
                                  const char *artist_u8,
                                  const char *genre_u8,
                                  int panel_x)
{
    FontJp *g_font = pv->font, *g_bold = pv->bold;
    SDL_Renderer *g_ren = pv->ren;
    char buf[2048];
    fill_rect(pv, 60, 954, 1800, 1,
              pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);

    /* 左: BPM（旧 TIME ラベルの位置。TIME の文言は削除し、
     * 進行バーと経過/総時間で時間情報は残る） */
    if (g_font) {
        snprintf(buf, sizeof buf, "BPM %.0f", bms_bpm_at(c, pos));
        pv_draw_tab(g_font, g_ren, 60, 970, buf, 20, COL_MUTED);
    }
    double prog = c->duration_ms > 0 ? pos / c->duration_ms : 0.0;
    if (prog < 0) prog = 0;
    if (prog > 1) prog = 1;
    /* 進行バーは曲名左端（パネル左端）の手前で終わる。
     * 7keys は従来どおり 60..608（幅548）、5keys は
     * パネル左端540に合わせて 60..500（幅440）に短くなる
     * （2026-12-12 本人指示: バーは短くなってもよい） */
    const int bar_w = panel_x - 40 - 60;
    fill_rect(pv, 60, 1004, bar_w, 8,
              pv->pal_timebar[0], pv->pal_timebar[1], pv->pal_timebar[2],
              255);
    fill_rect(pv, 60, 1004, (int)(bar_w * prog), 8, COL_ORANGE, 255);
    int mm = (int)(pos / 60000), ss = (int)(pos / 1000) % 60;
    int dm = (int)(c->duration_ms / 60000);
    int ds = (int)(c->duration_ms / 1000) % 60;
    if (mm < 0) { mm = 0; ss = 0; }
    snprintf(buf, sizeof buf, "%d:%02d / %d:%02d", mm, ss, dm, ds);
    if (g_font) pv_draw_tab(g_font, g_ren, 60, 1027, buf, 20, COL_MUTED);

    /* 譜面下のスペース（キーキャップ下端 y=892 〜 フッター
     * 罫線 y=954）の帯: 左詰めで MEASURE のみ（モード・
     * 難易度と NOTES は 2026-12-12 本人指示で撤廃）。
     * 左端はレーン左端 x=60 基準で、下の BPM とも揃う。
     * 縦は帯の中央（20px 文字の上端 y=912） */
    if (g_font) {
        snprintf(buf, sizeof buf, "MEASURE %03d / %03d",
                 pv_current_measure(c, pos) + 1, c->measure_count);
        pv_draw_tab(g_font, g_ren, 60, 912, buf, 20, COL_MUTED);
    }

    /* 右情報はジャンル名のみ。アーティスト行に右揃え
     * （右端1660は SCORE 列との間隔を保つ従来の辺）。
     * 先に幅を測り、アーティストの最大幅をジャンルの左端
     * から決める */
    int genre_left = 1660;
    if (g_font && genre_u8[0]) {
        genre_left = 1660 - fontjp_text_width(g_font, genre_u8, 20);
        fontjp_draw(g_font, g_ren, genre_left, 1027, genre_u8, 20,
                    COL_MUTED);
    }

    /* 中央左: 曲名＋アーティスト。左端は BGA パネル左端に
     * 合わせる（2026-12-12 本人指示。5keys は540、7keys は
     * 648）。曲名は SCORE 列（右端1660）まで、アーティスト
     * はジャンルと重ならない幅まで */
    pv_draw_fit_shrink(g_bold, g_ren, panel_x, 966,
                       1660 - panel_x - 24,
                       title_u8, 44, 24, COL_INK);
    pv_draw_fit_shrink(g_font, g_ren, panel_x, 1024,
                       genre_left - panel_x - 24, artist_u8,
                       24, 16, COL_INK);

    /* 右端: SCORE（ラベルは BPM 行とベースラインを揃える） */
    if (g_font) {
        int w = fontjp_text_width(g_font, "SCORE", 17);
        fontjp_draw(g_font, g_ren, 1860 - w, 973, "SCORE", 17, COL_MUTED);
    }
    if (g_bold) {
        snprintf(buf, sizeof buf, "%d", judge_score(jg));
        int w = pv_tab_width(g_bold, buf, 44);
        pv_draw_tab(g_bold, g_ren, 1860 - w, 1000, buf, 44, COL_INK);
    }
}

/* ---------------- 生成・破棄 ---------------- */

PlayView *playview_create(SDL_Renderer *ren)
{
    PlayView *pv = calloc(1, sizeof(PlayView));
    if (!pv) return NULL;
    pv->ren = ren;
    pv->margin_mode = 4;
    pv->header_mode = 1;
    pv->show_fast_slow = 1;   /* config の既定（ON）に合わせる */
    pv->miss_kind = -1;
    /* ミス割り込みの意匠（A/D）をプレイ開始時にランダム決定
     * する。PlayView は game_begin_load ごとに生成されるため
     * ここで選べばプレイ中は固定になる。生成カウンタを混ぜ、
     * 短時間に連続生成されても偏らないようにする */
    {
        static unsigned int s_miss_style_counter;
        unsigned long long t = SDL_GetPerformanceCounter();
        unsigned int h = (unsigned int)(t ^ (t >> 32))
            + (++s_miss_style_counter) * 2654435761u
            + SDL_GetTicks() * 97u;
        pv->miss_style = (int)((h >> 16) & 1u);
    }
    pv->counts_lum_smooth = -1.0;
    pv->ambient_src_id = -1;
    pv->ambient_src_since = -1.0;

    char path[1024];
    if (fontpath_find(0, path, sizeof path)) pv->font = fontjp_load(path);
    if (fontpath_find(1, path, sizeof path)) pv->bold = fontjp_load(path);
    if (!pv->bold) pv->bold = pv->font;

    Config cfg;
    config_defaults(&cfg);
    playview_set_key_config(pv, &cfg);
    pv->fx_key_mode = -1;
    playview_set_dark_mode(pv, 0);
    return pv;
}

/* ---------------- ロード中画面 ---------------- */

/* game_start の同期ロード中に表示する進捗画面。選曲画面の
 * 生成中ステータス帯（GenerationStatusBar）と同じ意匠言語:
 * パレット背景、中央に曲名（太字）／アーティスト／工程名、
 * その下にトラック＋オレンジ進捗のバーと件数・パーセント。
 * total <= 0 は進捗が数値で取れない工程で、バーは枠のみ */
void playview_draw_loading(PlayView *pv, const BmsChart *c,
                           const char *stage, int done, int total)
{
    if (!pv || !pv->ren) return;
    SDL_Renderer *ren = pv->ren;

    /* レターボックス帯ごとパレット背景でクリアする
     * （game_tick の全体クリアと同じ作法） */
    SDL_RenderSetLogicalSize(ren, 0, 0);
    SDL_SetRenderDrawColor(ren, pv->pal_bg[0], pv->pal_bg[1],
                           pv->pal_bg[2], 255);
    SDL_RenderClear(ren);
    SDL_RenderSetLogicalSize(ren, W, H);
    fill_rect(pv, 0, 0, W, H, pv->pal_bg[0], pv->pal_bg[1],
              pv->pal_bg[2], 255);

    char title_u8[BMS_TEXT_LEN * 3], artist_u8[BMS_TEXT_LEN * 3];
    title_u8[0] = artist_u8[0] = '\0';
    if (c) {
        text_to_utf8(c->title, title_u8, sizeof title_u8);
        text_to_utf8(c->artist, artist_u8, sizeof artist_u8);
    }

    const int cx = W / 2;
    if (pv->bold && title_u8[0]) {
        int tw = fontjp_text_width(pv->bold, title_u8, 46);
        if (tw <= 1240)
            fontjp_draw(pv->bold, ren, cx - tw / 2, 428, title_u8, 46,
                        COL_INK);
        else
            fontjp_draw_fit(pv->bold, ren, cx - 620, 428, 1240,
                            title_u8, 46, COL_INK);
    }
    if (pv->font && artist_u8[0]) {
        int tw = fontjp_text_width(pv->font, artist_u8, 24);
        if (tw <= 1240)
            fontjp_draw(pv->font, ren, cx - tw / 2, 492, artist_u8, 24,
                        COL_MUTED);
        else
            fontjp_draw_fit(pv->font, ren, cx - 620, 492, 1240,
                            artist_u8, 24, COL_MUTED);
    }
    if (pv->font && stage && stage[0]) {
        int tw = fontjp_text_width(pv->font, stage, 22);
        fontjp_draw(pv->font, ren, cx - tw / 2, 572, stage, 22,
                    COL_MUTED);
    }

    /* バー: トラックは背景と文字色の中間（両モードで見える）、
     * 進捗はアクセントのオレンジ（ステータス帯と同一） */
    const int bar_w = 560, bar_h = 10, bar_x = cx - bar_w / 2;
    const int bar_y = 622;
    Uint8 tr = (Uint8)((pv->pal_bg[0] * 3 + pv->pal_ink[0]) / 4);
    Uint8 tg = (Uint8)((pv->pal_bg[1] * 3 + pv->pal_ink[1]) / 4);
    Uint8 tb = (Uint8)((pv->pal_bg[2] * 3 + pv->pal_ink[2]) / 4);
    fill_rect(pv, bar_x, bar_y, bar_w, bar_h, tr, tg, tb, 255);
    if (total > 0) {
        if (done < 0) done = 0;
        if (done > total) done = total;
        int fw = (int)((double)bar_w * done / total);
        if (fw > 0)
            fill_rect(pv, bar_x, bar_y, fw, bar_h, COL_ORANGE, 255);
        if (pv->font) {
            char buf[64];
            snprintf(buf, sizeof buf, "%d / %d  (%d%%)", done, total,
                     (int)((double)done * 100.0 / total + 0.5));
            int tw = pv_tab_width(pv->font, buf, 20);
            pv_draw_tab(pv->font, ren, cx - tw / 2, bar_y + 26, buf, 20,
                        COL_MUTED);
        }
    }
    SDL_RenderPresent(ren);
}

/* ダークモード（アプリの外観設定 dark_mode と連動。2026-12-07
 * 本人指示）。パレットを一括で差し替える。ライト側の値は従来の
 * ハードコード値そのもの（回帰なし）。ダーク側は Juice 系の
 * 暗色（背景 #12100E 相当の暖色ダーク）に、文字は 4.5:1 以上を
 * 確保する明度で組む。黒鍵ノートは本家準拠の青（Miyoo版 FUEKEY
 * の NOTE_BLUE (100,168,255) #64A8FF、2026-12-07 本人が案1を
 * 採用）。黒鍵 LN 本体は同系の濃色 (114,145,200)。
 * ライト側のノート色は 2026-12-09 の本人指示で変更: 白鍵ノート
 * は白→黒（インク (26,21,18)）、黒鍵ノートは濃灰→ダークと
 * 同じ青 (100,168,255)。LN も同系に追従させ、白鍵 LN は
 * 本体 (43,40,38)＋レール (122,118,113) の黒基調、黒鍵 LN
 * 本体はダークと同じ (114,145,200) とした。それ以外のライト
 * 値は従来どおり */
void playview_set_dark_mode(PlayView *pv, int dark)
{
    if (!pv) return;
    pv->dark_mode = dark ? 1 : 0;
    static const Uint8 PAL[2][17][3] = {
        {   /* ライト */
            {255,255,255}, {26,21,18}, {122,118,113},
            {255,255,255}, {242,242,244}, {255,241,230},
            {224,224,224}, {210,208,205}, {247,247,247},
            {240,239,238}, {238,237,236}, {26,21,18},
            {100,168,255}, {43,40,38}, {122,118,113}, {114,145,200},
            {255,255,255}
        },
        {   /* ダーク */
            {16,15,14}, {238,234,229}, {166,160,152},
            {27,26,25}, {40,39,38}, {66,45,29},
            {74,70,66}, {86,82,78}, {36,34,32},
            {42,40,38}, {46,44,42}, {242,240,237},
            {100,168,255}, {98,93,86}, {150,144,136}, {114,145,200},
            {0,0,0}
        }
    };
    const Uint8 (*p)[3] = PAL[pv->dark_mode];
    memcpy(pv->pal_bg, p[0], 3);
    memcpy(pv->pal_ink, p[1], 3);
    memcpy(pv->pal_muted, p[2], 3);
    memcpy(pv->pal_lane_white, p[3], 3);
    memcpy(pv->pal_lane_black, p[4], 3);
    memcpy(pv->pal_lane_scratch, p[5], 3);
    memcpy(pv->pal_line, p[6], 3);
    memcpy(pv->pal_measure, p[7], 3);
    memcpy(pv->pal_keycap, p[8], 3);
    memcpy(pv->pal_gauge_bg, p[9], 3);
    memcpy(pv->pal_timebar, p[10], 3);
    memcpy(pv->pal_note_white, p[11], 3);
    memcpy(pv->pal_note_black, p[12], 3);
    memcpy(pv->pal_ln_wbody, p[13], 3);
    memcpy(pv->pal_ln_wrail, p[14], 3);
    memcpy(pv->pal_ln_bbody, p[15], 3);
    memcpy(pv->pal_pause, p[16], 3);
    pv->pal_pause[3] = pv->dark_mode ? 170 : 140;
    /* ヒット演出の判定色表も同じモードへ同期させる */
    fx_set_dark_mode(&pv->fx, pv->dark_mode);
}

void playview_set_judge_y_offset(PlayView *pv, int offset_px)
{
    if (!pv) return;
    if (offset_px < -120) offset_px = -120;
    if (offset_px > 120) offset_px = 120;
    pv->judge_y_offset = offset_px;
}

int playview_judge_y_offset(const PlayView *pv)
{
    return pv ? pv->judge_y_offset : 0;
}

void playview_set_show_fast_slow(PlayView *pv, int on)
{
    if (!pv) return;
    pv->show_fast_slow = on ? 1 : 0;
}

int playview_show_fast_slow(const PlayView *pv)
{
    return pv ? pv->show_fast_slow : 1;
}

/* トースト表示（HS変更・オートプレイ切替のフィードバック）。
 * now_ms は譜面位置で、表示は 1.2 秒間（ポーズ中は譜面位置が
 * 止まるため表示も止まる） */
void playview_toast(PlayView *pv, const char *text, double now_ms)
{
    if (!pv || !text || !text[0]) return;
    snprintf(pv->toast, sizeof pv->toast, "%s", text);
    pv->toast_until_ms = now_ms + 1200.0;
}

/* ノートヒット演出の駆動（judge の on_judge から game.c 経由で
 * 呼ばれる）。レイアウト未確定（初回描画前）は捨てる */
void playview_fx_hit(PlayView *pv, int lane, int kind)
{
    if (!pv || pv->fx_key_mode < 0) return;
    fx_hit(&pv->fx, lane, kind);
}

void playview_fx_clear(PlayView *pv)
{
    if (!pv) return;
    fx_clear(&pv->fx);
    pv->miss_kind = -1;   /* ミス割り込みも消す（再通過で再出現させない） */
}

/* ミス割り込みレイヤーの意匠（0=A タイポ帯 / 1=D 警告
 * ストライプ枠）。通常は playview_create がプレイ開始時に
 * ランダムで決めるため、これはテスト等の直接指定用 */
void playview_set_miss_style(PlayView *pv, int style)
{
    if (!pv) return;
    pv->miss_style = style ? 1 : 0;
}

int playview_miss_style(const PlayView *pv)
{
    return pv ? pv->miss_style : 0;
}

int playview_dark_mode(const PlayView *pv)
{
    return pv ? pv->dark_mode : 0;
}

void playview_set_key_config(PlayView *pv, const Config *cfg)
{
    if (!pv || !cfg) return;
    /* スクラッチ位置が変わるとレーン中心が変わるため、fx の
     * 初期化済みフラグを落として次回描画で fx_init し直す */
    if (pv->scratch_pos_5 != (cfg->scratch_pos_5 ? 1 : 0) ||
        pv->scratch_pos_7 != (cfg->scratch_pos_7 ? 1 : 0))
        pv->fx_key_mode = -1;
    pv->scratch_pos_5 = cfg->scratch_pos_5 ? 1 : 0;
    pv->scratch_pos_7 = cfg->scratch_pos_7 ? 1 : 0;
    for (int m = 0; m < CONFIG_KEY_MODE_COUNT; m++)
        for (int l = 0; l < CONFIG_KEY_LANES; l++)
            keycfg_display_label(cfg->key_bind[m][l], pv->key_label[m][l],
                                 CONFIG_KEY_NAME_LEN);
}

void playview_set_scratch_pos(PlayView *pv, int key_mode, int right)
{
    if (!pv) return;
    int v = right ? 1 : 0;
    if (key_mode == 5 && pv->scratch_pos_5 != v) {
        pv->scratch_pos_5 = v;
        pv->fx_key_mode = -1;
    } else if (key_mode == 7 && pv->scratch_pos_7 != v) {
        pv->scratch_pos_7 = v;
        pv->fx_key_mode = -1;
    }
    /* 5/7keys 以外は対象外（無視する） */
}

int playview_scratch_pos(const PlayView *pv, int key_mode)
{
    if (!pv) return 0;
    if (key_mode == 5) return pv->scratch_pos_5 ? 1 : 0;
    if (key_mode == 7) return pv->scratch_pos_7 ? 1 : 0;
    return 0;
}

void playview_destroy(PlayView *pv)
{
    if (!pv) return;
    if (pv->ambient_tex) SDL_DestroyTexture(pv->ambient_tex);
    if (pv->bold && pv->bold != pv->font) fontjp_free(pv->bold);
    if (pv->font) fontjp_free(pv->font);
    free(pv);
}

void playview_set_margin_mode(PlayView *pv, int mode)
{
    if (!pv) return;
    pv->margin_mode = (mode >= 0 && mode <= 4) ? mode : 4;
}

int playview_margin_mode(const PlayView *pv)
{
    return pv ? pv->margin_mode : 4;
}

void playview_set_header_mode(PlayView *pv, int mode)
{
    if (!pv) return;
    pv->header_mode = mode == 0 ? 0 : 1;
}

int playview_header_mode(const PlayView *pv)
{
    return pv ? pv->header_mode : 1;
}

/* ---------------- 1フレーム描画 ---------------- */

void playview_draw(PlayView *pv, const BmsChart *c, Judge *jg, Player *pl,
                   BgaBank *bank, double pos, double last_poor_ms,
                   double hispeed, int paused)
{
    SDL_Renderer *g_ren = pv->ren;
    FontJp *g_font = pv->font, *g_bold = pv->bold;

    char title_u8[BMS_TEXT_LEN * 3], artist_u8[BMS_TEXT_LEN * 3],
         genre_u8[BMS_TEXT_LEN * 3];
    /* UTF-8 で書かれた譜面も実在するため自動判定で変換する
     * （無条件の SJIS 変換は UTF-8 の文字列を化けさせる） */
    text_to_utf8(c->title, title_u8, sizeof title_u8);
    text_to_utf8(c->artist, artist_u8, sizeof artist_u8);
    text_to_utf8(c->genre, genre_u8, sizeof genre_u8);

    fill_rect(pv, 0, 0, W, H, pv->pal_bg[0], pv->pal_bg[1], pv->pal_bg[2], 255);

    /* 1:1 BGA レイアウト（案W修正版）か。代表画像で判定する
     * ため演奏中に切り替わらない。右パネル左端はゲージ位置
     * から決まるため 5keys（レーン総幅 378）と 7keys（486）
     * で異なるが、BGA 914x914 と右端基準の判定カウント・
     * フッター座標は共通 */
    const int square = playview_square_bga_layout(c, bank, NULL, NULL);
    /* 譜面側（レーン・ゲージ・判定・コンボ・キーキャップ）は
     * 1:1 レイアウトでも従来どおり。案I由来の白レーンパネルは
     * 2026-12-12 の本人指摘で撤去した */

    /* ヘッダーレス化（本人指示 2026-12-06）: 上部ヘッダーバー
     * （ロゴ／曲名／ジャンル／キーモード／SP Lv）は描かない。
     * 曲情報は BGA 下のタイトルブロックへ一本化する（後段）。
     * キーモード・難易度と NOTES は 2026-12-12 本人指示で
     * 表示を撤廃したため、旧 header_mode 設定（A/B）は
     * 意味を失い、設定 UI も撤去した（config キーは互換の
     * ため残置）。ヘッダーが無くなった分、レーンと BGA は
     * 上端マージン 36 まで詰める（従来 lane_y=96） */

    /* レーン（キー数別レイアウト） */
    const int lane_x = 60, lane_y = 36, lane_h = HS_LANE_HEIGHT_PX,
              judge_y = lane_y + lane_h;
    LaneLayout L;
    layout_build(c->key_mode, lane_x,
                 pv_scratch_right(pv, c->key_mode), &L);
    const int lane_w_total = L.total_w;
    int key_mi = config_key_mode_index(c->key_mode);
    if (key_mi < 0) key_mi = config_key_mode_index(7);
    for (int i = 0; i < L.ncols; i++) {
        const LaneCol *col = &L.cols[i];
        if (col->kind == COL_SCRATCH)
            fill_rect(pv, col->x, lane_y, col->w, lane_h, pv->pal_lane_scratch[0], pv->pal_lane_scratch[1], pv->pal_lane_scratch[2], 255);
        else if (col->kind == COL_BLACK)
            fill_rect(pv, col->x, lane_y, col->w, lane_h, pv->pal_lane_black[0], pv->pal_lane_black[1], pv->pal_lane_black[2], 255);
        else if (col->kind == COL_PMS) {
            const int *pc = PMS_COL[col->pms];
            fill_rect(pv, col->x, lane_y, col->w, lane_h,
                      (Uint8)(pc[0] * 0.18 + pv->pal_lane_white[0] * 0.82),
                      (Uint8)(pc[1] * 0.18 + pv->pal_lane_white[1] * 0.82),
                      (Uint8)(pc[2] * 0.18 + pv->pal_lane_white[2] * 0.82), 255);
        } else
            fill_rect(pv, col->x, lane_y, col->w, lane_h, pv->pal_lane_white[0], pv->pal_lane_white[1], pv->pal_lane_white[2], 255);
        fill_rect(pv, col->x, lane_y, 1, lane_h, pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);
    }
    for (int s = 0; s < L.nspans; s++)
        fill_rect(pv, L.span_x[s] + L.span_w[s] - 1, lane_y, 1, lane_h,
                  pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);

    /* ヒット演出: レイアウト（key_mode）が変わったらレーン中心と
     * 判定ラインで fx を初期化し直す。更新はポーズ中は止める
     * （dt は譜面位置の差分。リワインド等の跳びは fx_update 側で
     * 頭打ち・下限クランプされる） */
    if (pv->fx_key_mode != c->key_mode) {
        int lane_cx[FX_LANE_COUNT];
        for (int i = 0; i < FX_LANE_COUNT; i++) lane_cx[i] = 0;
        for (int i = 0; i < L.ncols; i++)
            if (L.cols[i].lane >= 0 && L.cols[i].lane < FX_LANE_COUNT)
                lane_cx[L.cols[i].lane] = L.cols[i].x + L.cols[i].w / 2;
        fx_init(&pv->fx, lane_cx, judge_y);
        pv->fx_key_mode = c->key_mode;
        pv->fx_last_pos = pos;
    }
    if (!paused) fx_update(&pv->fx, pos - pv->fx_last_pos);
    pv->fx_last_pos = pos;

    const double px_per_ms =
        HS_BASE_PX_PER_MS * (hispeed > 0 ? hispeed : 1.0);
    for (int m = 0; m < c->measure_count; m++) {
        double dt = c->measure_start_ms[m] - pos;
        int y = judge_y - (int)(dt * px_per_ms);
        if (y < lane_y - 20 || y > judge_y) continue;
        for (int s = 0; s < L.nspans; s++)
            fill_rect(pv, L.span_x[s], y, L.span_w[s], 1, pv->pal_measure[0], pv->pal_measure[1], pv->pal_measure[2], 255);
        char mb[16];
        snprintf(mb, sizeof mb, "%03d", m + 1);
        if (g_font) fontjp_draw(g_font, g_ren, lane_x + 4, y - 18, mb, 15, COL_MUTED);
    }
    /* ノーツ: レーン領域の内側だけに描く。通常ノートは出現時に
     * 矩形の上端がレーン上端より上へ出るため、そのままだと領域の
     * 外（上）に湧いて見える（2026-12-09 本人指摘）。BGA と同じ
     * 流儀でレーン矩形にクリップし、上端から生える見た目にする。
     * 落下タイミング・判定には影響しない見た目だけの変更 */
    {
        SDL_Rect lane_clip = { lane_x, lane_y, lane_w_total, lane_h };
        SDL_RenderSetClipRect(g_ren, &lane_clip);
    }
    for (int i = 0; i < c->note_count; i++) {
        const BmsNote *n = &c->notes[i];
        if (n->time_ms < pos - 50.0) {
            if (!n->is_ln || n->end_ms < pos - 50.0) continue;
        }
        if (n->time_ms - pos > lane_h / px_per_ms + 100.0) break;
        int st = judge_note_state(jg, i);
        if (st == JUDGE_NOTE_DONE) continue;
        const LaneCol *col = layout_col_of(&L, n->lane);
        if (!col) continue;
        int x = col->x + 3, w = col->w - 6;
        int y1 = judge_y - (int)((n->time_ms - pos) * px_per_ms);
        if (n->is_ln) {
            int y2 = judge_y - (int)((n->end_ms - pos) * px_per_ms);
            if (y2 > judge_y || y1 < lane_y) continue;
            int top = y2 < lane_y ? lane_y : y2;
            int bot = y1 > judge_y ? judge_y : y1;
            if (col->kind == COL_SCRATCH) {
                /* スクラッチ LN は対象外: 従来どおりオレンジ */
                fill_rect(pv, x, top, w, bot - top, 249, 115, 22, 110);
                fill_rect(pv, x, bot - 8, w, 8, COL_ORANGE, 255);
                fill_rect(pv, x, top, w, 8, COL_ORANGE, 255);
            } else if (col->kind == COL_BLACK) {
                /* 黒鍵: 本体は pal_ln_bbody、端部は通常の黒ノートと
                 * 同じ pal_note_black（ライト/ダークとも青系） */
                fill_rect(pv, x, top, w, bot - top, pv->pal_ln_bbody[0], pv->pal_ln_bbody[1], pv->pal_ln_bbody[2], 255);
                fill_rect(pv, x, bot - 8, w, 8, pv->pal_note_black[0], pv->pal_note_black[1], pv->pal_note_black[2], 255);
                fill_rect(pv, x, top, w, 8, pv->pal_note_black[0], pv->pal_note_black[1], pv->pal_note_black[2], 255);
            } else if (col->kind == COL_PMS) {
                const int *pc = PMS_COL[col->pms];
                int is_white = pc[0] == 255 && pc[1] == 255 && pc[2] == 255;
                if (is_white) {
                    ln_body_white(pv, x, top, w, bot - top);
                    ln_cap_white(pv, x, bot - 8, w);
                    ln_cap_white(pv, x, top, w);
                } else {
                    /* レーン色基調: 本体はレーン色を白へ60%寄せた淡色、
                     * 端部はレーン色そのもの＋通常ノートと同じ
                     * 0.7倍の縁取り (上下2px) */
                    fill_rect(pv, x, top, w, bot - top,
                              (Uint8)(pc[0] * 0.4 + 255 * 0.6),
                              (Uint8)(pc[1] * 0.4 + 255 * 0.6),
                              (Uint8)(pc[2] * 0.4 + 255 * 0.6), 255);
                    fill_rect(pv, x, bot - 8, w, 8,
                              (Uint8)pc[0], (Uint8)pc[1], (Uint8)pc[2], 255);
                    fill_rect(pv, x, top, w, 8,
                              (Uint8)pc[0], (Uint8)pc[1], (Uint8)pc[2], 255);
                    fill_rect(pv, x, bot - 8, w, 2,
                              (Uint8)(pc[0] * 0.7), (Uint8)(pc[1] * 0.7),
                              (Uint8)(pc[2] * 0.7), 255);
                    fill_rect(pv, x, bot - 2, w, 2,
                              (Uint8)(pc[0] * 0.7), (Uint8)(pc[1] * 0.7),
                              (Uint8)(pc[2] * 0.7), 255);
                    fill_rect(pv, x, top, w, 2,
                              (Uint8)(pc[0] * 0.7), (Uint8)(pc[1] * 0.7),
                              (Uint8)(pc[2] * 0.7), 255);
                    fill_rect(pv, x, top + 6, w, 2,
                              (Uint8)(pc[0] * 0.7), (Uint8)(pc[1] * 0.7),
                              (Uint8)(pc[2] * 0.7), 255);
                }
            } else {
                /* 白鍵: ln_body_white / ln_cap_white（色はパレット
                 * 依存。ライトでは黒基調、ダークでは白基調） */
                ln_body_white(pv, x, top, w, bot - top);
                ln_cap_white(pv, x, bot - 8, w);
                ln_cap_white(pv, x, top, w);
            }
        } else {
            if (y1 < lane_y - 12 || y1 > judge_y) continue;
            if (col->kind == COL_SCRATCH)
                fill_rect(pv, x, y1 - 10, w, 10, COL_ORANGE, 255);
            else if (col->kind == COL_BLACK)
                fill_rect(pv, x, y1 - 10, w, 10, pv->pal_note_black[0], pv->pal_note_black[1], pv->pal_note_black[2], 255);
            else if (col->kind == COL_PMS) {
                const int *pc = PMS_COL[col->pms];
                int is_white = pc[0] == 255 && pc[1] == 255 && pc[2] == 255;
                if (is_white) {
                    fill_rect(pv, x, y1 - 10, w, 10, pv->pal_note_white[0], pv->pal_note_white[1], pv->pal_note_white[2], 255);
                    fill_rect(pv, x, y1 - 10, w, 2, COL_INK, 255);
                    fill_rect(pv, x, y1 - 2, w, 2, COL_INK, 255);
                    fill_rect(pv, x, y1 - 10, 1, 10, COL_INK, 255);
                    fill_rect(pv, x + w - 1, y1 - 10, 1, 10, COL_INK, 255);
                } else {
                    fill_rect(pv, x, y1 - 10, w, 10,
                              (Uint8)pc[0], (Uint8)pc[1], (Uint8)pc[2], 255);
                    fill_rect(pv, x, y1 - 10, w, 2,
                              (Uint8)(pc[0] * 0.7), (Uint8)(pc[1] * 0.7),
                              (Uint8)(pc[2] * 0.7), 255);
                    fill_rect(pv, x, y1 - 2, w, 2,
                              (Uint8)(pc[0] * 0.7), (Uint8)(pc[1] * 0.7),
                              (Uint8)(pc[2] * 0.7), 255);
                }
            } else {
                fill_rect(pv, x, y1 - 10, w, 10, pv->pal_note_white[0], pv->pal_note_white[1], pv->pal_note_white[2], 255);
                fill_rect(pv, x, y1 - 10, w, 2, COL_INK, 255);
                fill_rect(pv, x, y1 - 2, w, 2, COL_INK, 255);
                fill_rect(pv, x, y1 - 10, 1, 10, COL_INK, 255);
                fill_rect(pv, x + w - 1, y1 - 10, 1, 10, COL_INK, 255);
            }
        }
    }
    SDL_RenderSetClipRect(g_ren, NULL);
    /* キービーム＋判定ライン＋キーキャップ */
    for (int i = 0; i < L.ncols; i++) {
        const LaneCol *col = &L.cols[i];
        if (pl->flash_until[col->lane] > pos) {
            if (col->kind == COL_PMS) {
                const int *pc = PMS_COL[col->pms];
                fill_rect(pv, col->x + 3, lane_y, col->w - 6, lane_h,
                          (Uint8)pc[0], (Uint8)pc[1], (Uint8)pc[2], 50);
            } else
                fill_rect(pv, col->x + 3, lane_y, col->w - 6, lane_h,
                          249, 115, 22, 40);
        }
    }
    for (int s = 0; s < L.nspans; s++)
        fill_rect(pv, L.span_x[s], judge_y, L.span_w[s], 4, COL_ORANGE, 255);
    for (int i = 0; i < L.ncols; i++) {
        const LaneCol *col = &L.cols[i];
        fill_rect(pv, col->x + 3, judge_y + 12, col->w - 6, 44,
                  pv->pal_keycap[0], pv->pal_keycap[1], pv->pal_keycap[2], 255);
        if (g_bold) {
            const char *label = pv->key_label[key_mi][col->lane];
            if (label[0]) {
                int kw = fontjp_text_width(g_bold, label, 17);
                fontjp_draw(g_bold, g_ren,
                            col->x + (col->w - kw) / 2,
                            judge_y + 24, label, 17, COL_MUTED);
            }
        }
    }
    /* ヒット演出の描画（Miyoo版 main.c の描画を移植）:
     * レーンフラッシュは判定ラインへ向けて強くなる16帯の
     * グラデーション、リングは20線分の拡大円（アルファは寿命比
     * ×200）、粒子は寿命比でフェードする小矩形（×230）。
     * リング・粒子の色は判定色（FX_JUDGE_COL）、フラッシュの
     * 色はレーン色（下のループ内のコメント参照） */
    for (int i = 0; i < L.ncols; i++) {
        const LaneCol *col = &L.cols[i];
        float beam = pv->fx.flash[col->lane];
        if (beam <= 0.0f) continue;
        /* ビームの色は判定種別色ではなく「そのレーン自身の色」を
         * 基調にする（2026-12-09 本人指示: 従来の種別色グラデー
         * ションが画面の配色と合わないため）。白鍵= pal_note_white、
         * 黒鍵= pal_note_black、スクラッチ= オレンジ、PMS= レーン色。
         * アルファの勾配（上端はほぼ透明、判定ラインへ向けて
         * 強くなる）は従来どおりで、色だけをレーンに合わせる。
         * ライト/ダークの違いはパレット側に吸収される */
        Uint8 br, bgc, bb;
        if (col->kind == COL_SCRATCH) {
            br = 249; bgc = 115; bb = 22;
        } else if (col->kind == COL_BLACK) {
            br = pv->pal_note_black[0];
            bgc = pv->pal_note_black[1];
            bb = pv->pal_note_black[2];
        } else if (col->kind == COL_PMS) {
            const int *pc = PMS_COL[col->pms];
            br = (Uint8)pc[0]; bgc = (Uint8)pc[1]; bb = (Uint8)pc[2];
        } else {
            br = pv->pal_note_white[0];
            bgc = pv->pal_note_white[1];
            bb = pv->pal_note_white[2];
        }
        for (int band_i = 0; band_i < 16; band_i++) {
            int y0 = lane_y + band_i * lane_h / 16;
            int y1 = lane_y + (band_i + 1) * lane_h / 16;
            double bt = (double)band_i / 15.0;
            double curve = pow(bt, 1.35);
            Uint8 alpha = (Uint8)(beam * (28.0 + 122.0 * curve));
            fill_rect(pv, col->x + 3, y0, col->w - 6, y1 - y0,
                      br, bgc, bb, alpha);
        }
    }
    for (int i = 0; i < pv->fx.ring_count; i++) {
        const FxRing *rg = &pv->fx.rings[i];
        float a = rg->max_life > 0.0f ? rg->life / rg->max_life : 0.0f;
        int rad = (int)rg->radius;
        SDL_SetRenderDrawColor(g_ren, rg->cr, rg->cg, rg->cb,
                               (Uint8)(a * 200.0f));
        const int SEG = 20;
        for (int s = 0; s < SEG; s++) {
            double a0 = (double)s / SEG * 6.283185307179586;
            double a1 = (double)(s + 1) / SEG * 6.283185307179586;
            SDL_RenderDrawLine(g_ren,
                (int)(rg->cx + cos(a0) * rad),
                (int)(rg->cy + sin(a0) * rad),
                (int)(rg->cx + cos(a1) * rad),
                (int)(rg->cy + sin(a1) * rad));
        }
    }
    for (int i = 0; i < pv->fx.part_count; i++) {
        const FxParticle *pt = &pv->fx.parts[i];
        float a = pt->max_life > 0.0f ? pt->life / pt->max_life : 0.0f;
        fill_rect(pv, (int)pt->x - pt->size / 2,
                  (int)pt->y - pt->size / 2, pt->size, pt->size,
                  pt->cr, pt->cg, pt->cb, (Uint8)(a * 230.0f));
    }

    /* 判定表示＋コンボ＋FAST/SLOW。ポップアップは等倍固定で
     * 表示 500ms の最後 120ms だけ背景色へブレンドして消える
     * （判定ごとの拡大アニメーションは 2026-12-19 本人指示で
     * 廃止。等倍固定ならラスタライズも 1 サイズ分で済む）。
     * 縦位置は設定 judge_y_offset でポップアップ一式が上下する */
    if (jg->last_kind >= 0 && pos - jg->last_pos_ms < 500.0) {
        const int *col = FX_JUDGE_COL[pv->dark_mode][jg->last_kind];
        if (g_bold) {
            double age = pos - jg->last_pos_ms;
            const int jsize = 54;   /* 等倍固定（拡大廃止） */
            double fade = 1.0;
            if (age > 380.0) fade = (500.0 - age) / 120.0;
            if (fade < 0.0) fade = 0.0;
            Uint8 jcr = (Uint8)(col[0] * fade + pv->pal_bg[0] * (1.0 - fade));
            Uint8 jcg = (Uint8)(col[1] * fade + pv->pal_bg[1] * (1.0 - fade));
            Uint8 jcb = (Uint8)(col[2] * fade + pv->pal_bg[2] * (1.0 - fade));
            Uint8 icr = (Uint8)(pv->pal_ink[0] * fade + pv->pal_bg[0] * (1.0 - fade));
            Uint8 icg = (Uint8)(pv->pal_ink[1] * fade + pv->pal_bg[1] * (1.0 - fade));
            Uint8 icb = (Uint8)(pv->pal_ink[2] * fade + pv->pal_bg[2] * (1.0 - fade));
            const char *jname = JUDGE_NAME[jg->last_kind];
            int jw = fontjp_text_width(g_bold, jname, jsize);
            int jx = lane_x + lane_w_total / 2 - jw / 2;
            fontjp_draw(g_bold, g_ren, jx,
                        judge_y - 170 + pv->judge_y_offset,
                        jname, jsize, jcr, jcg, jcb);
            /* コンボは判定文字のモーションに連動させない
             * （2026-12-08 本人指摘: 拡大で jx が動くたび数字の
             * 位置も動き、読みづらかった）。レーン中央へ固定
             * 位置でセンタリングし、モーション中も動かさない。
             * 視認性のため背景色のハロー（上下左右 2px）を
             * 先に描いてから本体を描き、ノーツと重なっても
             * 数字が分離して読めるようにする */
            char buf[64];
            snprintf(buf, sizeof buf, "%d COMBO", jg->combo);
            /* 数字は等幅セルで描く: 桁の値が変わっても各桁の
             * 位置が動かない（センタリング幅も等幅基準で
             * 計算するので、同じ桁数の間は全体も揺れない） */
            int cw = pv_tab_width(g_bold, buf, 30);
            int cx = lane_x + lane_w_total / 2 - cw / 2;
            int cy = judge_y - 108 + pv->judge_y_offset;
            static const int halo[4][2] = {
                { 2, 0 }, { -2, 0 }, { 0, 2 }, { 0, -2 }
            };
            for (int hi = 0; hi < 4; hi++)
                pv_draw_tab(g_bold, g_ren, cx + halo[hi][0],
                            cy + halo[hi][1], buf, 30,
                            pv->pal_bg[0], pv->pal_bg[1], pv->pal_bg[2]);
            pv_draw_tab(g_bold, g_ren, cx, cy, buf, 30,
                        icr, icg, icb);
            if (pv->show_fast_slow && jg->last_dir == JUDGE_DIR_FAST)
                fontjp_draw(g_bold, g_ren, lane_x + lane_w_total - 78,
                            judge_y - 150 + pv->judge_y_offset,
                            "FAST", 20, 41, 151, 255);
            else if (pv->show_fast_slow &&
                     jg->last_dir == JUDGE_DIR_SLOW)
                fontjp_draw(g_bold, g_ren, lane_x + lane_w_total - 78,
                            judge_y - 150 + pv->judge_y_offset,
                            "SLOW", 20, 234, 88, 12);
        }
    }

    /* ゲージと BGA の配置: ゲージはレーン右の縦バーのみ
     * （横ゲージは 2026-12-06 の本人指示で撤廃し、縦に一本化
     * した。gauge_orientation 設定も同日に廃止）。BGA は
     * ゲージ右 +40px から右端 1860 まで広げる（従来は x=760
     * 固定で、BGA 左に約150px の空白列があった）。
     * BGA は 16:9 を維持し、余白モード合成と両立する */
    const int gx = lane_x + lane_w_total + 28, gw = 34;
    const int gy = lane_y, gh = lane_h;
    SDL_Rect bga_area;
    {
        fill_rect(pv, gx, gy, gw, gh, pv->pal_gauge_bg[0], pv->pal_gauge_bg[1], pv->pal_gauge_bg[2], 255);
        int filled = (int)(gh * jg->gauge / 100.0);
        for (int yy = 0; yy < filled; yy++) {
            double t = (double)yy / gh;
            fill_rect(pv, gx, judge_y - 1 - yy, gw, 1,
                      249, (Uint8)(115 + 100 * t), 22, 255);
        }
        for (int yy = 0; yy < gh; yy += gh / 50)
            fill_rect(pv, gx, gy + yy, gw, 1, 255, 255, 255, 160);
        int y80 = judge_y - (int)(gh * 0.80);
        for (int xx = gx - 8; xx < gx + gw + 8; xx += 8)
            fill_rect(pv, xx, y80, 5, 2, COL_INK, 255);
        if (g_bold) {
            char buf[32];
            fontjp_draw(g_bold, g_ren, gx + gw + 12, y80 - 6, "80", 17, COL_INK);
            /* パーセントはゲージ下の専用帯へ移した（本人指摘
             * 2026-12-06: ゲージのパーセンテージが他の要素と
             * かぶる）。旧配置はゲージ上 y=gy-32 で、上部バーの
             * ヘアライン（y=76）を文字が跨いでいた。ゲージ下は
             * judge_y+6..+26（%・20px）→ judge_y+30..+44
             * （GROOVE・14px）の縦スタックにし、フッター罫線
             * （y=954）まで 10px 以上空ける。横方向はゲージ列
             * 中央揃えで、レーン右端（gx-28）と BGA 左端
             * （gx+gw+40）のどちらにも届かない */
            snprintf(buf, sizeof buf, "%.0f%%", jg->gauge);
            int pw = pv_tab_width(g_bold, buf, 20);
            pv_draw_tab(g_bold, g_ren, gx + (gw - pw) / 2, judge_y + 6,
                        buf, 20, COL_INK);
        }
        if (g_font) fontjp_draw(g_font, g_ren, gx - 6, judge_y + 30,
                                "GROOVE", 14, COL_MUTED);
        bga_area.x = gx + gw + 40;
        bga_area.y = lane_y;
        bga_area.w = W - 60 - bga_area.x;
        /* 1:1 レイアウトでは右パネル全体（36..950、高さ914）を
         * BGA 領域にし、正方形 BGA が 914x914 で中央に入る */
        bga_area.h = square ? 914 : bga_area.w * 9 / 16;
    }
    {
        /* BGA は譜面定義の通常経路のみ描く。BGA 無し譜面への
         * 生成映像（旧 GENBGA / ZIDOIEZO 由来、2026-12-10 に
         * 一度撤廃）は 2026-12-19 に別形態で再実装した: シェル
         * 側がプレイ中にリアルタイム描画したフレームを疑似・
         * 土台 BGA としてバンクへ流し込む（game.c /
         * bga_inject_genbga_live。
         * config の gen_bga で ON/OFF）のため、描画側は通常の
         * 土台 BGA としてそのまま描くだけでよい。 */
        BgaState st;
        bga_state_at(c, pos, last_poor_ms, &st);
        pv_render_bga(pv, bank, &st, &bga_area);
        /* 生成映像時のみ、BAD/POOR 直後に割り込みレイヤーを重ねる */
        pv_genbga_miss_overlay(pv, bank, &st, &bga_area, jg, pos);
    }
    {
        SDL_SetRenderDrawColor(g_ren, pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);
        SDL_Rect fr = bga_area;
        SDL_RenderDrawRect(g_ren, &fr);
    }
    if (square) pv_draw_square_counts(pv, jg, &bga_area);

    /* BGA 下のスタック: 上から タイトルブロック → 罫線＋
     * 情報ストリップ（MEASURE）。横ゲージ撤廃（2026-12-06）
     * で横帯は無くなり、ストリップは常時表示になった。
     * タイトルブロック（ヘッダーレス化 2026-12-06 で復活）:
     * 曲名（大）／アーティスト（左）＋メタ行（右: ジャンル／
     * BPM／演奏時間）。BPM はここへ一本化しフッターからは
     * 外した（重複回避。モック版と同じ扱い）。キーモード・
     * 難易度と NOTES は 2026-12-12 本人指示で表示を撤廃した
     * （ストリップは MEASURE のみ）。入らない要素は省略する。
     * 1:1 レイアウトでは曲情報はフッターへ統合するため描かない */
    if (!square) {
        const int bx = bga_area.x, bw = bga_area.w;
        const int stack_bottom = 950;
        int cy = bga_area.y + bga_area.h + 16;
        char buf[2048];
        /* タイトルブロック */
        fill_rect(pv, bx, cy, bw, 1, pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);
        cy += 14;
        if (g_bold)
            fontjp_draw(g_bold, g_ren, bx, cy, title_u8, 44, COL_INK);
        cy += 54;
        /* 5/7keys は 2026-12-12 本人指示で情報配置を 1:1 側と
         * 揃えた: BPM はフッター左（旧 TIME 位置）へ、右端の
         * 演奏時間は撤廃（経過/総時間はフッター左に残る）、
         * ジャンル名は MEASURE 行の右端へ。アーティスト行の
         * 右側は空く。9/10/14keys は従来どおりメタ行に
         * ジャンル／BPM／演奏時間を出す */
        const int sp_info = (c->key_mode == 5 || c->key_mode == 7);
        if (g_font) {
            fontjp_draw(g_font, g_ren, bx, cy, artist_u8, 24, COL_INK);
            if (!sp_info) {
                int dm = (int)(c->duration_ms / 60000);
                int ds = (int)(c->duration_ms / 1000) % 60;
                snprintf(buf, sizeof buf, "%s   BPM %.0f   %d:%02d",
                         genre_u8, bms_bpm_at(c, pos), dm, ds);
                int mw = pv_tab_width(g_font, buf, 20);
                pv_draw_tab(g_font, g_ren, bx + bw - mw, cy + 4, buf, 20,
                            COL_MUTED);
            }
        }
        cy += 38;
        if (cy + 30 <= stack_bottom && g_font) {
            fill_rect(pv, bx, cy, bw, 1, pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);
            cy += 10;
            snprintf(buf, sizeof buf, "MEASURE %03d / %03d",
                     pv_current_measure(c, pos) + 1, c->measure_count);
            pv_draw_tab(g_font, g_ren, bx, cy, buf, 20, COL_MUTED);
            if (sp_info && genre_u8[0]) {
                int gw2 = fontjp_text_width(g_font, genre_u8, 20);
                fontjp_draw(g_font, g_ren, bx + bw - gw2, cy, genre_u8,
                            20, COL_MUTED);
            }
        }
    }

    /* 下段フッター: 左 = 演奏時間、右 = スコア帯（SCORE /
     * 判定内訳）。MAX COMBO はプレイ画面に出さない（重複整理
     * 2026-12-06）。EX もプレイ画面に出さない（本人決定
     * 2026-12-06: SCORE 一本に。EX の計算・内部保持・検証ログ
     * 出力は従来どおり残す）。BPM はヘッダーレス化（2026-12-06）
     * で BGA 下タイトルブロックへ一本化し、フッターからは外した
     * （重複回避）。1:1 レイアウトでは専用フッターに差し替える */
    if (square) {
        pv_draw_square_footer(pv, c, jg, pos,
                              title_u8, artist_u8, genre_u8,
                              bga_area.x);
    } else {
    const int fy = 972;
    fill_rect(pv, 60, fy - 18, W - 120, 1, pv->pal_line[0], pv->pal_line[1], pv->pal_line[2], 255);
    {
        char buf[128];

        /* スコア帯の固定レイアウト（本人指摘 2026-12-06:
         * スコアの数値が他の要素とかぶる／PGREAT などは
         * グループごと SCORE に寄せる。EX 表示は 2026-12-06
         * の本人決定で廃止し SCORE 一本に）。
         * 座標は「現在値の幅」ではなく最悪ケースの実測幅から
         * 固定する:
         *   SCORE = 200000（6桁・44px）/
         *   判定カウント = 9999（4桁・30px）
         * グループ間の最小間隔 32px を常に保証するので、桁数や
         * フォント（Mac のヒラギノは数字が広い）が変わっても
         * 重ならず、プレイ中にグループ位置も揺れない。
         *
         * フッター全体の配置（本人指示 2026-12-06、B確定の
         * 条件）: TIME の進行バーの長さを「PGREAT の開始位置
         * から SCORE の右端まで」（= スコア帯の全幅 band_w）
         * と同じにし、[TIMEブロック（幅 band_w）＋間隔48＋
         * スコア帯（幅 band_w）] のスパン全体が画面幅の中央に
         * 来るよう左右対称に置く。従来の「TIME は Z 位置基準」
         * 「スコア帯は右端 1860 起点」の個別ルールは、この
         * センター配置の明示指示が優先するため置き換えた
         * （レーン側の Z 位置そのものは無変更） */
        /* 最悪ケース幅は等幅描画（pv_draw_tab）基準で取る:
         * 6桁/4桁ぶんの数字セル幅。プロポーショナル実測幅より
         * 広くなることがあるが、その分 pitch が広がるだけで
         * 「重ならない」保証は等幅側でも維持される */
        int w_score_max = g_bold ? 6 * pv_digit_adv(g_bold, 44) : 108;
        int w_cnt_max = g_bold ? 4 * pv_digit_adv(g_bold, 30) : 48;
        int w_lab_max = g_font ? fontjp_text_width(g_font, "PGREAT", 17)
                               : 43;
        int poor_w = w_cnt_max;
        if (g_font) {
            int lw = fontjp_text_width(g_font, "POOR", 17);
            if (lw > poor_w) poor_w = lw;
        }
        int pitch = (w_cnt_max > w_lab_max ? w_cnt_max : w_lab_max) + 50;
        if (pitch < 118) pitch = 118;  /* 従来の間隔より詰めない */
        /* スコア帯の全幅: PGREAT 開始位置 → SCORE 右端。
         * 判定グループ右端 = SCORE 値の左端（最悪ケース）- 32 */
        const int band_w = poor_w + 4 * pitch + 32 + w_score_max;
        const int foot_gap = 48;  /* バー右端と PGREAT の間隔 */
        int foot_x = (W - (2 * band_w + foot_gap)) / 2;
        if (foot_x < 40) foot_x = 40;  /* 極端に広いフォント時の下限 */
        const int time_x = foot_x;
        const int bar_w = band_w;  /* バー長 = スコア帯の全幅 */
        const int judge_x = foot_x + band_w + foot_gap;
        const int score_right = judge_x + band_w;  /* = W - foot_x */

        /* フッター値の共通インク中心（44px の SCORE と 30px の
         * 判定カウントで数字の縦位置を揃える） */
        int val_center = fy + 24 + (g_bold ? fontjp_text_ink_center(
                                                 g_bold, "0", 44)
                                           : 22);

        /* 左: 演奏時間（進行バー＋経過/総時間）と上段ラベル。
         * バーは上記センター配置の左ブロックで、長さは
         * スコア帯の全幅 band_w と同じ。judge_x は最悪ケース
         * 固定なので、バーがグループへ食い込むことはない。
         * 上段は 5/7keys では TIME 文言を撤廃して BPM 表示に
         * 置き換える（2026-12-12 本人指示、1:1 側と同じ扱い。
         * 20px で判定ラベル17pxとベースラインを揃えるため
         * 上端は fy-2）。9/10/14keys は従来どおり TIME */
        if (g_font) {
            if (c->key_mode == 5 || c->key_mode == 7) {
                snprintf(buf, sizeof buf, "BPM %.0f",
                         bms_bpm_at(c, pos));
                pv_draw_tab(g_font, g_ren, time_x, fy - 2, buf, 20,
                            COL_MUTED);
            } else {
                fontjp_draw(g_font, g_ren, time_x, fy, "TIME", 17,
                            COL_MUTED);
            }
        }
        double prog = c->duration_ms > 0 ? pos / c->duration_ms : 0.0;
        if (prog < 0) prog = 0;
        if (prog > 1) prog = 1;
        fill_rect(pv, time_x, fy + 30, bar_w, 8, pv->pal_timebar[0], pv->pal_timebar[1], pv->pal_timebar[2], 255);
        fill_rect(pv, time_x, fy + 30, (int)(bar_w * prog), 8, COL_ORANGE, 255);
        int mm = (int)(pos / 60000), ss = (int)(pos / 1000) % 60;
        int dm = (int)(c->duration_ms / 60000), ds = (int)(c->duration_ms / 1000) % 60;
        if (mm < 0) { mm = 0; ss = 0; }
        snprintf(buf, sizeof buf, "%d:%02d / %d:%02d", mm, ss, dm, ds);
        if (g_font) pv_draw_tab(g_font, g_ren, time_x, fy + 48, buf, 20, COL_MUTED);

        /* 右: 判定内訳（5種）。開始位置 judge_x と間隔 pitch は
         * 上で最悪ケースから固定した値。値はインク中心を
         * SCORE と同じラインに揃える */
        const char *labels[5] = { "PGREAT", "GREAT", "GOOD", "BAD", "POOR" };
        int xx = judge_x;
        /* 縦位置のインク中心は現在値ではなく "0" 基準で固定する
         * （値によって縦位置も動かないように） */
        const int cnt_ink_c = g_bold
            ? fontjp_text_ink_center(g_bold, "0", 30) : 15;
        for (int i = 0; i < 5; i++) {
            if (g_font) fontjp_draw(g_font, g_ren, xx, fy, labels[i], 17,
                                    COL_MUTED);
            snprintf(buf, sizeof buf, "%d", jg->count[i]);
            if (g_bold)
                pv_draw_tab(g_bold, g_ren, xx,
                            val_center - cnt_ink_c,
                            buf, 30, COL_INK);
            xx += pitch;
        }
        /* 右: SCORE のみ（右端 score_right に右寄せ。
         * ラベルも同じ右端に揃える） */
        if (g_bold) {
            snprintf(buf, sizeof buf, "%d", judge_score(jg));
            int wch = pv_tab_width(g_bold, buf, 44);
            pv_draw_tab(g_bold, g_ren, score_right - wch,
                        val_center -
                            fontjp_text_ink_center(g_bold, "0", 44),
                        buf, 44, COL_INK);
        }
        if (g_font) {
            int wch = fontjp_text_width(g_font, "SCORE", 17);
            fontjp_draw(g_font, g_ren, score_right - wch, fy, "SCORE", 17,
                        COL_MUTED);
        }
    }
    } /* !square フッター */

    /* オートプレイ中の常時表示（右上マージン）。状態が画面で
     * 分かるようにする（2026-12-08 本人依頼: プレイ中の
     * オートプレイ切替に状態表示を付ける） */
    if (pl && pl->autoplay_notes && g_font) {
        const char *t = "AUTOPLAY";
        int tw = fontjp_text_width(g_font, t, 16);
        fontjp_draw(g_font, g_ren, W - 60 - tw, 9, t, 16, COL_MUTED);
    }

    /* トースト（HS変更・オートプレイ切替のフィードバック）。
     * 上端マージン（レーン/BGA は y=36 から）に画面中央で
     * 1.2 秒表示する。背景色ハロー付きで映像の上でも読める */
    if (pv->toast[0] && pos < pv->toast_until_ms && g_bold) {
        int tw = pv_tab_width(g_bold, pv->toast, 22);
        int tx = (W - tw) / 2, ty = 4;
        static const int halo[4][2] = {
            { 2, 0 }, { -2, 0 }, { 0, 2 }, { 0, -2 }
        };
        for (int hi = 0; hi < 4; hi++)
            pv_draw_tab(g_bold, g_ren, tx + halo[hi][0],
                        ty + halo[hi][1], pv->toast, 22,
                        pv->pal_bg[0], pv->pal_bg[1], pv->pal_bg[2]);
        pv_draw_tab(g_bold, g_ren, tx, ty, pv->toast, 22, COL_INK);
    }

    /* ポーズ表示 */
    if (paused) {
        fill_rect(pv, 0, 0, W, H, pv->pal_pause[0], pv->pal_pause[1], pv->pal_pause[2], pv->pal_pause[3]);
        if (g_bold) {
            const char *t = "PAUSED";
            int tw = fontjp_text_width(g_bold, t, 72);
            fontjp_draw(g_bold, g_ren, (W - tw) / 2, H / 2 - 60, t, 72,
                        COL_INK);
            const char *h = "P : resume    Esc / Q : quit";
            int hw = fontjp_text_width(g_font ? g_font : g_bold, h, 24);
            if (g_font) fontjp_draw(g_font, g_ren, (W - hw) / 2, H / 2 + 30,
                                    h, 24, COL_MUTED);
        }
    }
}
