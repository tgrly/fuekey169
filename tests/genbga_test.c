/*
 * genbga_test.c - 生成映像（gen_bga）の C コア側検証
 *
 * 使い方: genbga_test <min7k.bms> [作業フォルダ]
 * SDL ダミードライバ＋ダミーオーディオで実行する想定
 * （Makefile の check）。
 *
 * やること:
 *   1. config の gen_bga（既定 ON・保存/再読込・旧キー genbga は
 *      無視されること）とブリッジ getter/setter
 *   2. fuekey169_chart_genbga_json: フィクスチャ min7k.bms
 *      （BGA 無し）で妥当な JSON・seed 範囲・structure が返ること。
 *      合成譜面（64小節、密度変化＋ブレイク＋フィル＋BPM変更）
 *      で主 BPM・sections・nokick・rolls・JSON エスケープ・
 *      hasBaseBga・stagefile を確認する
 *   3. ライブ注入（bga_inject_genbga_live）: 不正寸法では注入
 *      されず、正寸法では土台イベントが先頭に入り square 判定
 *      が立つこと。二重注入は拒否されること。未ロード土台
 *      イベント（#BMP 未定義・素材欠落）は除去され、レイヤー/
 *      ミスイベントは残ること。読み込めた土台 BGA がある場合
 *      は注入されず、イベントも変更されないこと。フレーム
 *      適用（bga_genbga_apply_frame、pitch 付き・寸法不一致は
 *      無視）も確認する
 *   4. セッション経路: game_set_genbga_live →
 *      game_begin_load（memset をまたぐ保持）→ game_finish_load
 *      で注入され、game_genbga_push_frame / game_pos_ms が
 *      使えること。ブリッジ経路（セッション無しでの
 *      fuekey169_game_set_genbga_live 設定、push/pos の転送、
 *      セッション無し時の無視・負値）でも開始できること
 *
 * 終了コード: 0 = 全検証パス、1 = 検証失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <SDL.h>

#include "bms.h"
#include "bmson.h"
#include "bga.h"
#include "playview.h"
#include "config.h"
#include "game.h"
#include "core_bridge.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

/* JSON 中の "key":数値 を取り出す（見つからなければ -1） */
static long json_long(const char *json, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    return strtol(p + strlen(pat), NULL, 10);
}

static int count_substr(const char *s, const char *sub)
{
    int n = 0;
    size_t len = strlen(sub);
    while ((s = strstr(s, sub)) != NULL) { n++; s += len; }
    return n;
}

static void write_file(const char *path, const char *text)
{
    FILE *fp = fopen(path, "w");
    if (fp) { fputs(text, fp); fclose(fp); }
}

/* 正方形の BMP を作る（注入の静止画代替素材） */
static int make_square_bmp(const char *path, int size)
{
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(
        0, size, size, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s) return 0;
    SDL_FillRect(s, NULL, 0xFF336699u);
    int ok = SDL_SaveBMP(s, path) == 0;
    SDL_FreeSurface(s);
    return ok;
}

/* 合成譜面: 64小節。密度の山谷（セクション境界・nokick・
 * ロール）と BPM 変更（主 BPM は初期値でない）を持つ。
 *   m0-7   疎（1打/小節）      m8-15  中（8打/小節）
 *   m16-23 疎（急落=nokick）   m24-29 中
 *   m30-31 16分フィル          m32-47 密（16打/小節）
 *   m48-49 空（急落=nokick）   m50-63 中
 * BPM は 100 で始まり m4 から 150（主 BPM は 150） */
