/*
 * config.c - 設定ファイルの読み書き。方針は config.h 参照。
 * Miyoo版 config.c のパース/保存構造（key=value、未知キー無視、
 * 項目ごとのクランプ）を移植し、項目だけ macOS 用に入れ替えた。
 */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HS_MIN 0.25
#define HS_MAX 4.0
#define OFFSET_MIN (-200)
#define OFFSET_MAX 200

static double clamp_hs(double v)
{
    if (v < HS_MIN) return HS_MIN;
    if (v > HS_MAX) return HS_MAX;
    return v;
}

static int clamp_hs_mode(int v)
{
    return v == 1 ? 1 : 0;   /* 0=倍率（旧式）/ 1=表示時間（新基準） */
}

static int clamp_display_ms(int v)
{
    if (v < HS_DISPLAY_MS_MIN) return HS_DISPLAY_MS_MIN;
    if (v > HS_DISPLAY_MS_MAX) return HS_DISPLAY_MS_MAX;
    return v;
}

int config_display_ms_for_hispeed(double hispeed)
{
    if (hispeed <= 0.0) hispeed = 1.0;
    return (int)(HS_LANE_HEIGHT_PX / (HS_BASE_PX_PER_MS * hispeed) + 0.5);
}

double config_hispeed_for_display_ms(int display_ms)
{
    display_ms = clamp_display_ms(display_ms);
    return HS_LANE_HEIGHT_PX / (HS_BASE_PX_PER_MS * (double)display_ms);
}

double config_effective_hispeed(const Config *cfg)
{
    if (!cfg) return 1.0;
    if (cfg->hs_mode == 1)
        return config_hispeed_for_display_ms(cfg->display_time_ms);
    return cfg->hispeed;
}

static int clamp_offset(int v)
{
    if (v < OFFSET_MIN) return OFFSET_MIN;
    if (v > OFFSET_MAX) return OFFSET_MAX;
    return v;
}

static int clamp_volume(int v)
{
    if (v < 10) return 10;
    if (v > 100) return 100;
    return v;
}

static int clamp_columns(int v)
{
    return v == 4 ? 4 : 3;   /* 3/4 以外は既定の 3 に倒す */
}

static int clamp_upscale(int v)
{
    /* 0=OFF / 1=ON（2026-12-08 本人指示で ON/OFF のみに変更）。
     * 旧値の 2 / 4（倍率指定）は ON へ移行する */
    return v > 0 ? 1 : 0;
}

static int clamp_upscale_model(int v)
{
    if (v >= 0 && v <= 2) return v;
    return 0;   /* 範囲外は既定の animevideov3 に倒す */
}

static int clamp_margin_mode(int v)
{
    if (v >= 0 && v <= 4) return v;
    return 4;   /* 範囲外は既定の案4（ぼかし拡散）に倒す */
}

static int clamp_header_mode(int v)
{
    return v == 0 ? 0 : 1;   /* 0=A（消す）、それ以外は既定の 1=B（移す） */
}

static int clamp_judge_y(int v)
{
    if (v < -120) return -120;
    if (v > 120) return 120;
    return v;
}

static int clamp_scratch_pos(int v)
{
    return v == 1 ? 1 : 0;   /* 0=左端（既定）/ 1=右端 */
}

static int clamp_language(int v)
{
    /* Miyoo版と同じ: 範囲外は既定の日本語に倒す */
    return (v >= 0 && v < LANG_COUNT) ? v : LANG_JP;
}

int config_scratch_right(const Config *cfg, int key_mode)
{
    if (!cfg) return 0;
    if (key_mode == 5) return clamp_scratch_pos(cfg->scratch_pos_5);
    if (key_mode == 7) return clamp_scratch_pos(cfg->scratch_pos_7);
    return 0;   /* 対象は 5/7keys のみ */
}

