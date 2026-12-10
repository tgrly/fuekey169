/*
 * preview_test — ホバープレビュー（同期ウィンドウ）の検証ハーネス。
 *
 *   preview_test <chart> <cache_dir>
 *
 * fuekey169_preview_info / _audio / _gif を呼び、結果を表示する。
 * 既存 preview の照合・要所生成・GIF 生成の実地確認用。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core_bridge.h"

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: preview_test <chart> <cache_dir>\n");
        return 2;
    }
    FuekeyPreviewInfo info;
    memset(&info, 0, sizeof info);
    int ok = fuekey169_preview_info(argv[1], argv[2], &info);
    printf("info: ok=%d start=%.0fms len=%.0fms source=%d corr=%.3f\n",
           ok, info.window_start_ms, info.window_len_ms,
           info.source, info.match_corr);
    const char *a = fuekey169_preview_audio(argv[1], argv[2]);
    printf("audio: %s\n", a ? a : "(null)");
    const char *g = fuekey169_preview_gif(argv[1], argv[2]);
    printf("gif: %s\n", g ? g : "(null)");
    const char *t = fuekey169_thumbnail_any(argv[1], argv[2]);
    printf("thumb_any: %s\n", t ? t : "(null)");
    return ok ? 0 : 1;
}