static void write_synth_chart(const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return;
    fprintf(fp, "#PLAYER 1\n#GENRE synth-genre\n"
                "#TITLE Synth \"Quote\" \\ Song\n#ARTIST tester\n"
                "#BPM 100\n#BPM01 150\n#PLAYLEVEL 7\n#WAV01 key.wav\n\n");
    fprintf(fp, "#00408:01\n");   /* m4 で BPM 150 へ */
    for (int m = 0; m < 64; m++) {
        const char *pat;
        if (m < 8) pat = "01000000";                       /* 1打 */
        else if (m < 16) pat = "01000100010001000100010001000100";
        else if (m < 24) pat = "01000000";                 /* 1打 */
        else if (m < 30) pat = "01000100010001000100010001000100";
        else if (m < 32) pat = "01010101010101010101010101010101";
        else if (m < 48) pat = "01010101010101010101010101010101";
        else if (m < 50) continue;                         /* 空 */
        else pat = "01000100010001000100010001000100";
        fprintf(fp, "#%03d01:%s\n", m, pat);
    }
    fclose(fp);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <min7k.bms> [workdir]\n", argv[0]);
        return 2;
    }
    const char *fixture = argv[1];
    const char *work = argc > 2 ? argv[2] : "/tmp/f169genbgatest";
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", work);
    if (system(cmd) != 0) { fprintf(stderr, "mkdir failed\n"); return 2; }

    char path[1200], path2[1200];

    /* ---- 1. config の gen_bga ---- */
    printf("[config]\n");
    Config cfg;
    config_defaults(&cfg);
    CHECK(cfg.gen_bga == 1, "gen_bga defaults ON (%d)", cfg.gen_bga);

    snprintf(path, sizeof path, "%s/fuekey169.cfg", work);
    remove(path);
    config_load(&cfg, path);   /* 無いファイル = 既定値 */
    CHECK(cfg.gen_bga == 1, "missing file keeps gen_bga ON");
    cfg.gen_bga = 0;
    CHECK(config_save(&cfg, path) == 1, "config_save ok");
    config_load(&cfg, path);
    CHECK(cfg.gen_bga == 0, "gen_bga=0 round trip (%d)", cfg.gen_bga);

    /* 旧キー genbga は廃止済みで無視される（既定 ON のまま） */
    write_file(path, "genbga=0\n");
    config_load(&cfg, path);
    CHECK(cfg.gen_bga == 1, "legacy genbga key ignored (%d)",
          cfg.gen_bga);

    /* ブリッジ getter/setter（即保存される） */
    remove(path);
    CHECK(fuekey169_config_load(path) == 1, "bridge config_load ok");
    CHECK(fuekey169_config_gen_bga() == 1,
          "bridge gen_bga defaults ON (%d)", fuekey169_config_gen_bga());
    fuekey169_config_gen_bga_set(0);
    CHECK(fuekey169_config_gen_bga() == 0, "bridge gen_bga set OFF");
    config_load(&cfg, path);
    CHECK(cfg.gen_bga == 0, "bridge setter saved to file (%d)",
          cfg.gen_bga);
    fuekey169_config_gen_bga_set(1);

    /* ---- 2. 構造データ JSON（フィクスチャ） ---- */
    printf("[json fixture]\n");
    char *json = fuekey169_chart_genbga_json(fixture);
    CHECK(json != NULL, "genbga json returned for min7k");
    if (json) {
        printf("  json: %.240s...\n", json);
        CHECK(strstr(json, "\"title\":\"min7k fixture\"") != NULL,
              "title present");
        CHECK(strstr(json, "\"artist\":\"fuekey169\"") != NULL,
              "artist present");
        CHECK(json_long(json, "bpm") == 120, "bpm 120 (%ld)",
              json_long(json, "bpm"));
        CHECK(json_long(json, "durationMs") > 0, "durationMs > 0 (%ld)",
              json_long(json, "durationMs"));
        CHECK(json_long(json, "hasBaseBga") == 0,
              "hasBaseBga 0 for BGA-less chart");
        /* endMs（リザルト遷移時刻）は durationMs より先
         * （outro の曲情報表示を最後まで描くため） */
        CHECK(json_long(json, "endMs") >
              json_long(json, "durationMs"),
              "endMs > durationMs (%ld > %ld)",
              json_long(json, "endMs"),
              json_long(json, "durationMs"));
        long seed = json_long(json, "seed");
        CHECK(seed >= 200000 && seed <= 299999,
              "seed in 200000..299999 (%ld)", seed);
        CHECK(strstr(json, "\"stagefile\":\"\"") != NULL,
              "stagefile empty");
        CHECK(strstr(json, "\"onsetsMs\":[") != NULL &&
              strstr(json, "\"onsetsMs\":[]") == NULL,
              "onsetsMs non-empty");
        CHECK(strstr(json, "\"structure\":{\"sections\":[") != NULL,
              "structure.sections present");
        CHECK(count_substr(json, "\"label\":") >= 1,
              "at least one section");
        CHECK(strstr(json, "\"nokick\":[") != NULL &&
              strstr(json, "\"rolls\":[") != NULL &&
              strstr(json, "\"groups\":[") != NULL,
              "rhythm/groups present");
        /* seed は同じ譜面で安定する */
        char *json2 = fuekey169_chart_genbga_json(fixture);
        CHECK(json2 && json_long(json2, "seed") == seed,
              "seed stable across calls");
        free(json2);
        free(json);
    }
    CHECK(fuekey169_chart_genbga_json("/nonexistent/chart.bms") == NULL,
          "missing chart returns NULL");
    CHECK(fuekey169_chart_genbga_json(NULL) == NULL,
          "NULL chart returns NULL");

    /* ---- 2b. 構造データ JSON（合成譜面） ---- */
    printf("[json synth]\n");
    snprintf(path, sizeof path, "%s/synth.bms", work);
    write_synth_chart(path);
    json = fuekey169_chart_genbga_json(path);
    CHECK(json != NULL, "genbga json returned for synth chart");
    if (json) {
        printf("  json: %.400s...\n", json);
        CHECK(strstr(json, "Synth \\\"Quote\\\" \\\\ Song") != NULL,
              "title JSON-escaped");
        CHECK(json_long(json, "bpm") == 150,
              "main bpm is 150, not initial 100 (%ld)",
              json_long(json, "bpm"));
        int nsec = count_substr(json, "\"label\":");
        CHECK(nsec >= 3 && nsec <= 10,
              "sections 3..10 (%d)", nsec);
        int nnokick = count_substr(json, "\"trend\":");
        CHECK(nnokick >= 1, "nokick detected (%d)", nnokick);
        CHECK(strstr(json, "\"trend\":\"rise\"") != NULL,
              "nokick trend rise present");
        CHECK(strstr(json, "\"per\":4") != NULL,
              "16th roll (per=4) detected before boundary");
        free(json);
    }

    /* 土台 BGA と stagefile がある譜面 */
    snprintf(path, sizeof path, "%s/bg.bmp", work);
    CHECK(make_square_bmp(path, 64), "make bg.bmp");
    snprintf(path2, sizeof path2, "%s/stage.bmp", work);
    CHECK(make_square_bmp(path2, 64), "make stage.bmp");
    snprintf(path, sizeof path, "%s/withbga.bms", work);
    write_file(path,
               "#PLAYER 1\n#TITLE with bga\n#ARTIST tester\n"
               "#BPM 120\n#STAGEFILE stage.bmp\n#BMP01 bg.bmp\n"
               "#WAV01 key.wav\n\n#00104:01\n#00111:01\n");
    json = fuekey169_chart_genbga_json(path);
    CHECK(json != NULL, "genbga json returned for withbga chart");
    if (json) {
        CHECK(json_long(json, "hasBaseBga") == 1,
              "hasBaseBga 1 when base file exists");
        CHECK(strstr(json, "stage.bmp") != NULL &&
              strstr(json, "\"stagefile\":\"/") != NULL,
              "stagefile absolute path present");
        free(json);
    }

    /* ---- 3. ライブ注入ロジック ---- */
    printf("[inject live]\n");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("  FAIL: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    char err[256];
    BmsChart *chart = chart_load(fixture, err, sizeof err);
    CHECK(chart != NULL, "fixture chart loaded");
    BgaBank *bank = calloc(1, sizeof(BgaBank));
    if (chart && bank) {
        bga_bank_load(bank, chart);
        CHECK(bga_has_loaded_base(bank, chart) == 0,
              "no loaded base before inject");
        int before = chart->bga_count;

        CHECK(bga_inject_genbga_live(bank, chart, 0, 720) == -1 &&
              bga_inject_genbga_live(bank, chart, 720, 0) == -1 &&
              bga_inject_genbga_live(bank, chart, -1, -1) == -1 &&
              bga_inject_genbga_live(bank, chart, 1921, 720) == -1,
              "bad sizes not injected");
        CHECK(chart->bga_count == before,
              "bga events unchanged after refused inject");

        int id = bga_inject_genbga_live(bank, chart, 720, 720);
        CHECK(id >= 1, "injected live id >= 1 (%d)", id);
        CHECK(chart->bga_count == before + 1,
              "one bga event added (%d -> %d)",
              before, chart->bga_count);
        CHECK(chart->bga[0].kind == BMS_BGA_BASE &&
              chart->bga[0].bmp == id &&
              chart->bga[0].time_ms == 0.0,
              "base event at head (kind/bmp/time)");
        CHECK(bank->loaded[id] && bank->images[id].is_live == 1 &&
              bank->images[id].is_movie == 0 &&
              bank->images[id].alpha_opaque == 1 &&
              bank->images[id].src_w == 720 &&
              bank->images[id].src_h == 720 &&
              bank->images[id].surf != NULL,
              "bank entry is live 720x720");
        int r, g, b, a;
        bga_image_pixel(&bank->images[id], 100, 100, &r, &g, &b, &a);
        CHECK(r == 0 && g == 0 && b == 0 && a == 255,
              "initial frame is opaque black (%d,%d,%d,%d)",
              r, g, b, a);
        CHECK(bga_has_loaded_base(bank, chart) == 1,
              "loaded base exists after inject");
        int bw = 0, bh = 0;
        CHECK(playview_square_bga_layout(chart, bank, &bw, &bh) == 1,
              "square layout stands (%dx%d)", bw, bh);
        BgaState st;
        bga_state_at(chart, 1000.0, -1.0, &st);
        CHECK(st.base_bmp == id,
              "bga_state_at picks injected base (%d)", st.base_bmp);
        /* 既に土台がある場合は二重注入しない */
        CHECK(bga_inject_genbga_live(bank, chart, 720, 720) == -1,
              "second inject refused (base exists)");
        CHECK(chart->bga_count == before + 1,
              "bga events unchanged after second inject");

        /* フレーム適用（pitch に余白があるケース） */
        int pitch = 720 * 4 + 64;
        unsigned char *frame = malloc((size_t)pitch * 720);
        CHECK(frame != NULL, "frame buffer allocated");
        if (frame) {
            for (int y = 0; y < 720; y++)
                for (int x = 0; x < 720; x++) {
                    unsigned char *px = frame + (size_t)y * pitch +
                                        (size_t)x * 4;
                    px[0] = (unsigned char)(x & 0xFF);
                    px[1] = (unsigned char)(y & 0xFF);
                    px[2] = 128;
                    px[3] = 255;
                }
            bga_genbga_apply_frame(bank, frame, 720, 720, pitch);
            bga_image_pixel(&bank->images[id], 10, 20, &r, &g, &b, &a);
            CHECK(r == 10 && g == 20 && b == 128 && a == 255,
                  "applied frame pixel (10,20)=(%d,%d,%d,%d)",
                  r, g, b, a);
            bga_image_pixel(&bank->images[id], 719, 719,
                            &r, &g, &b, &a);
            CHECK(r == (719 & 0xFF) && g == (719 & 0xFF) && b == 128,
                  "applied frame pixel (719,719)=(%d,%d,%d)", r, g, b);
            /* 寸法不一致・NULL は無視される */
            memset(frame, 0xFF, (size_t)pitch * 720);
            bga_genbga_apply_frame(bank, frame, 360, 360, 360 * 4);
            bga_genbga_apply_frame(bank, NULL, 720, 720, pitch);
            bga_genbga_apply_frame(bank, frame, 720, 720, 100);
            bga_image_pixel(&bank->images[id], 10, 20, &r, &g, &b, &a);
            CHECK(r == 10 && g == 20 && b == 128,
                  "mismatched/NULL frame ignored (%d,%d,%d)", r, g, b);
            free(frame);
        }
    }
    if (bank) { bga_bank_free(bank); free(bank); }
    if (chart) bms_free(chart);

    /* 未ロード土台イベントの除去（YU-RA-GI 型: #BMP 定義が
     * 無い／素材が欠落した土台イベントだけがある譜面）。
     * レイヤー（読み込めた 01）とミス（未定義 02）は残る */
    printf("[inject live: unloaded base removal]\n");
    snprintf(path, sizeof path, "%s/missing.bmp", work);
    remove(path);
    snprintf(path, sizeof path, "%s/unloaded.bms", work);
    write_file(path,
               "#PLAYER 1\n#TITLE unloaded base\n#ARTIST tester\n"
               "#BPM 120\n#BMP01 bg.bmp\n#BMP05 missing.bmp\n"
               "#WAV01 key.wav\n\n"
               "#00104:02\n#00107:01\n#0010A:02\n"
               "#00204:05\n#00304:03\n#00311:01\n");
    chart = chart_load(path, err, sizeof err);
    bank = calloc(1, sizeof(BgaBank));
    CHECK(chart != NULL && bank != NULL, "unloaded chart loaded");
    if (chart && bank) {
        bga_bank_load(bank, chart);
        CHECK(bga_has_loaded_base(bank, chart) == 0,
              "no loaded base (only unloaded base events)");
        CHECK(chart->bga_count == 5,
              "5 bga events before inject (%d)", chart->bga_count);
        int id = bga_inject_genbga_live(bank, chart, 720, 720);
        CHECK(id >= 1, "injected despite unloaded base events (%d)",
              id);
        CHECK(id != 2,
              "injected id avoids layer/miss-referenced id (%d)", id);
        CHECK(chart->bga_count == 3,
              "unloaded base events removed, layer/miss kept (%d)",
              chart->bga_count);
        BgaState st;
        bga_state_at(chart, 100000.0, -1.0, &st);
        CHECK(st.base_bmp == id,
              "late base is injected live, not unloaded (%d)",
              st.base_bmp);
        CHECK(st.layer_bmp == 1, "layer event kept (%d)",
              st.layer_bmp);
        CHECK(st.miss_bmp == 2, "miss event kept (%d)", st.miss_bmp);
        /* 生成失敗時の注入取消: 画像と注入イベントが消え、
         * レイヤー/ミスは残る */
        CHECK(bga_remove_genbga_live(bank, chart) == 1,
              "live injection removed");
        CHECK(chart->bga_count == 2,
              "only layer/miss events remain (%d)",
              chart->bga_count);
        CHECK(bank->loaded[id] == 0 &&
              bank->images[id].is_live == 0,
              "live image freed");
        bga_state_at(chart, 100000.0, -1.0, &st);
        CHECK(st.base_bmp == -1,
              "no base after removal (%d)", st.base_bmp);
        CHECK(bga_remove_genbga_live(bank, chart) == 0,
              "second removal is a no-op");
    }
    if (bank) { bga_bank_free(bank); free(bank); }
    if (chart) bms_free(chart);

    /* 読み込めた土台 BGA がある場合は注入せず、未ロード土台
     * イベントも含めて一切変更しない */
    printf("[inject live: loaded base exists]\n");
    snprintf(path, sizeof path, "%s/withbase.bms", work);
    write_file(path,
               "#PLAYER 1\n#TITLE with base\n#ARTIST tester\n"
               "#BPM 120\n#BMP01 bg.bmp\n#WAV01 key.wav\n\n"
               "#00104:01\n#00204:02\n#00211:01\n");
    chart = chart_load(path, err, sizeof err);
    bank = calloc(1, sizeof(BgaBank));
    CHECK(chart != NULL && bank != NULL, "withbase chart loaded");
    if (chart && bank) {
        bga_bank_load(bank, chart);
        CHECK(bga_has_loaded_base(bank, chart) == 1,
              "loaded base exists");
        int before = chart->bga_count;
        CHECK(bga_inject_genbga_live(bank, chart, 720, 720) == -1,
              "not injected when loaded base exists");
        CHECK(chart->bga_count == before,
              "bga events unchanged (%d)", chart->bga_count);
    }
    if (bank) { bga_bank_free(bank); free(bank); }
    if (chart) bms_free(chart);

    /* ---- 4. セッション経路 ---- */
    printf("[session]\n");
    unsigned char *frame = malloc((size_t)720 * 720 * 4);
    CHECK(frame != NULL, "session frame buffer allocated");
    if (frame) memset(frame, 0x80, (size_t)720 * 720 * 4);
    GameSession *gs = game_create();
    CHECK(gs != NULL, "game_create ok");
    if (gs) {
        CHECK(game_pos_ms(gs) < 0, "pos negative before start (%.1f)",
              game_pos_ms(gs));
        game_set_gen_bga(gs, 1);
        game_set_genbga_live(gs, 1, 720, 720);
        /* begin の memset をまたいで保持され、finish で注入
         * される（square 判定ログは stdout の [game] 行） */
        int ok = game_begin_load(gs, fixture, 1, 4, 1, 1.0,
                                 100, 0, err, sizeof err);
        CHECK(ok == 1, "game_begin_load ok (%s)", err);
        if (ok) {
            ok = game_finish_load(gs, err, sizeof err);
            CHECK(ok == 1, "game_finish_load ok (%s)", err);
            if (frame) {
                game_genbga_push_frame(gs, frame, 720, 720, 720 * 4, 0.0);
                /* 寸法不一致・NULL は無視（壊れない） */
                game_genbga_push_frame(gs, frame, 10, 10, 40, 0.0);
                game_genbga_push_frame(gs, NULL, 720, 720, 720 * 4, 0.0);
            }
            for (int i = 0; i < 5; i++) { game_tick(gs); SDL_Delay(8); }
            double pos = game_pos_ms(gs);
            CHECK(pos > -60000.0 && pos < 60000.0,
                  "pos readable during play (%.1f)", pos);
        }
        game_destroy(gs);
    }
    CHECK(game_pos_ms(NULL) < 0, "pos negative for NULL session");

    /* ブリッジ経路（セッション無しで設定→create→begin/finish） */
    CHECK(fuekey169_game_pos_ms() < 0,
          "bridge pos negative without session");
    if (frame)
        fuekey169_game_genbga_push_frame(frame, 720, 720, 720 * 4, 0.0);
    fuekey169_game_set_genbga_live(1, 720, 720);
    void *session = fuekey169_game_create();
    CHECK(session != NULL, "bridge game_create ok");
    if (session) {
        int ok = fuekey169_game_begin_load(session, fixture, 1,
                                           err, sizeof err);
        CHECK(ok == 1, "bridge begin_load ok (%s)", err);
        if (ok) {
            ok = fuekey169_game_finish_load(session, err, sizeof err);
            CHECK(ok == 1, "bridge finish_load ok (%s)", err);
            if (frame)
                fuekey169_game_genbga_push_frame(frame, 720, 720,
                                                 720 * 4, 0.0);
            for (int i = 0; i < 5; i++) {
                fuekey169_game_tick(session);
                SDL_Delay(8);
            }
            double pos = fuekey169_game_pos_ms();
            CHECK(pos > -60000.0 && pos < 60000.0,
                  "bridge pos readable during play (%.1f)", pos);
        }
        fuekey169_game_destroy(session);
    }
    CHECK(fuekey169_game_pos_ms() < 0,
          "bridge pos negative after destroy");
    if (frame)
        fuekey169_game_genbga_push_frame(frame, 720, 720, 720 * 4, 0.0);
    /* 解除でも壊れない */
    fuekey169_game_set_genbga_live(0, 0, 0);
    free(frame);

    printf(failures ? "genbga_test: %d FAILURES\n"
                    : "genbga_test: all ok\n", failures);
    return failures ? 1 : 0;
}
