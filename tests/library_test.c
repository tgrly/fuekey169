/*
 * library_test.c - FUEKEY169 フェーズ1後半 ライブラリ層検証ハーネス
 *
 * 使い方: library_test <曲フォルダ> [作業フォルダ]
 *
 * やること:
 *   1. library_scan で曲フォルダを再帰走査し、ヘッダ軽走査の
 *      メタデータ（タイトル/アーティスト/BPM/レベル）を表示する
 *   2. library_enrich で全件パースし、キー数/ノート数/演奏時間を
 *      埋めて表示する
 *   3. config の保存→再読込で tile_columns=4 等が保持されること
 *   4. favorites のトグル→即保存→再読込
 *   5. playlist の作成→追加（重複拒否）→保存→再読込→並び替え
 *
 * 終了コード: 0 = 全検証パス、1 = 検証失敗、2 = 使い方/走査失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "library.h"
#include "config.h"
#include "favorites.h"
#include "playlist.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static void fmt_time(double ms, char *out, size_t n)
{
    int sec = (int)(ms / 1000.0 + 0.5);
    snprintf(out, n, "%d:%02d", sec / 60, sec % 60);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <song-root> [workdir]\n", argv[0]);
        return 2;
    }
    const char *root = argv[1];
    const char *work = argc > 2 ? argv[2] : "/tmp/f169libtest";
    char cmd[1200];
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s/playlists'", work);
    if (system(cmd) != 0) { fprintf(stderr, "mkdir failed\n"); return 2; }

    /* ---- 1+2. 走査とメタデータ ---- */
    Library lib;
    if (!library_scan(&lib, root)) {
        fprintf(stderr, "scan failed: %s\n", root);
        return 2;
    }
    printf("library: root=%s charts=%d\n", root, lib.count);
    CHECK(lib.count > 0, "charts found (%d)", lib.count);
    int parsed = library_enrich(&lib);
    printf("enrich: parsed %d/%d\n", parsed, lib.count);
    CHECK(parsed > 0, "at least one chart parsed");
    int bad_enrich = 0;
    for (int i = 0; i < lib.count; i++) {
        const SongEntry *e = library_at(&lib, i);
        char t[16];
        fmt_time(e->duration_ms, t, sizeof(t));
        printf("  [%2d] %s / %s (genre:%s bpm:%.0f lv:%d) "
               "key:%d notes:%d len:%s parsed:%d file:%s\n",
               i, e->title, e->artist, e->genre, e->bpm, e->playlevel,
               e->key_mode, e->total_notes, t, e->parsed, e->name);
        if (e->parsed && (e->total_notes <= 0 || e->duration_ms <= 0))
            bad_enrich++;
        if (!e->title[0]) bad_enrich++;
    }
    CHECK(bad_enrich == 0, "all parsed entries have notes/duration/title");

    const SongEntry *first = library_at(&lib, 0);
    const SongEntry *second = lib.count > 1 ? library_at(&lib, 1) : first;
    char first_path[LIB_PATH_LEN], second_path[LIB_PATH_LEN];
    snprintf(first_path, sizeof(first_path), "%s", first->path);
    snprintf(second_path, sizeof(second_path), "%s", second->path);
    CHECK(library_find(&lib, first_path) != NULL, "library_find hits");

    /* ---- 3. config: 列数 3/4 の保持を含む往復 ---- */
    char cfgpath[1200];
    snprintf(cfgpath, sizeof(cfgpath), "%s/fuekey169.cfg", work);
    Config c1, c2, c3;
    config_load(&c3, "/nonexistent/fuekey169.cfg");
    CHECK(c3.tile_columns == 3, "default tile_columns == 3 (%d)",
          c3.tile_columns);
    CHECK(c3.bga_margin_mode == 4, "default bga_margin_mode == 4 (%d)",
          c3.bga_margin_mode);
    CHECK(c3.header_mode == 1, "default header_mode == 1 (B) (%d)",
          c3.header_mode);
    CHECK(c3.autoplay == 0, "default autoplay == 0 (%d)", c3.autoplay);
    CHECK(c3.auto_open_library == 0,
          "default auto_open_library == 0 (%d)", c3.auto_open_library);
    config_defaults(&c1);
    c1.autoplay = 1;
    c1.auto_open_library = 1;
    c1.tile_columns = 4;
    c1.upscale_mode = 4;
    c1.bga_margin_mode = 2;
    c1.hispeed = 1.5;
    snprintf(c1.library_path, sizeof(c1.library_path), "%s", root);
    CHECK(config_save(&c1, cfgpath) == 1, "config_save");
    config_load(&c2, cfgpath);
    CHECK(c2.autoplay == 1, "autoplay persisted == 1 (%d)", c2.autoplay);
    CHECK(c2.auto_open_library == 1,
          "auto_open_library persisted == 1 (%d)", c2.auto_open_library);
    CHECK(c2.tile_columns == 4, "tile_columns persisted == 4 (%d)",
          c2.tile_columns);
    CHECK(c2.upscale_mode == 1,
          "upscale_mode legacy 4 migrated to ON == 1 (%d)",
          c2.upscale_mode);
    CHECK(c2.bga_margin_mode == 2, "bga_margin_mode persisted == 2 (%d)",
          c2.bga_margin_mode);
    CHECK(c2.hispeed == 1.5, "hispeed persisted == 1.50 (%.2f)", c2.hispeed);
    CHECK(strcmp(c2.library_path, root) == 0, "library_path persisted");

    /* ---- 3a1. config: HS方式（倍率=旧式 / 表示時間=新基準） ----
     * hs_mode と display_time_ms の往復、display_time_ms キーが
     * 無い旧ファイルでは hispeed から換算して初期化されること、
     * 換算ヘルパー（倍率 ⇔ 表示時間）の数値を確認する */
    CHECK(c3.hs_mode == 0, "default hs_mode == 0 (multiplier) (%d)",
          c3.hs_mode);
    CHECK(c3.display_time_ms == 1905,
          "default display_time_ms == 1905 (%.2f equiv) (%d)",
          config_hispeed_for_display_ms(c3.display_time_ms),
          c3.display_time_ms);
    CHECK(config_display_ms_for_hispeed(1.0) == 1905,
          "display_ms(1.00) == 1905 (%d)",
          config_display_ms_for_hispeed(1.0));
    CHECK(config_display_ms_for_hispeed(2.0) == 952,
          "display_ms(2.00) == 952 (%d)",
          config_display_ms_for_hispeed(2.0));
    {
        double e = config_hispeed_for_display_ms(500);
        CHECK(e > 3.80 && e < 3.82,
              "hispeed(500ms) == 3.81 (beatoraja green 500) (%.3f)", e);
        Config cm;
        config_defaults(&cm);
        cm.hs_mode = 1;
        cm.display_time_ms = 500;
        CHECK(config_effective_hispeed(&cm) == e,
              "effective hispeed in display mode == %.3f", e);
        cm.hs_mode = 0;
        cm.hispeed = 1.5;
        CHECK(config_effective_hispeed(&cm) == 1.5,
              "effective hispeed in multiplier mode == hispeed");
    }
    config_defaults(&c1);
    c1.hs_mode = 1;
    c1.display_time_ms = 600;
    snprintf(c1.library_path, sizeof(c1.library_path), "%s", root);
    CHECK(config_save(&c1, cfgpath) == 1, "config_save (hs)");
    config_load(&c2, cfgpath);
    CHECK(c2.hs_mode == 1, "hs_mode persisted == 1 (%d)", c2.hs_mode);
    CHECK(c2.display_time_ms == 600,
          "display_time_ms persisted == 600 (%d)", c2.display_time_ms);
    {
        /* display_time_ms キーが無い旧ファイル: hispeed=2.00 から
         * 952ms が導出される（方式切替で速度が跳ばない） */
        char oldpath[1200];
        snprintf(oldpath, sizeof(oldpath), "%s/oldhs.cfg", work);
        FILE *fp = fopen(oldpath, "w");
        CHECK(fp != NULL, "old hs cfg create");
        if (fp) {
            fprintf(fp, "hispeed=2.00\n");
            fclose(fp);
            Config co;
            config_load(&co, oldpath);
            CHECK(co.hs_mode == 0, "old cfg hs_mode == 0 (%d)",
                  co.hs_mode);
            CHECK(co.display_time_ms == 952,
                  "old cfg display_time_ms derived == 952 (%d)",
                  co.display_time_ms);
        }
        /* 範囲外はクランプされる */
        fp = fopen(oldpath, "w");
        if (fp) {
            fprintf(fp, "hs_mode=1\ndisplay_time_ms=99999\n");
            fclose(fp);
            Config cc;
            config_load(&cc, oldpath);
            CHECK(cc.display_time_ms == 3000,
                  "display_time_ms clamped == 3000 (%d)",
                  cc.display_time_ms);
        }
    }

    /* ---- 3a2. config: 廃止キー gauge_orientation の後方互換 ----
     * 横ゲージ撤廃（2026-12-06）で設定ごと廃止。旧ファイルに
     * キーが残っていても読み込みは無害に成功し、保存時に
     * キーが書き出されないことを確認する */
    {
        char legacypath[1200];
        snprintf(legacypath, sizeof(legacypath), "%s/legacy.cfg", work);
        FILE *fp = fopen(legacypath, "w");
        CHECK(fp != NULL, "legacy cfg create");
        if (fp) {
            fprintf(fp, "gauge_orientation=1\nhispeed=2.00\n");
            fclose(fp);
            Config c4;
            config_load(&c4, legacypath);
            CHECK(c4.hispeed == 2.0,
                  "legacy key ignored, hispeed applied (%.2f)", c4.hispeed);
            CHECK(config_save(&c4, legacypath) == 1, "legacy resave");
            fp = fopen(legacypath, "r");
            char content[4096] = "";
            if (fp) {
                size_t n = fread(content, 1, sizeof(content) - 1, fp);
                content[n] = '\0';
                fclose(fp);
            }
            CHECK(strstr(content, "gauge_orientation") == NULL,
                  "gauge_orientation not written on save");
        }
    }

    /* ---- 3b. config: キーコンフィグの既定と往復 ----
     * レーン番号は bms.h 体系（スクラッチ=5、白4=7、PMS K5=4、
     * 2P スクラッチ=14） */
    {
        int mi5 = config_key_mode_index(5);
        int mi7 = config_key_mode_index(7);
        int mi9 = config_key_mode_index(9);
        int mi14 = config_key_mode_index(14);
        CHECK(mi5 >= 0 && mi7 >= 0 && mi9 >= 0 && mi14 >= 0,
              "key mode indices resolve");
        CHECK(strcmp(c3.key_bind[mi5][5], "Left Shift") == 0,
              "default 5k scratch == Left Shift (%s)", c3.key_bind[mi5][5]);
        CHECK(strcmp(c3.key_bind[mi7][7], "G") == 0,
              "default 7k white4 == G (%s)", c3.key_bind[mi7][7]);
        CHECK(strcmp(c3.key_bind[mi9][4], "Space") == 0,
              "default PMS K5 == Space (%s)", c3.key_bind[mi9][4]);
        CHECK(strcmp(c3.key_bind[mi14][14], "Right Shift") == 0,
              "default DP 2P scratch == Right Shift (%s)",
              c3.key_bind[mi14][14]);
        /* 変更した割当が保存→再読込で保持されること */
        config_defaults(&c1);
        snprintf(c1.key_bind[mi7][7], CONFIG_KEY_NAME_LEN, "H");
        snprintf(c1.key_bind[mi9][0], CONFIG_KEY_NAME_LEN, "Z");
        CHECK(config_save(&c1, cfgpath) == 1, "config_save (key_bind)");
        config_load(&c2, cfgpath);
        CHECK(strcmp(c2.key_bind[mi7][7], "H") == 0,
              "key_bind 7k white4 persisted == H (%s)", c2.key_bind[mi7][7]);
        CHECK(strcmp(c2.key_bind[mi9][0], "Z") == 0,
              "key_bind PMS K1 persisted == Z (%s)", c2.key_bind[mi9][0]);
        CHECK(strcmp(c2.key_bind[mi7][5], "Left Shift") == 0,
              "key_bind untouched default persisted (%s)",
              c2.key_bind[mi7][5]);
    }

    /* ---- 4. favorites: トグル→即保存→再読込 ---- */
    char favpath[1200];
    snprintf(favpath, sizeof(favpath), "%s/favorites.txt", work);
    remove(favpath);
    Favorites fv;
    memset(&fv, 0, sizeof(fv));
    fav_load(&fv, favpath);
    CHECK(fav_count(&fv) == 0, "favorites starts empty");
    CHECK(fav_toggle(&fv, first_path) == 1, "fav_toggle add #1");
    CHECK(fav_toggle(&fv, second_path) == 1, "fav_toggle add #2");
    CHECK(fav_is(&fv, first_path) == 1, "fav_is #1");
    fav_free(&fv);
    memset(&fv, 0, sizeof(fv));
    fav_load(&fv, favpath);
    CHECK(fav_count(&fv) == 2, "favorites persisted == 2 (%d)",
          fav_count(&fv));
    CHECK(fav_remove(&fv, first_path) == 1, "fav_remove #1");
    fav_free(&fv);
    memset(&fv, 0, sizeof(fv));
    fav_load(&fv, favpath);
    CHECK(fav_count(&fv) == 1, "favorites after remove == 1 (%d)",
          fav_count(&fv));
    fav_free(&fv);

    /* ---- 5. playlist: 作成→追加→保存→再読込 ---- */
    char pldir[1200];
    snprintf(pldir, sizeof(pldir), "%s/playlists", work);
    PlaylistSet set;
    memset(&set, 0, sizeof(set));
    playlist_set_scan(&set, pldir);
    char plname[64] = "";
    CHECK(playlist_create(&set, pldir, plname, sizeof(plname)) == 1,
          "playlist_create -> '%s'", plname);
    Playlist pl;
    memset(&pl, 0, sizeof(pl));
    CHECK(playlist_load(&pl, pldir, plname) == 1, "playlist_load (empty)");
    CHECK(playlist_add(&pl, first_path) == 1, "playlist_add #1");
    CHECK(playlist_add(&pl, second_path) == 1, "playlist_add #2");
    CHECK(playlist_add(&pl, first_path) == 0, "playlist_add dup rejected");
    CHECK(pl.count == 2, "playlist count == 2 (%d)", pl.count);
    CHECK(pl.entries[0].title[0] != '\0', "entry title scanned: '%s'",
          pl.entries[0].title);
    CHECK(playlist_save(&pl, pldir) == 1, "playlist_save");
    playlist_free(&pl);
    memset(&pl, 0, sizeof(pl));
    CHECK(playlist_load(&pl, pldir, plname) == 1, "playlist reload");
    CHECK(pl.count == 2, "playlist persisted == 2 (%d)", pl.count);
    CHECK(strcmp(pl.entries[0].path, first_path) == 0,
          "playlist order preserved [0]");
    int moved = playlist_move(&pl, 0, +1);
    CHECK(moved == 1 && strcmp(pl.entries[1].path, first_path) == 0,
          "playlist_move swaps");
    playlist_sort(&pl, PL_SORT_TITLE);
    CHECK(pl.count == 2, "playlist_sort keeps count");
    playlist_free(&pl);

    /* ---- 5b. playlist: 名前変更 ---- */
    {
        /* 前回実行の残りがあっても結果が変わらないよう掃除する */
        char p[1200];
        snprintf(p, sizeof(p), "%s/RENAMED TEST", pldir);
        remove(p);
        char other[64] = "";
        CHECK(playlist_create(&set, pldir, other, sizeof(other)) == 1,
              "playlist_create (rename dup target) -> '%s'", other);
        /* 重複名への改名は拒否され、元のファイルは残る */
        CHECK(playlist_rename(&set, pldir, plname, other) == 0,
              "playlist_rename to existing name rejected");
        /* 不正名（パス区切り・先頭ドット・空）への改名は拒否 */
        CHECK(playlist_rename(&set, pldir, plname, "a/b") == 0,
              "playlist_rename to path-like name rejected");
        CHECK(playlist_rename(&set, pldir, plname, ".hidden") == 0,
              "playlist_rename to dot name rejected");
        CHECK(playlist_rename(&set, pldir, plname, "") == 0,
              "playlist_rename to empty name rejected");
        /* 存在しないプレイリストの改名は拒否 */
        CHECK(playlist_rename(&set, pldir, "NO SUCH PLAYLIST",
                              "RENAMED TEST") == 0,
              "playlist_rename of missing playlist rejected");
        /* 同名への改名は成功扱い */
        CHECK(playlist_rename(&set, pldir, plname, plname) == 1,
              "playlist_rename to same name ok");
        /* 成功: 改名後も中身（順序含む）が残り、一覧に反映される */
        CHECK(playlist_rename(&set, pldir, plname, "RENAMED TEST") == 1,
              "playlist_rename ok");
        int in_set = 0, old_in_set = 0;
        for (int i = 0; i < set.count; i++) {
            if (strcmp(set.names[i], "RENAMED TEST") == 0) in_set = 1;
            if (strcmp(set.names[i], plname) == 0) old_in_set = 1;
        }
        CHECK(in_set && !old_in_set,
              "playlist set reflects rename (new=%d old=%d)",
              in_set, old_in_set);
        memset(&pl, 0, sizeof(pl));
        CHECK(playlist_load(&pl, pldir, "RENAMED TEST") == 1,
              "playlist_load (renamed)");
        CHECK(pl.count == 2, "renamed playlist keeps entries == 2 (%d)",
              pl.count);
        CHECK(pl.count == 2 &&
              strcmp(pl.entries[0].path, first_path) == 0 &&
              strcmp(pl.entries[1].path, second_path) == 0,
              "renamed playlist contents preserved");
        playlist_free(&pl);
        /* 掃除: 次回実行に残さない */
        snprintf(p, sizeof(p), "%s/RENAMED TEST", pldir);
        remove(p);
        snprintf(p, sizeof(p), "%s/%s", pldir, other);
        remove(p);
    }
    playlist_set_free(&set);

    library_free(&lib);
    printf("library_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
