/*
 * fontpath.c - フォントファイルのプラットフォーム解決（実装）
 * 探索順の仕様は fontpath.h 参照。
 */

#include "fontpath.h"
#include "devhooks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

static int file_exists(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fclose(fp);
    return 1;
}

static int try_path(const char *path, char *out, size_t out_size)
{
    if (!path || !file_exists(path)) return 0;
    snprintf(out, out_size, "%s", path);
    return 1;
}

/* 同梱フォントのファイル名候補（assets/fonts/ 直下） */
static const char *const BUNDLED_REGULAR[] = {
    "noto-jp.ttf",
    "NotoSansJP-Regular.otf",
    "NotoSansCJK-Regular.ttc",
    "font.ttf",
    "font.otf",
    "regular.ttf",
    NULL
};
static const char *const BUNDLED_BOLD[] = {
    "noto-jp-bold.ttf",
    "NotoSansJP-Bold.otf",
    "NotoSansCJK-Bold.ttc",
    "font-bold.ttf",
    "font-bold.otf",
    "bold.ttf",
    NULL
};

/* assets/fonts/ を「カレント基準」「実行ファイル基準」
 * 「実行ファイルの1つ上基準（build/ から実行する場合）」で探す */
static int find_bundled(const char *const *names, char *out, size_t out_size)
{
    char buf[1200];
    char *base = SDL_GetBasePath();   /* 末尾に '/' が付く。NULL の場合あり */
    for (int i = 0; names[i]; i++) {
        snprintf(buf, sizeof buf, "assets/fonts/%s", names[i]);
        if (try_path(buf, out, out_size)) { SDL_free(base); return 1; }
        if (base) {
            snprintf(buf, sizeof buf, "%sassets/fonts/%s", base, names[i]);
            if (try_path(buf, out, out_size)) { SDL_free(base); return 1; }
            snprintf(buf, sizeof buf, "%s../assets/fonts/%s", base, names[i]);
            if (try_path(buf, out, out_size)) { SDL_free(base); return 1; }
        }
    }
    SDL_free(base);
    return 0;
}

/* OS 標準フォント候補 */
static const char *const SYSTEM_REGULAR[] = {
#if defined(__APPLE__)
    "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc",
    "/System/Library/Fonts/Hiragino Sans W3.ttc",
    "/Library/Fonts/Arial Unicode.ttf",
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
#else
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
    NULL
};
static const char *const SYSTEM_BOLD[] = {
#if defined(__APPLE__)
    "/System/Library/Fonts/ヒラギノ角ゴシック W6.ttc",
    "/System/Library/Fonts/Hiragino Sans W6.ttc",
    "/Library/Fonts/Arial Unicode.ttf",
    "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
#else
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Bold.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
#endif
    NULL
};

static int find_in_list(const char *const *list, char *out, size_t out_size)
{
    for (int i = 0; list[i]; i++)
        if (try_path(list[i], out, out_size)) return 1;
    return 0;
}

int fontpath_find(int bold, char *out, size_t out_size)
{
    if (!out || out_size == 0) return 0;
    out[0] = '\0';

    /* 1. 環境変数の明示指定 */
    const char *env = FUEKEY_DEV_GETENV(bold ? "FUEKEY169_FONT_BOLD" : "FUEKEY169_FONT");
    if (env && try_path(env, out, out_size)) return 1;

    /* 2. 同梱フォント（assets/fonts/） */
    if (find_bundled(bold ? BUNDLED_BOLD : BUNDLED_REGULAR, out, out_size))
        return 1;

    /* 3. OS 標準フォント */
    if (find_in_list(bold ? SYSTEM_BOLD : SYSTEM_REGULAR, out, out_size))
        return 1;

    /* 4. 太字の代替: 通常ウェイト（同梱→標準の順）で代替する */
    if (bold) {
        if (find_bundled(BUNDLED_REGULAR, out, out_size)) return 1;
        if (find_in_list(SYSTEM_REGULAR, out, out_size)) return 1;
    }
    out[0] = '\0';
    return 0;
}
