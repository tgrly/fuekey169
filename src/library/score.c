/*
 * score.c - ベストスコアの永続化。方針は score.h 参照。
 * favorites.c / config.c と同じ流儀（未知・壊れた行は無視、
 * 変更時は即保存）で実装する。
 */

#include "score.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a が b より良い記録なら 1（score_record の更新規則） */
static int entry_better(const ScoreEntry *a, const ScoreEntry *b)
{
    if (a->score != b->score) return a->score > b->score;
    if (a->ex_score != b->ex_score) return a->ex_score > b->ex_score;
    return 0;   /* 完全同点は先勝ち（既存を残す） */
}

static ScoreEntry *find_entry(ScoreBook *b, const char *path)
{
    for (int i = 0; i < b->count; i++)
        if (strcmp(b->entries[i].path, path) == 0) return &b->entries[i];
    return NULL;
}

static int book_reserve(ScoreBook *b, int need)
{
    if (b->cap >= need) return 1;
    int cap = b->cap > 0 ? b->cap * 2 : 16;
    while (cap < need) cap *= 2;
    ScoreEntry *p = realloc(b->entries, (size_t)cap * sizeof(ScoreEntry));
    if (!p) return 0;
    b->entries = p;
    b->cap = cap;
    return 1;
}

/* 1行をパースして entry に入れる。書式違いなら 0 */
static int parse_line(char *line, ScoreEntry *e)
{
    /* フィールドはタブ区切りで8つ。パスは最後（タブを含まない前提） */
    char *fields[8];
    int nf = 0;
    char *p = line;
    while (nf < 8) {
        fields[nf++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = '\0';
        p = tab + 1;
    }
    if (nf != 8) return 0;

    memset(e, 0, sizeof *e);
    e->score      = atoi(fields[0]);
    e->ex_score   = atoi(fields[1]);
    e->max_combo  = atoi(fields[2]);
    e->cleared    = atoi(fields[3]) ? 1 : 0;
    e->full_combo = atoi(fields[4]) ? 1 : 0;
    e->played_at  = strtoll(fields[5], NULL, 10);

    char *counts = fields[6];
    for (int k = 0; k < SCORE_COUNT_KINDS; k++) {
        e->count[k] = atoi(counts);
        char *comma = strchr(counts, ',');
        if (comma) counts = comma + 1;
    }

    if (!fields[7][0]) return 0;
    snprintf(e->path, sizeof e->path, "%s", fields[7]);
    return 1;
}

int score_load(ScoreBook *b, const char *file)
{
    memset(b, 0, sizeof *b);
    if (file) snprintf(b->file, sizeof b->file, "%s", file);
    FILE *fp = file ? fopen(file, "r") : NULL;
    if (!fp) return 1;   /* 無ければ空で成功 */

    char line[SCORE_PATH_LEN + 256];
    while (fgets(line, sizeof line, fp)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        if (!n || line[0] == '#') continue;
        ScoreEntry e;
        if (!parse_line(line, &e)) continue;   /* 壊れた行は無視 */
        ScoreEntry *cur = find_entry(b, e.path);
        if (cur) {
            if (entry_better(&e, cur)) *cur = e;
        } else {
            if (!book_reserve(b, b->count + 1)) break;
            b->entries[b->count++] = e;
        }
    }
    fclose(fp);
    return 1;
}

int score_save(const ScoreBook *b, const char *file)
{
    FILE *fp = fopen(file, "w");
    if (!fp) return 0;
    fprintf(fp, "# fuekey169 best scores\n");
    for (int i = 0; i < b->count; i++) {
        const ScoreEntry *e = &b->entries[i];
        fprintf(fp, "%d\t%d\t%d\t%d\t%d\t%lld\t",
                e->score, e->ex_score, e->max_combo, e->cleared,
                e->full_combo, e->played_at);
        for (int k = 0; k < SCORE_COUNT_KINDS; k++)
            fprintf(fp, "%s%d", k ? "," : "", e->count[k]);
        fprintf(fp, "\t%s\n", e->path);
    }
    return fclose(fp) == 0;
}

void score_free(ScoreBook *b)
{
    free(b->entries);
    memset(b, 0, sizeof *b);
}

const ScoreEntry *score_best(const ScoreBook *b, const char *path)
{
    if (!b || !path) return NULL;
    for (int i = 0; i < b->count; i++)
        if (strcmp(b->entries[i].path, path) == 0) return &b->entries[i];
    return NULL;
}

int score_record(ScoreBook *b, const ScoreEntry *entry)
{
    if (!b || !entry || !entry->path[0]) return 0;
    ScoreEntry *cur = find_entry(b, entry->path);
    int updated = 0;
    if (!cur) {
        if (!book_reserve(b, b->count + 1)) return 0;
        b->entries[b->count] = *entry;
        b->count++;
        updated = 1;
    } else if (entry_better(entry, cur)) {
        *cur = *entry;
        updated = 1;
    }
    if (updated && b->file[0]) score_save(b, b->file);
    return updated;
}

int score_count(const ScoreBook *b)
{
    return b ? b->count : 0;
}
