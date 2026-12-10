/*
 * pathutil_test.c - 親フォルダフォールバック（sabun 形式の差分譜面
 * 対応、path_resolve_parent）の検証。
 *
 * 検証範囲:
 *   1. path_resolve_parent の単体動作: 親で解決／祖父で解決／
 *      見つからない場合は従来パスを返す／親側の大文字小文字違い／
 *      親側の拡張子差し替え（.wav→.ogg）／カウンタは定義パス単位で
 *      初回のみ増える
 *   2. 統合: サブフォルダ内の譜面を bank_load し、親・祖父フォルダ
 *      の音源が loaded になること（BEST OF BM98 の NOBGA/ や
 *      _other_bms/10key/ と同じ構造を一時フォルダで再現する）
 *
 * 使い方: pathutil_test （引数なし。一時フォルダは TMPDIR 配下）
 * 終了コード: 0 = 全検証パス、1 = 検証失敗
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <SDL.h>

#include "bms.h"
#include "sound.h"
#include "pathutil.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static void join(char *out, size_t cap, const char *a, const char *b)
{
    snprintf(out, cap, "%s/%s", a, b);
}

static void write_bytes(const char *path, const void *data, size_t n)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) { fprintf(stderr, "cannot write %s\n", path); exit(2); }
    fwrite(data, 1, n, fp);
    fclose(fp);
}

static void write_text(const char *path, const char *text)
{
    write_bytes(path, text, strlen(text));
}

/* 44.1kHz 16bit モノラル、100フレームの最小 WAV を書く */
static void write_wav(const char *path)
{
    unsigned char buf[44 + 200];
    memset(buf, 0, sizeof buf);
    memcpy(buf + 0, "RIFF", 4);
    unsigned int riff_size = 36 + 200;
    memcpy(buf + 4, &riff_size, 4);
    memcpy(buf + 8, "WAVEfmt ", 8);
    unsigned int fmt_size = 16, rate = 44100, byte_rate = 44100 * 2;
    unsigned short fmt = 1, ch = 1, block = 2, bits = 16;
    memcpy(buf + 16, &fmt_size, 4);
    memcpy(buf + 20, &fmt, 2);
    memcpy(buf + 22, &ch, 2);
    memcpy(buf + 24, &rate, 4);
    memcpy(buf + 28, &byte_rate, 4);
    memcpy(buf + 32, &block, 2);
    memcpy(buf + 34, &bits, 2);
    memcpy(buf + 36, "data", 4);
    unsigned int data_size = 200;
    memcpy(buf + 40, &data_size, 4);
    write_bytes(path, buf, sizeof buf);
}

int main(void)
{
    if (SDL_Init(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 2;
    }

    char base[512];
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(base, sizeof base, "%s/f169parentfbXXXXXX", tmp);
    if (!mkdtemp(base)) { perror("mkdtemp"); return 2; }

    char song[600], sub[600], p[700], out[1200];
    join(song, sizeof song, base, "song");
    join(sub, sizeof sub, song, "sub");
    mkdir(song, 0777);
    mkdir(sub, 0777);

    /* 素材配置: shared.wav=親、deep.wav=祖父、UP.WAV=親（CI確認用）、
     * swap.ogg=親（拡張子差し替え確認用。中身は解決確認だけなので
     * ダミーでよい） */
    join(p, sizeof p, song, "shared.wav"); write_wav(p);
    join(p, sizeof p, base, "deep.wav");   write_wav(p);
    join(p, sizeof p, song, "UP.WAV");     write_wav(p);
    join(p, sizeof p, song, "swap.ogg");   write_text(p, "dummy");

    printf("-- path_resolve_parent: unit --\n");
    path_resolve_ci_cache_clear();

    join(p, sizeof p, sub, "shared.wav");
    CHECK(path_resolve_ci(p, out, sizeof out) == 0,
          "chart dir alone cannot resolve shared.wav");
    CHECK(path_resolve_parent(p, sub, out, sizeof out) == 1,
          "parent fallback resolves shared.wav");
    char expect[700];
    join(expect, sizeof expect, song, "shared.wav");
    CHECK(strcmp(out, expect) == 0, "resolved to parent path (%s)", out);

    join(p, sizeof p, sub, "deep.wav");
    CHECK(path_resolve_parent(p, sub, out, sizeof out) == 1,
          "parent fallback resolves deep.wav at grandparent");
    join(expect, sizeof expect, base, "deep.wav");
    CHECK(strcmp(out, expect) == 0, "resolved to grandparent path (%s)", out);

    join(p, sizeof p, sub, "none.wav");
    CHECK(path_resolve_parent(p, sub, out, sizeof out) == 0,
          "missing file stays unresolved");
    CHECK(strcmp(out, p) == 0, "unresolved returns original path");

    join(p, sizeof p, sub, "up.wav");
    CHECK(path_resolve_parent(p, sub, out, sizeof out) == 1,
          "parent fallback resolves case-differing name");
    join(expect, sizeof expect, song, "UP.WAV");
    CHECK(strcmp(out, expect) == 0, "resolved to actual case (%s)", out);

    join(p, sizeof p, sub, "swap.wav");
    CHECK(path_resolve_parent(p, sub, out, sizeof out) == 1,
          "parent fallback resolves extension-swapped name");
    join(expect, sizeof expect, song, "swap.ogg");
    CHECK(strcmp(out, expect) == 0, "resolved to .ogg in parent (%s)", out);

    CHECK(path_resolve_parent_fallback_count() == 4,
          "fallback counter counts 4 unique defs (got %d)",
          path_resolve_parent_fallback_count());
    join(p, sizeof p, sub, "shared.wav");
    CHECK(path_resolve_parent(p, sub, out, sizeof out) == 1,
          "second resolve of same def still succeeds");
    CHECK(path_resolve_parent_fallback_count() == 4,
          "fallback counter does not double count (got %d)",
          path_resolve_parent_fallback_count());

    printf("-- bank_load: chart in subfolder, sounds in parent/grandparent --\n");
    char chart_path[700];
    join(chart_path, sizeof chart_path, sub, "chart.bms");
    write_text(chart_path,
        "#PLAYER 1\n"
        "#TITLE parent fallback test\n"
        "#BPM 120\n"
        "#PLAYLEVEL 1\n"
        "#TOTAL 100\n"
        "#WAV01 shared.wav\n"
        "#WAV02 deep.wav\n"
        "\n"
        "#00111:01\n"
        "#00112:02\n");
    char err[256];
    BmsChart *c = bms_load(chart_path, err, sizeof err);
    CHECK(c != NULL, "chart loads (%s)", c ? "ok" : err);
    if (c) {
        SoundBank *bank = calloc(1, sizeof(SoundBank));
        char berr[256] = { 0 };
        int ok = bank_load(bank, c, berr, sizeof berr);
        printf("  loaded=%d failed=%d (%s)\n",
               bank->loaded_count, bank->failed_count, berr);
        CHECK(ok == 1, "bank_load returns success");
        CHECK(bank->loaded_count == 2,
              "both parent/grandparent sounds loaded (got %d)",
              bank->loaded_count);
        CHECK(bank->failed_count == 0,
              "no failures (got %d)", bank->failed_count);
        bank_free(bank);
        free(bank);
        bms_free(c);
    }

    printf(failures ? "pathutil_test: %d FAILURES\n" : "pathutil_test: all ok\n",
           failures);
    return failures ? 1 : 0;
}
