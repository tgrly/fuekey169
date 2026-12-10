/*
 * i18n_test.c - 表示言語（i18n + config の language）の検証。
 *
 *   ./build/i18n_test <tmpdir>
 *
 * 確認すること:
 *   - 既定は日本語で、tr() は原文をそのまま返す
 *   - EN/ZH/KO で翻訳表の文言が切り替わり、表に無い文字列は
 *     原文のまま返る。範囲外の言語指定は日本語に倒れる
 *   - 言語名は endonym で、並びは EN → ZH → JP → KO
 *   - config の既定 language は LANG_JP
 *   - 移行: language_set の無い旧ファイルの language=0 は
 *     信用されず日本語になる（他の設定値は保持される）。
 *     保存すると language_set=1 が刻まれ、以後は利用者が
 *     選んだ値（英語=0 を含む）がそのまま読み戻せる
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "i18n.h"

static int failures = 0;

static void expect_str(const char *what, const char *got,
                       const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s: got \"%s\", want \"%s\"\n", what, got, want);
        failures++;
    } else {
        printf("ok   %s -> \"%s\"\n", what, got);
    }
}

static void expect_int(const char *what, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: got %d, want %d\n", what, got, want);
        failures++;
    } else {
        printf("ok   %s = %d\n", what, got);
    }
}

static void write_file(const char *path, const char *text)
{
    FILE *fp = fopen(path, "w");
    if (!fp) { perror("fopen"); exit(2); }
    fputs(text, fp);
    fclose(fp);
}

static int file_contains(const char *path, const char *needle)
{
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof buf - 1, fp);
    buf[n] = '\0';
    fclose(fp);
    return strstr(buf, needle) != NULL;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: i18n_test <tmpdir>\n");
        return 2;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/i18n_cfg.txt", argv[1]);

    /* --- tr() の基本 --- */
    i18n_set_language(LANG_JP);
    expect_str("JP は原文", tr("設定"), "設定");
    i18n_set_language(LANG_EN);
    expect_str("EN 設定", tr("設定"), "Settings");
    expect_str("EN 表示言語を切り替える", tr("表示言語を切り替える"),
               "Switch display language");
    expect_str("EN ロード工程", tr("音源を読み込んでいます"),
               "Loading sounds");
    expect_str("EN 表に無い文字列は原文", tr("表に無い文言"),
               "表に無い文言");
    expect_str("EN 元々英語の文言は対象外", tr("Settings."),
               "Settings.");
    i18n_set_language(LANG_ZH);
    expect_str("ZH 設定", tr("設定"), "设置");
    expect_str("ZH お気に入りはまだありません",
               tr("お気に入りはまだありません"), "暂无收藏");
    i18n_set_language(LANG_KO);
    expect_str("KO 設定", tr("設定"), "설정");
    expect_str("KO 表示言語", tr("表示言語"), "표시 언어");
    i18n_set_language(99);
    expect_int("範囲外は日本語に倒れる", i18n_language(), LANG_JP);
    i18n_set_language(-1);
    expect_int("負値も日本語に倒れる", i18n_language(), LANG_JP);

    /* --- 言語名（endonym）と並び --- */
    expect_str("名前 EN", i18n_language_name(LANG_EN), "English");
    expect_str("名前 ZH", i18n_language_name(LANG_ZH), "简体中文");
    expect_str("名前 JP", i18n_language_name(LANG_JP), "日本語");
    expect_str("名前 KO", i18n_language_name(LANG_KO), "한국어");
    expect_int("値体系 EN", LANG_EN, 0);
    expect_int("値体系 ZH", LANG_ZH, 1);
    expect_int("値体系 JP", LANG_JP, 2);
    expect_int("値体系 KO", LANG_KO, 3);

    /* --- config の既定と移行 --- */
    Config cfg;
    config_defaults(&cfg);
    expect_int("config 既定は日本語", cfg.language, LANG_JP);

    /* 旧ファイル（移行印なし、language=0 は旧ビルドの無条件書出） */
    write_file(path,
               "# fuekey169 config\n"
               "hispeed=1.50\n"
               "language=0\n"
               "dark_mode=1\n");
    config_load(&cfg, path);
    expect_int("旧ファイルの language=0 は日本語へ移行",
               cfg.language, LANG_JP);
    if (cfg.hispeed < 1.49 || cfg.hispeed > 1.51) {
        printf("FAIL hispeed 保持: got %.2f\n", cfg.hispeed);
        failures++;
    } else {
        printf("ok   hispeed 保持 = %.2f\n", cfg.hispeed);
    }
    expect_int("dark_mode 保持", cfg.dark_mode, 1);

    /* 保存で移行印が刻まれる */
    if (!config_save(&cfg, path)) {
        printf("FAIL config_save\n");
        failures++;
    }
    expect_int("保存に language=2",
               file_contains(path, "language=2\n"), 1);
    expect_int("保存に language_set=1",
               file_contains(path, "language_set=1\n"), 1);

    /* 移行印ありで英語（0）を選んだ場合はそのまま読み戻せる */
    write_file(path,
               "# fuekey169 config\n"
               "language=0\n"
               "language_set=1\n");
    config_load(&cfg, path);
    expect_int("移行印ありの language=0 は英語として保持",
               cfg.language, LANG_EN);

    /* 範囲外は日本語に倒れる */
    write_file(path,
               "# fuekey169 config\n"
               "language=9\n"
               "language_set=1\n");
    config_load(&cfg, path);
    expect_int("範囲外 language は日本語", cfg.language, LANG_JP);

    if (failures) {
        printf("i18n_test: %d FAILURES\n", failures);
        return 1;
    }
    printf("i18n_test: ALL PASS\n");
    return 0;
}
