/*
 * devhooks.h - 開発用環境変数フックの有効/無効の切り替え。
 *
 * C コア側のチューニング／テスト用環境変数（FUEKEY_SND_*、
 * FUEKEY_QOACACHE_DIR、FUEKEY169_FONT / FUEKEY169_FONT_BOLD、
 * FUEKEY169_PLAY_LOG、FUEKEY169_UPSCALE_CACHE）は、Swift 側の
 * 開発用フックと同じ考え方で、開発ビルドでのみ有効にする。
 * 配布（release）ビルドでは FUEKEY_DEV_GETENV が常に NULL を
 * 返し、環境変数名の文字列自体もバイナリに含まれない。
 *
 * 有効化条件:
 *   - DEBUG 定義時、または FUEKEY169_DEV_HOOKS 定義時
 *   - app/macos/build_app.sh は debug ビルドと
 *     FUEKEY169_DEV_HOOKS=1 のときに -DFUEKEY169_DEV_HOOKS を渡す
 *   - Makefile のテストビルドは常に定義する（テストが
 *     FUEKEY169_UPSCALE_CACHE 等に依存するため）
 *
 * HOME のような通常の環境変数は対象外で、直接 getenv する。
 * アプリ内部の受け渡し（アップスケールキャッシュの場所など）は
 * 環境変数ではなくブリッジ API（movie_set_upscale_cache_dir 等）
 * を使うこと。
 */

#ifndef F169_DEVHOOKS_H
#define F169_DEVHOOKS_H

#include <stdlib.h>

#if defined(DEBUG) || defined(FUEKEY169_DEV_HOOKS)
#define FUEKEY_DEV_GETENV(name) getenv(name)
#else
#define FUEKEY_DEV_GETENV(name) ((const char *)NULL)
#endif

#endif /* F169_DEVHOOKS_H */
