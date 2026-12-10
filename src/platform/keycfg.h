/*
 * keycfg.h - キーコンフィグの SDL 解決（FUEKEY169）
 *
 * Config.key_bind はキー名文字列（SDL_GetKeyName 表記）で保持される。
 * 本モジュールがそれを SDL_Keycode へ解決し、入力層（game.c）と
 * 描画層（playview.c のキーキャップ表示）が使う形に変換する。
 * 解決できない名前はそのモード/レーンの既定名で再解決し、それでも
 * 駄目なら SDLK_UNKNOWN（未割り当て扱い）になる。
 */
#ifndef F169_KEYCFG_H
#define F169_KEYCFG_H

#include <SDL.h>
#include "config.h"

/* key_mode の全レーンについて割当キーを解決し out[lane] に書く。
 * そのモードで使わないレーンは SDLK_UNKNOWN */
void keycfg_resolve(const Config *cfg, int key_mode,
                    SDL_Keycode out[CONFIG_KEY_LANES]);

/* 押されたキーに対応するレーンを返す。対象外は -1。
 * key_mode は譜面のキー数（5/7/9/10/14） */
int keycfg_lane_for_key(const Config *cfg, int key_mode, SDL_Keycode key);

/* キーキャップ表示用の短いラベルを作る（"Left Shift"→"SHIFT"、
 * "Space"→"SPACE"、英字は大文字化、それ以外はそのまま） */
void keycfg_display_label(const char *name, char *out, int out_size);

#endif /* F169_KEYCFG_H */
