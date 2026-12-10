/*
 * loadprog.c - loadprog フックの platform 層スタブ（FUEKEY169 新規）
 *
 * Miyoo版では実体は main.c（ロード進捗画面＋/proc メモリログ）。
 * FUEKEY169 では当面どちらも持たないので、進捗コールバックは NULL、
 * mem_log 系は no-op とする。UI ができたらここを実体化する。
 */
#include "loadprog.h"

void (*miyoo_load_progress_cb)(int done, int total) = 0;

void mem_log(const char *tag) { (void)tag; }
void mem_log_comp(const char *tag, size_t comp_bytes)
{
    (void)tag; (void)comp_bytes;
}
