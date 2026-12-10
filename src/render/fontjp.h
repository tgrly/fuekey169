/*
 * fontjp.h - 日本語フォント描画（FUEKEY169 移植版、元は Miyoo版 Phase 5）
 *
 * stb_truetype（src/core/third_party/stb_truetype.h）で TTF/OTF を
 * 読み、UTF-8 文字列をテクスチャ化して描く。Miyoo版の同梱フォント
 * は Noto Sans CJK JP のサブセット（noto-jp.ttf、SIL OFL 1.1）。
 * FUEKEY169 の製品フォント（サブセット流用かフルセット同梱か、
 * システムフォント参照か）は design.md §2.1 のとおり未決で、
 * 本モジュール自体は任意の TTF/OTF パスを受け取る。
 *
 * フォントが無い環境では fontjp_load が NULL を返し、呼び出し側は
 * 従来の 5x7 ビットマップフォント＋ファイル名表示にフォールバックする。
 *
 * テクスチャは白で焼き、描画時に SDL_SetTextureColorMod で色付けする。
 * 小さな LRU キャッシュ（文字列＋サイズ）を持つ。テクスチャは
 * fontjp_free で解放するので、レンダラを壊す前に呼ぶこと。
 */

#ifndef FONTJP_H
#define FONTJP_H

#include <SDL.h>

typedef struct FontJp FontJp;

/* フォントファイルを開く。失敗（ファイル無し/stb 無し）で NULL */
FontJp *fontjp_load(const char *path);
void fontjp_free(FontJp *font);

/* 文字列の描画幅 (px)。font が NULL なら 0 */
int fontjp_text_width(const FontJp *font, const char *utf8, int pixel_size);

/* その文字サイズでの行ボックスの高さ（描画サーフェスの高さと一致。
 * 描画 y は行ボックスの上端なので、縦センタリングに使う） */
int fontjp_line_height(const FontJp *font, int pixel_size);

/* 文字列の印字（グリフの実インク）の縦中心が、行ボックス上端から
 * 何 px 下にあるか。行ボックスではなく印字そのものを枠の中央に
 * 置きたい場合に使う（例: ".." のようにインクが箱の下部に偏る
 * 文字列でも見た目で中央になる） */
int fontjp_text_ink_center(const FontJp *font, const char *utf8,
                           int pixel_size);

/* 文字列の印字（グリフの実インク）の横中心が、描画原点から何 px
 * 右にあるか。数字は advance が等幅でもインク位置が字形ごとに
 * ずれる（例: ヒラギノの "1" はセル左寄り）ため、値を変えても
 * 見た目の位置が動かないよう、数字をセル内にインク中央寄せする
 * 用途に使う（playview の等幅数字描画） */
int fontjp_text_ink_center_x(const FontJp *font, const char *utf8,
                             int pixel_size);

/* ラウンドCO: 文字列テクスチャキャッシュの総バイト数概算
 * （w*h*4 の合計。fps 行の観測用） */
long fontjp_cache_bytes(const FontJp *font);

/* 文字列テクスチャキャッシュを全て破棄する（曲間のメモリ返却用） */
void fontjp_cache_flush(FontJp *font);

/* (x, y) を左上として文字列を描く。色は (r,g,b) */
void fontjp_set_alpha(int alpha);
void fontjp_draw(FontJp *font, SDL_Renderer *ren, int x, int y,
                 const char *utf8, int pixel_size, Uint8 r, Uint8 g, Uint8 b);

/* max_w に収まる分だけ描く（文字境界で切る） */
void fontjp_draw_fit(FontJp *font, SDL_Renderer *ren, int x, int y, int max_w,
                     const char *utf8, int pixel_size,
                     Uint8 r, Uint8 g, Uint8 b);

/* 文字列を収めたテクスチャ（キャッシュ）。外形を out_w/out_h に返す。
 * 失敗で NULL。色付けは呼び出し側が SDL_SetTextureColorMod で行う */
SDL_Texture *fontjp_texture(FontJp *font, SDL_Renderer *ren,
                            const char *utf8, int pixel_size,
                            int *out_w, int *out_h);

#endif /* FONTJP_H */
