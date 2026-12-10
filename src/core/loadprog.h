/*
 * loadprog.h - 曲読み込みの進捗通知フック
 *
 * sound.c / bga.c の読み込みループから、main.c のロード進捗画面へ
 * 進み具合を伝えるための関数ポインタ。ポインタの実体と描画側は
 * main.c に置く。読み込み側はステージ内の (done, total) だけを
 * 通知し、全体進捗への換算と描画は main.c 側が担う。
 *
 * 進捗画面を出さない経路（--test の charttest 等）ではポインタが
 * NULL のままなので、load_progress は何もしない。
 */

#ifndef LOADPROG_H
#define LOADPROG_H

#include <stddef.h>

/* 進捗コールバック（ステージ内の done/total）。実体は main.c */
extern void (*miyoo_load_progress_cb)(int done, int total);

/* コールバックが設定されていれば呼ぶ */
static inline void load_progress(int done, int total)
{
    if (miyoo_load_progress_cb) miyoo_load_progress_cb(done, total);
}

/* ------------------------------------------------------------------ */
/* メモリ自己申告ログ（ラウンドW）。実体は main.c                      */
/* /proc から自プロセスの RSS / ピーク（VmHWM）と MemAvailable を読み、 */
/* "mem[<tag>]: rss .. MB, hwm .. MB, avail .. MB" を SDL_Log する。   */
/* 読めない環境では無言で何もしない                                    */
/* ------------------------------------------------------------------ */
void mem_log(const char *tag);

/* 合成キャッシュ量（バイト）を併記する版（bga.c の事前合成ループ用） */
void mem_log_comp(const char *tag, size_t comp_bytes);

#endif /* LOADPROG_H */