/* ---------------- キーコンフィグ ----------------
 * レーン番号は bms.h の体系: SP は白1=0 黒1=1 白2=2 黒2=3 白3=4
 * スクラッチ=5 黒3=6 白4=7。PMS は K1..K9 = 0..8。DP の 2P 側は
 * +9（白1=9 … スクラッチ=14 黒3=15 白4=16）。
 * キー名は SDL_GetKeyName の表記に合わせる（解決は keycfg.c）。
 *
 * 既定配置の考え方:
 *   5/7keys: Miyoo版以来の既定（Shift+Z S X D C F G）をそのまま踏襲
 *   9keys PMS: 両手ホームポジション（左 A S D F／中央 Space／
 *     右 H J K L）。スクラッチは無い
 *   10/14keys DP: 1P は SP と同じ、2P は右手側（H J K L ; ' /）＋
 *     右 Shift を 2P スクラッチにする。画面上の 2P は鏡像配置
 *     （スクラッチが右端）なので、キーも左→右に W1.. の順で並ぶ */
static const int KEY_MODES[CONFIG_KEY_MODE_COUNT] = { 5, 7, 9, 10, 14 };

static const char *const KEY_DEFAULTS[CONFIG_KEY_MODE_COUNT]
                                     [CONFIG_KEY_LANES] = {
    /* 5keys */
    { "Z", "S", "X", "D", "C", "Left Shift" },
    /* 7keys */
    { "Z", "S", "X", "D", "C", "Left Shift", "F", "G" },
    /* 9keys PMS: K1..K9 */
    { "A", "S", "D", "F", "Space", "H", "J", "K", "L" },
    /* 10keys DP: 1P（5keys と同じ）＋ 2P */
    { "Z", "S", "X", "D", "C", "Left Shift", "", "",
      "", "H", "J", "K", "L", ";", "Right Shift" },
    /* 14keys DP: 1P（7keys と同じ）＋ 2P */
    { "Z", "S", "X", "D", "C", "Left Shift", "F", "G",
      "", "H", "J", "K", "L", ";", "Right Shift", "'", "/" },
};

int config_key_mode_index(int key_mode)
{
    for (int i = 0; i < CONFIG_KEY_MODE_COUNT; i++)
        if (KEY_MODES[i] == key_mode) return i;
    return -1;
}

int config_key_mode_at(int index)
{
    if (index < 0 || index >= CONFIG_KEY_MODE_COUNT) return -1;
    return KEY_MODES[index];
}

const char *config_key_default_name(int key_mode, int lane)
{
    int mi = config_key_mode_index(key_mode);
    if (mi < 0 || lane < 0 || lane >= CONFIG_KEY_LANES) return "";
    /* 初期化子の無いレーンは NULL なので空文字に倒す */
    return KEY_DEFAULTS[mi][lane] ? KEY_DEFAULTS[mi][lane] : "";
}

static void config_key_defaults(Config *cfg)
{
    for (int m = 0; m < CONFIG_KEY_MODE_COUNT; m++)
        for (int l = 0; l < CONFIG_KEY_LANES; l++)
            snprintf(cfg->key_bind[m][l], CONFIG_KEY_NAME_LEN,
                     "%s", KEY_DEFAULTS[m][l] ? KEY_DEFAULTS[m][l] : "");
}

void config_defaults(Config *cfg)
{
    cfg->hispeed = 1.0;
    cfg->hs_mode = 0;
    cfg->display_time_ms = HS_DISPLAY_MS_DEFAULT;
    cfg->offset_ms = 0;
    cfg->master_volume = 100;
    cfg->show_fast_slow = 1;   /* FAST/SLOW は既定 ON（2026-12-19） */
    cfg->random_mode = 0;
    cfg->language = LANG_JP;
    cfg->tile_columns = 3;
    cfg->upscale_mode = 0;
    cfg->upscale_model = 0;
    cfg->dark_mode = 0;
    cfg->bga_margin_mode = 4;
    cfg->header_mode = 1;
    cfg->autoplay = 0;
    cfg->judge_y_offset = 0;
    cfg->scratch_pos_5 = 0;
    cfg->scratch_pos_7 = 0;
    cfg->auto_open_library = 0;
    cfg->play_movie = 1;   /* プレイ動画は既定 ON（2026-12-19） */
    cfg->gen_bga = 1;   /* 生成映像は既定 ON（2026-12-19） */
    cfg->library_path[0] = '\0';
    config_key_defaults(cfg);
}

