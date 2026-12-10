/*
 * bmson.h - bmson パーサー（FUEKEY169 フェーズ3、design.md §3.2）
 *
 * bmson（JSON 形式、version 1.0 系）を既存の BmsChart 構造へ読み込む。
 * 出力先を BMS と共通化することで、下流（judge / player / sound /
 * bga）は形式を意識せず使える。
 *
 * JSON パーサは依存を増やさない方針で、本モジュール内に最小の
 * DOM 型パーサを自前実装する（bmson.c の JsonValue）。
 *
 * 対応範囲:
 *   - info: title / subtitle / artist / subartists / genre / level /
 *     init_bpm / total / mode_hint / eyecatch_image（→ #STAGEFILE 相当）
 *   - sound_channels: notes の x（列）→ レーン、y（tick）→ 絶対時刻、
 *     l（長さ）→ ロングノート、c（継続フラグ）は先行 LN の一部として
 *     読み捨てる。x=0 は BGM イベント
 *   - bpm_events / stop_events: tick→ms 換算に織り込む。時刻確定の
 *     順序は bms.c と同じ（その tick のノート時刻を確定 → BPM 適用
 *     → STOP を変更後 BPM で換算）
 *   - bga: bga_header / bga_events / layer_events / poor_events
 *   - lines: 小節線（あれば measure_start_ms の生成に使う。無ければ
 *     4/4 固定グリッド）
 *   - キー配置: mode_hint の beat-5k / beat-7k / beat-10k / beat-14k
 *     と popn-9k。mode_hint が無い場合は使用 x の最大値から推定する
 *
 * 非対応（フェーズ3の範囲外）:
 *   - popn-5k 等の他モード、"k" 付き lines の小節長変更の厳密再現
 *     （lines は小節開始位置としてのみ使う）、キー音の c フラグを
 *     使った LN の mine 化、BGA の rate/offset 等の表示属性
 */

#ifndef BMSON_H
#define BMSON_H

#include "bms.h"

/* bmson 譜面を読み込む。失敗時は NULL を返し err に理由を書く。 */
BmsChart *bmson_load(const char *path, char *err, size_t err_size);

/* 拡張子で振り分ける薄いラッパ: .bmson → bmson_load、それ以外は
 * bms_load。呼び出し側は形式を意識しなくてよい */
BmsChart *chart_load(const char *path, char *err, size_t err_size);

#endif /* BMSON_H */
