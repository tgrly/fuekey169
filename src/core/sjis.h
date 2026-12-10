/*
 * sjis.h - Shift_JIS -> UTF-8 変換（Phase 5、設計メモ §4）
 *
 * BMS のタイトル等は Shift_JIS で書かれていることが多い。パーサー
 * (bms.c) はバイト列のまま保持するので、表示側でここを通して UTF-8 に
 * 変換する。変換テーブル (sjis_table.h) は tools/gen_sjis_table.py が
 * Python の cp932 コーデック（JIS X 0208 + NEC 特殊文字）から生成した
 * 静的テーブルで、実行時に外部ファイルを必要としない。
 *
 * 対応範囲:
 *   - ASCII (0x00-0x7F): そのまま
 *   - 半角カタカナ (0xA1-0xDF): U+FF61-U+FF9F
 *   - 2バイトコード: テーブルにあるもの全て
 *   - 変換できないバイト列: '?' に置換して1バイト進む
 *     （リードバイトだけが残った場合はその1バイトを '?' にする）
 */

#ifndef SJIS_H
#define SJIS_H

#include <stddef.h>

/* SJIS の2バイトコード (lead<<8 | trail) または半角カナ1バイトコードに
 * 対応する Unicode コードポイントを返す。無ければ -1。
 * halfwidth の場合はコードとして 0xA1-0xDF を渡す。 */
int sjis_lookup(unsigned int sjis_code);

/* SJIS バイト列 in を UTF-8 に変換して out に書く（NUL 終端）。
 * out に収まる分だけ変換し、戻り値は out に書いたバイト数（NUL を除く）。
 * out_cap は NUL を含む必要サイズ。変換は文字境界で止まる。 */
size_t sjis_to_utf8(const char *in, char *out, size_t out_cap);

/* 文字列が整形式の UTF-8 かどうか（過剰表現・サロゲートは不正）。
 * 空文字列と ASCII のみの文字列は 1（正） */
int utf8_is_valid(const char *s);

/* メタデータ文字列の自動判定変換: 先頭の UTF-8 BOM は取り除き、
 * 残りが整形式の UTF-8 ならそのままコピー、そうでなければ SJIS
 * として変換する。BMS の #TITLE 等は SJIS が通例だが、UTF-8 で
 * 書かれた譜面も実在する（BOF22 実データで確認）。無条件に SJIS
 * 変換すると UTF-8 の文字列が化けるため、表示用メタデータは
 * 必ずこちらを通すこと。戻り値・out_cap の扱いは sjis_to_utf8 と同じ */
size_t text_to_utf8(const char *in, char *out, size_t out_cap);

#endif /* SJIS_H */