int config_load(Config *cfg, const char *path)
{
    config_defaults(cfg);
    FILE *fp = fopen(path, "r");
    if (!fp) return 1;   /* 無ければ既定値 */

    int seen_display_ms = 0;   /* display_time_ms キーがあったか */
    int seen_language_set = 0; /* 言語の移行印があったか */
    int seen_fast_slow_set = 0; /* FAST/SLOW の移行印があったか */
    char line[1280];
    while (fgets(line, sizeof(line), fp)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        while (*val == ' ' || *val == '\t') val++;
        size_t n = strlen(val);
        while (n > 0 && (val[n - 1] == '\n' || val[n - 1] == '\r' ||
                         val[n - 1] == ' ' || val[n - 1] == '\t'))
            val[--n] = '\0';

        if (strcmp(key, "hispeed") == 0) {
            cfg->hispeed = clamp_hs(atof(val));
        } else if (strcmp(key, "hs_mode") == 0) {
            cfg->hs_mode = clamp_hs_mode(atoi(val));
        } else if (strcmp(key, "display_time_ms") == 0) {
            cfg->display_time_ms = clamp_display_ms(atoi(val));
            seen_display_ms = 1;
        } else if (strcmp(key, "offset_ms") == 0) {
            cfg->offset_ms = clamp_offset(atoi(val));
        } else if (strcmp(key, "master_volume") == 0) {
            cfg->master_volume = clamp_volume(atoi(val));
        } else if (strcmp(key, "show_fast_slow") == 0) {
            cfg->show_fast_slow = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "show_fast_slow_set") == 0) {
            seen_fast_slow_set = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "random_mode") == 0) {
            cfg->random_mode = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "language") == 0) {
            cfg->language = clamp_language(atoi(val));
        } else if (strcmp(key, "language_set") == 0) {
            seen_language_set = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "tile_columns") == 0) {
            cfg->tile_columns = clamp_columns(atoi(val));
        } else if (strcmp(key, "upscale_mode") == 0) {
            cfg->upscale_mode = clamp_upscale(atoi(val));
        } else if (strcmp(key, "upscale_model") == 0) {
            cfg->upscale_model = clamp_upscale_model(atoi(val));
        } else if (strcmp(key, "dark_mode") == 0) {
            cfg->dark_mode = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "bga_margin_mode") == 0) {
            cfg->bga_margin_mode = clamp_margin_mode(atoi(val));
        } else if (strcmp(key, "gauge_orientation") == 0) {
            /* 廃止済みキー（横ゲージ撤廃 2026-12-06）: 保存済み
             * ファイルに残っていても無害に無視する（後方互換） */
        } else if (strcmp(key, "header_mode") == 0) {
            cfg->header_mode = clamp_header_mode(atoi(val));
        } else if (strcmp(key, "autoplay") == 0) {
            cfg->autoplay = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "judge_y_offset") == 0) {
            cfg->judge_y_offset = clamp_judge_y(atoi(val));
        } else if (strcmp(key, "scratch_pos_5") == 0) {
            cfg->scratch_pos_5 = clamp_scratch_pos(atoi(val));
        } else if (strcmp(key, "scratch_pos_7") == 0) {
            cfg->scratch_pos_7 = clamp_scratch_pos(atoi(val));
        } else if (strcmp(key, "auto_open_library") == 0) {
            cfg->auto_open_library = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "play_movie") == 0) {
            cfg->play_movie = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "gen_bga") == 0) {
            /* 旧キー genbga（廃止済み）は未知キーとして無視され、
             * ここには来ない */
            cfg->gen_bga = atoi(val) ? 1 : 0;
        } else if (strcmp(key, "library_path") == 0) {
            snprintf(cfg->library_path, sizeof(cfg->library_path),
                     "%s", val);
        } else if (strncmp(key, "key_", 4) == 0) {
            /* key_<キー数>_<レーン>=<キー名> */
            int mode = 0, lane = -1;
            if (sscanf(key + 4, "%d_%d", &mode, &lane) == 2) {
                int mi = config_key_mode_index(mode);
                if (mi >= 0 && lane >= 0 && lane < CONFIG_KEY_LANES &&
                    KEY_DEFAULTS[mi][lane] &&
                    KEY_DEFAULTS[mi][lane][0] != '\0' && val[0] != '\0')
                    snprintf(cfg->key_bind[mi][lane],
                             CONFIG_KEY_NAME_LEN, "%s", val);
            }
        }
        /* 未知キーは無視する */
    }
    fclose(fp);
    /* display_time_ms キーが無い旧ファイルでは、現在の倍率から
     * 換算して初期化する（方式を切り替えた初回でも落下速度が
     * 跳ばないように） */
    if (!seen_display_ms)
        cfg->display_time_ms = clamp_display_ms(
            config_display_ms_for_hispeed(cfg->hispeed));
    /* 言語の移行（2026-12-10）: i18n 取り込み前のビルドは
     * language=0 を意味なく書き出していた（設定 UI 自体が無く、
     * 利用者が選んだ値ではあり得ない）。移行印（language_set）が
     * 無いファイルの language は信用せず、既定の日本語に倒す。
     * 移行印は次回の保存で書き出される（config_save 参照）ため、
     * 以後は利用者が選んだ値（英語=0 を含む）がそのまま残る */
    if (!seen_language_set)
        cfg->language = LANG_JP;
    /* FAST/SLOW の移行（2026-12-19）: 設定画面へ出す前は描画側が
     * 常時表示で show_fast_slow は未使用だった（旧ビルドは既定の
     * 0 を無条件に書き出していた）。移行印が無いファイルの値は
     * 利用者が選んだものではあり得ないため、現行挙動どおり
     * ON に倒す。移行印は次回の保存で書き出される */
    if (!seen_fast_slow_set)
        cfg->show_fast_slow = 1;
    return 1;
}

