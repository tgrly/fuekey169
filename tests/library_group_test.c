/*
 * library_group_test.c - ライブラリ層のフォルダグループ列挙の検証
 *
 * 使い方: library_group_test <fixtures-dir> [workdir]
 *
 * 合成ツリーを組み立てて library_scan し、グループ（フォルダ階層）
 * の構築・集計・配下エントリ列挙を検証する:
 *
 *   root/
 *     loose.bms                      (ルート直下)
 *     TeamA/
 *       Song1/a.bms, Song1/b.bme     (1曲2譜面)
 *       Song2/c.bms
 *       nested/deep/Song4/e.bms      (中間フォルダに譜面なし)
 *     TeamB/
 *       Song3/d.bms
 *
 * 終了コード: 0 = パス、1 = 失敗、2 = 使い方/準備失敗
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "library.h"

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: "); } else { printf("  FAIL: "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static void sh(const char *cmd)
{
    if (system(cmd) != 0) {
        fprintf(stderr, "command failed: %s\n", cmd);
        exit(2);
    }
}

static void place(char *buf, size_t n, const char *root, const char *rel,
                  const char *fixtures, const char *src)
{
    char cmd[2400];
    snprintf(buf, n, "%s/%s", root, rel);
    snprintf(cmd, sizeof(cmd), "cp '%s/%s' '%s'", fixtures, src, buf);
    sh(cmd);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <fixtures-dir> [workdir]\n", argv[0]);
        return 2;
    }
    const char *fixtures = argv[1];
    const char *work = argc > 2 ? argv[2] : "/tmp/f169grouptest";
    char root[1200];
    snprintf(root, sizeof(root), "%s/root", work);
    char cmd[2400];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p "
             "'%s/TeamA/Song1' '%s/TeamA/Song2' '%s/TeamB/Song3' "
             "'%s/TeamA/nested/deep/Song4'",
             work, root, root, root, root);
    sh(cmd);

    char p[1200];
    place(p, sizeof(p), root, "loose.bms", fixtures, "min7k.bms");
    place(p, sizeof(p), root, "TeamA/Song1/a.bms", fixtures, "min7k.bms");
    place(p, sizeof(p), root, "TeamA/Song1/b.bme", fixtures, "min5k.bms");
    place(p, sizeof(p), root, "TeamA/Song2/c.bms", fixtures, "min7k.bms");
    place(p, sizeof(p), root, "TeamB/Song3/d.bms", fixtures, "min7k.bms");
    place(p, sizeof(p), root, "TeamA/nested/deep/Song4/e.bms",
          fixtures, "min7k.bms");

    Library lib;
    if (!library_scan(&lib, root)) {
        fprintf(stderr, "scan failed: %s\n", root);
        return 2;
    }
    CHECK(lib.count == 6, "charts == 6 (%d)", lib.count);

    /* ---- グループ構築 ---- */
    printf("groups: %d\n", library_group_count(&lib));
    for (int i = 0; i < library_group_count(&lib); i++) {
        const LibGroup *g = library_group_at(&lib, i);
        printf("  [%d] rel='%s' name='%s' depth=%d direct=%d total=%d "
               "sub=%d\n", i, g->rel, g->name, g->depth, g->chart_count,
               g->total_charts, g->subfolder_count);
    }
    CHECK(library_group_count(&lib) == 9, "groups == 9 (%d)",
          library_group_count(&lib));

    const LibGroup *groot = library_group_find(&lib, "");
    CHECK(groot != NULL, "root group exists");
    if (groot) {
        CHECK(groot->chart_count == 1, "root direct == 1 (%d)",
              groot->chart_count);
        CHECK(groot->total_charts == 6, "root total == 6 (%d)",
              groot->total_charts);
        CHECK(groot->subfolder_count == 2, "root subfolders == 2 (%d)",
              groot->subfolder_count);
        CHECK(groot->depth == 0, "root depth == 0");
    }
    const LibGroup *gta = library_group_find(&lib, "TeamA");
    CHECK(gta != NULL, "TeamA group exists");
    if (gta) {
        CHECK(gta->chart_count == 0, "TeamA direct == 0 (%d)",
              gta->chart_count);
        CHECK(gta->total_charts == 4, "TeamA total == 4 (%d)",
              gta->total_charts);
        CHECK(gta->subfolder_count == 3, "TeamA subfolders == 3 (%d)",
              gta->subfolder_count);
        CHECK(strcmp(gta->name, "TeamA") == 0, "TeamA name (%s)", gta->name);
        CHECK(gta->depth == 1, "TeamA depth == 1 (%d)", gta->depth);
    }
    const LibGroup *gs1 = library_group_find(&lib, "TeamA/Song1");
    CHECK(gs1 != NULL && gs1->chart_count == 2 && gs1->total_charts == 2 &&
          gs1->subfolder_count == 0, "Song1 direct/total == 2, sub == 0");
    const LibGroup *gnest = library_group_find(&lib, "TeamA/nested");
    CHECK(gnest != NULL && gnest->chart_count == 0 &&
          gnest->total_charts == 1 && gnest->subfolder_count == 1,
          "nested: direct 0, total 1, sub 1");
    const LibGroup *gs4 =
        library_group_find(&lib, "TeamA/nested/deep/Song4");
    CHECK(gs4 != NULL && gs4->depth == 4, "Song4 depth == 4 (%d)",
          gs4 ? gs4->depth : -1);
    CHECK(library_group_find(&lib, "NoSuch") == NULL, "missing group NULL");

    /* 親子関係 */
    char parent[LIB_PATH_LEN];
    library_group_parent("TeamA/Song1", parent, sizeof(parent));
    CHECK(strcmp(parent, "TeamA") == 0, "parent(TeamA/Song1) == TeamA");
    library_group_parent("TeamA", parent, sizeof(parent));
    CHECK(strcmp(parent, "") == 0, "parent(TeamA) == root");
    library_group_parent("", parent, sizeof(parent));
    CHECK(strcmp(parent, "") == 0, "parent(root) == root");

    /* ---- 配下エントリ列挙 ---- */
    int idx[16];
    int n = library_group_entries(&lib, "TeamA/Song1", 0, idx, 16);
    CHECK(n == 2, "entries(TeamA/Song1, direct) == 2 (%d)", n);
    n = library_group_entries(&lib, "TeamA", 0, idx, 16);
    CHECK(n == 0, "entries(TeamA, direct) == 0 (%d)", n);
    n = library_group_entries(&lib, "TeamA", 1, idx, 16);
    CHECK(n == 4, "entries(TeamA, recursive) == 4 (%d)", n);
    if (n == 4) {
        int all_in = 1;
        for (int i = 0; i < n; i++) {
            const SongEntry *e = library_at(&lib, idx[i]);
            if (!e || strncmp(e->folder, "TeamA", 5) != 0) all_in = 0;
        }
        CHECK(all_in, "recursive entries all under TeamA");
    }
    n = library_group_entries(&lib, "", 1, idx, 16);
    CHECK(n == 6, "entries(root, recursive) == 6 (%d)", n);
    n = library_group_entries(&lib, "", 0, idx, 16);
    CHECK(n == 1, "entries(root, direct) == 1 (%d)", n);
    /* max で打ち切っても総数が返る */
    n = library_group_entries(&lib, "", 1, idx, 2);
    CHECK(n == 6, "entries truncated still reports total == 6 (%d)", n);

    /* エントリ側の folder */
    const SongEntry *loose = library_find(&lib, p); /* 最後に置いたパス */
    (void)loose;
    int loose_ok = 0, song1_ok = 0;
    for (int i = 0; i < lib.count; i++) {
        const SongEntry *e = library_at(&lib, i);
        if (strcmp(e->name, "loose.bms") == 0 && e->folder[0] == '\0')
            loose_ok = 1;
        if (strcmp(e->name, "a.bms") == 0 &&
            strcmp(e->folder, "TeamA/Song1") == 0)
            song1_ok = 1;
    }
    CHECK(loose_ok, "loose.bms folder == ''");
    CHECK(song1_ok, "a.bms folder == TeamA/Song1");

    library_free(&lib);
    CHECK(lib.groups == NULL && lib.group_count == 0, "free clears groups");
    printf("library_group_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
