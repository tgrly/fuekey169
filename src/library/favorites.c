/*
 * favorites.c - お気に入りの保存/読込/トグル。方針は favorites.h 参照。
 */

#include "favorites.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) { fprintf(stderr, "favorites: out of memory\n"); exit(1); }
    return q;
}

static void fav_reserve(Favorites *f, int need)
{
    if (need <= f->cap) return;
    int cap = f->cap ? f->cap : 16;
    while (cap < need) cap *= 2;
    f->paths = xrealloc(f->paths, (size_t)cap * sizeof(*f->paths));
    f->cap = cap;
}

/* 末尾の空白類（改行含む）を落として dst へコピーする */
static void trim_copy(char *dst, size_t dst_size, const char *src)
{
    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == '\r' || src[len - 1] == '\n' ||
                       src[len - 1] == ' ' || src[len - 1] == '\t'))
        len--;
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static int fav_index(const Favorites *f, const char *path)
{
    if (!path) return -1;
    for (int i = 0; i < f->count; i++)
        if (strcmp(f->paths[i], path) == 0) return i;
    return -1;
}

int fav_load(Favorites *f, const char *file)
{
    free(f->paths);
    f->paths = NULL;
    f->count = 0;
    f->cap = 0;
    f->file[0] = '\0';
    if (file) snprintf(f->file, sizeof(f->file), "%s", file);
    if (!file) return 1;

    FILE *fp = fopen(file, "r");
    if (!fp) return 1;   /* 無ければ空で成功（プレイリストと同じ流儀） */

    char line[FAV_PATH_LEN + 64];
    while (fgets(line, sizeof(line), fp)) {
        /* 先頭の空白を飛ばし、空行と '#' コメントを無視する */
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#') continue;
        char path[FAV_PATH_LEN];
        trim_copy(path, sizeof(path), p);
        if (!path[0]) continue;
        if (fav_index(f, path) >= 0) continue;   /* 重複は最初の1件だけ */
        fav_reserve(f, f->count + 1);
        snprintf(f->paths[f->count], FAV_PATH_LEN, "%s", path);
        f->count++;
    }
    fclose(fp);
    return 1;
}

int fav_save(const Favorites *f, const char *file)
{
    if (!file || !file[0]) return 0;
    FILE *fp = fopen(file, "w");
    if (!fp) return 0;
    for (int i = 0; i < f->count; i++)
        fprintf(fp, "%s\n", f->paths[i]);
    return fclose(fp) == 0;
}

void fav_free(Favorites *f)
{
    free(f->paths);
    f->paths = NULL;
    f->count = 0;
    f->cap = 0;
    f->file[0] = '\0';
}

int fav_is(const Favorites *f, const char *path)
{
    return fav_index(f, path) >= 0;
}

int fav_toggle(Favorites *f, const char *path)
{
    if (!path || !path[0]) return 0;
    int idx = fav_index(f, path);
    if (idx >= 0) {
        memmove(&f->paths[idx], &f->paths[idx + 1],
                (size_t)(f->count - idx - 1) * sizeof(*f->paths));
        f->count--;
        if (f->file[0]) fav_save(f, f->file);
        return 0;
    }
    fav_reserve(f, f->count + 1);
    snprintf(f->paths[f->count], FAV_PATH_LEN, "%s", path);
    f->count++;
    if (f->file[0]) fav_save(f, f->file);
    return 1;
}

int fav_remove(Favorites *f, const char *path)
{
    if (!fav_is(f, path)) return 0;
    fav_toggle(f, path);
    return 1;
}

int fav_count(const Favorites *f)
{
    return f->count;
}

const char *fav_path_at(const Favorites *f, int idx)
{
    if (idx < 0 || idx >= f->count) return NULL;
    return f->paths[idx];
}
