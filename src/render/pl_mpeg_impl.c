/*
 * pl_mpeg_impl.c - pl_mpeg（MIT）の実装 TU。
 * 単一ヘッダライブラリのため、PLM_IMPLEMENTATION を定義して
 * ここでのみ実体化する。出典とライセンスは third_party/pl_mpeg.h
 * 先頭の表記（SPDX-License-Identifier: MIT、Dominic Szablewski）を参照。
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define PL_MPEG_IMPLEMENTATION
#include "third_party/pl_mpeg.h"
