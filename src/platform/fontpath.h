/*
 * fontpath.h - フォントファイルのプラットフォーム解決（FUEKEY169）
 *
 * プロトタイプや製品コードが OS 固有のフォントパスを直書きしない
 * ための共通基盤。探索順:
 *   1. 環境変数 FUEKEY169_FONT / FUEKEY169_FONT_BOLD（開発ビルド
 *      のみ。配布ビルドでは読まない。src/core/devhooks.h 参照）
 *   2. 同梱フォント: assets/fonts/ 配下（実行ファイルの場所を基準に
 *      したパスと、カレントディレクトリ基準の両方を探す）。
 *      将来フォントを同梱したら、ここが最優先で当たる
 *   3. OS 標準フォント候補を順に探す:
 *      - macOS: ヒラギノ角ゴシック (W3/W6) → Arial Unicode →
 *        Arial (Supplemental) → SFNS / Helvetica
 *      - Linux: Noto Sans CJK → DejaVu Sans（従来パス）
 *   4. 太字が見つからない場合は通常ウェイトの同梱フォント→
 *      通常ウェイトの解決結果で代替する（太字なしで落ちないため）
 *
 * 存在するファイルが見つかった場合のみ 1 を返し、out にパスを書く。
 * SDL 依存は SDL_GetBasePath のみ（同梱フォントの基準パス解決用）。
 */

#ifndef F169_FONTPATH_H
#define F169_FONTPATH_H

#include <stddef.h>

/* bold: 0 = 通常、1 = 太字。見つかれば 1、無ければ 0 */
int fontpath_find(int bold, char *out, size_t out_size);

#endif /* F169_FONTPATH_H */