int config_save(const Config *cfg, const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return 0;
    fprintf(fp, "# fuekey169 config\n");
    fprintf(fp, "hispeed=%.2f\n", cfg->hispeed);
    fprintf(fp, "hs_mode=%d\n", clamp_hs_mode(cfg->hs_mode));
    fprintf(fp, "display_time_ms=%d\n",
            clamp_display_ms(cfg->display_time_ms));
    fprintf(fp, "offset_ms=%d\n", cfg->offset_ms);
    fprintf(fp, "master_volume=%d\n", cfg->master_volume);
    fprintf(fp, "show_fast_slow=%d\n", cfg->show_fast_slow ? 1 : 0);
    fprintf(fp, "show_fast_slow_set=1\n");   /* FAST/SLOW の移行印 */
    fprintf(fp, "random_mode=%d\n", cfg->random_mode);
    fprintf(fp, "language=%d\n", clamp_language(cfg->language));
    fprintf(fp, "language_set=1\n");   /* 言語の移行印（config_load 参照） */
    fprintf(fp, "tile_columns=%d\n", cfg->tile_columns);
    fprintf(fp, "upscale_mode=%d\n", cfg->upscale_mode);
    fprintf(fp, "upscale_model=%d\n", cfg->upscale_model);
    fprintf(fp, "dark_mode=%d\n", cfg->dark_mode);
    fprintf(fp, "bga_margin_mode=%d\n", cfg->bga_margin_mode);
    fprintf(fp, "header_mode=%d\n", cfg->header_mode);
    fprintf(fp, "autoplay=%d\n", cfg->autoplay);
    fprintf(fp, "judge_y_offset=%d\n", cfg->judge_y_offset);
    fprintf(fp, "scratch_pos_5=%d\n",
            clamp_scratch_pos(cfg->scratch_pos_5));
    fprintf(fp, "scratch_pos_7=%d\n",
            clamp_scratch_pos(cfg->scratch_pos_7));
    fprintf(fp, "auto_open_library=%d\n", cfg->auto_open_library);
    fprintf(fp, "play_movie=%d\n", cfg->play_movie ? 1 : 0);
    fprintf(fp, "gen_bga=%d\n", cfg->gen_bga ? 1 : 0);
    if (cfg->library_path[0])
        fprintf(fp, "library_path=%s\n", cfg->library_path);
    for (int m = 0; m < CONFIG_KEY_MODE_COUNT; m++)
        for (int l = 0; l < CONFIG_KEY_LANES; l++)
            if (cfg->key_bind[m][l][0])
                fprintf(fp, "key_%d_%d=%s\n", KEY_MODES[m], l,
                        cfg->key_bind[m][l]);
    return fclose(fp) == 0;
}
