/*
 * bga.c - BGA 表示の実装（FUEKEY169 移植版）。方針は bga.h 参照。
 *
 * Miyoo版 bga.c からの移植範囲: bga_state_at の状態計算、デコード
 * （SDL BMP / stb_image の相互フォールバック）、BMP 黒抜き・PNG α
 * の透過仕様、アスペクト維持フィット、遅延テクスチャ化。
 * ストリーミング/fitted/合成キャッシュ等のメモリ対策は持ち込まない。
 */

#define _POSIX_C_SOURCE 200809L /* strdup */
#include "bga.h"
#include "movie.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb_image.h"

/* ------------------------------------------------------------------ */
/* 動画拡張子の検出（本体デコードは次フェーズ）                        */
/* ------------------------------------------------------------------ */

int bga_path_is_movie(const char *path)
{
    static const char *exts[] = {
        ".mpg", ".mpeg", ".m1v", ".m2v", ".mp4", ".m4v",
        ".avi", ".wmv", ".mov", ".webm", ".mkv"
    };
    if (!path) return 0;
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (strcasecmp(dot, exts[i]) == 0) return 1;
    return 0;
}

static int has_ext(const char *path, const char *ext)
{
    const char *dot = strrchr(path, '.');
    return dot && strcasecmp(dot, ext) == 0;
}

/* ------------------------------------------------------------------ */
/* デコード                                                            */
/* ------------------------------------------------------------------ */

/* RGBA32 化＋上限縮小＋α 走査まで済ませて img に格納する */
static int adopt_surface(BgaImage *img, SDL_Surface *raw, int from_bmp)
{
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(raw);
    if (!rgba) return 0;
    img->src_w = rgba->w;
    img->src_h = rgba->h;
    if (rgba->w > BGA_MAX_DIM || rgba->h > BGA_MAX_DIM) {
        double s = 1.0;
        if (rgba->w > BGA_MAX_DIM) s = (double)BGA_MAX_DIM / rgba->w;
        if (rgba->h > BGA_MAX_DIM) {
            double s2 = (double)BGA_MAX_DIM / rgba->h;
            if (s2 < s) s = s2;
        }
        int nw = (int)(rgba->w * s + 0.5); if (nw < 1) nw = 1;
        int nh = (int)(rgba->h * s + 0.5); if (nh < 1) nh = 1;
        SDL_Surface *small = SDL_CreateRGBSurfaceWithFormat(
            0, nw, nh, 32, SDL_PIXELFORMAT_RGBA32);
        if (!small) { SDL_FreeSurface(rgba); return 0; }
        SDL_BlitScaled(rgba, NULL, small, NULL);
        SDL_FreeSurface(rgba);
        rgba = small;
    }
    img->surf = rgba;
    img->w = rgba->w;
    img->h = rgba->h;
    img->from_bmp = from_bmp;
    /* α が全面 255 か（不透明版テクスチャの形式判定に使う） */
    img->alpha_opaque = 1;
    {
        const Uint32 *px = (const Uint32 *)rgba->pixels;
        long n = (long)rgba->w * rgba->h;
        for (long i = 0; i < n; i++) {
            if ((px[i] >> 24) != 0xFFu) { img->alpha_opaque = 0; break; }
        }
    }
    return 1;
}

int bga_decode_file(const char *path, BgaImage *img)
{
    memset(img, 0, sizeof(*img));
    img->tex = NULL;
    img->tex_key = NULL;
    if (bga_path_is_movie(path)) { img->is_movie = 1; return 0; }

    /* BMP は SDL、PNG 等は stb_image を第一選択にし、拡張子と実体が
     * 違うケースに備えて相互にフォールバックする（Miyoo版の流儀） */
    if (has_ext(path, ".bmp")) {
        SDL_Surface *s = SDL_LoadBMP(path);
        if (s) return adopt_surface(img, s, 1);
    }
    {
        int w = 0, h = 0, ch = 0;
        unsigned char *data = stbi_load(path, &w, &h, &ch, 4);
        if (data) {
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(
                data, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
            if (!s) { stbi_image_free(data); return 0; }
            /* サーフェスが pixels を借りている間は data を生かす必要が
             * あるため、adopt 側の変換でコピーを作ってから解放する */
            int ok = adopt_surface(img, s, has_ext(path, ".bmp"));
            stbi_image_free(data);
            return ok;
        }
    }
    if (!has_ext(path, ".bmp")) {
        SDL_Surface *s = SDL_LoadBMP(path);
        if (s) return adopt_surface(img, s, 1);
    }
    return 0;
}

void bga_image_free(BgaImage *img)
{
    if (!img) return;
    if (img->tex_key && !img->tex_key_shared) SDL_DestroyTexture(img->tex_key);
    if (img->tex) SDL_DestroyTexture(img->tex);
    if (img->surf) SDL_FreeSurface(img->surf);
    if (img->movie) movie_close(img->movie);
    free(img->movie_path);
    free(img->upscaled_path);
    memset(img, 0, sizeof(*img));
}

void bga_image_pixel(const BgaImage *img, int x, int y,
                     int *r, int *g, int *b, int *a)
{
    *r = *g = *b = *a = 0;
    if (!img || !img->surf) return;
    if (x < 0 || y < 0 || x >= img->w || y >= img->h) return;
    const Uint32 *row = (const Uint32 *)((const Uint8 *)img->surf->pixels +
                                         (size_t)y * (size_t)img->surf->pitch);
    Uint32 v = row[x];
    *r = (int)(v & 0xFFu);
    *g = (int)((v >> 8) & 0xFFu);
    *b = (int)((v >> 16) & 0xFFu);
    *a = (int)((v >> 24) & 0xFFu);
}

/* ------------------------------------------------------------------ */
/* バンク                                                              */
/* ------------------------------------------------------------------ */

/* 動画を再生しない場合（play_movie=0／デコーダ不可）の黒
 * サーフェス。surf が無いままだと余白モード側で「表示画像
 * 無し」扱いになり、余白色や前曲のぼかしが残って黒表示に
 * ならないため、アスペクト比だけ保った小さい黒画像を置く。
 * src_w/src_h には実寸法（不明なら 16:9）を入れる */
static void bga_set_black_movie(BgaImage *img, int src_w, int src_h)
{
    if (src_w < 1 || src_h < 1) { src_w = 16; src_h = 9; }
    int w = 64, h = (int)(64.0 * src_h / src_w + 0.5);
    if (h > 64) { h = 64; w = (int)(64.0 * src_w / src_h + 0.5); }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(
        0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return;
    SDL_FillRect(surf, NULL,
                 SDL_MapRGBA(surf->format, 0, 0, 0, 255));
    img->surf = surf;
    img->w = w;
    img->h = h;
    img->src_w = src_w;
    img->src_h = src_h;
    img->alpha_opaque = 1;
}

int bga_bank_load(BgaBank *bank, const BmsChart *chart)
{
    return bga_bank_load_ex(bank, chart, 1);
}

int bga_bank_load_ex(BgaBank *bank, const BmsChart *chart,
                     int play_movie)
{
    memset(bank, 0, sizeof(*bank));
    char path[1400];
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (!chart->bmp_defined[id]) continue;
        const char *name = chart->bmp_name[id];
        if (!name[0]) continue;
        snprintf(path, sizeof path, "%s/%s", chart->dir, name);
        BgaImage *img = &bank->images[id];
        if (bga_path_is_movie(path)) {
            /* 動画: デコーダを開く（フレームデコードは描画時に遅延）。
             * アップスケール済みキャッシュがあればそちらを優先し、
             * 開けなければ原素材、それも駄目なら従来どおり
             * 検出・登録のみ（ファイルが存在するものだけ） */
            FILE *fp = fopen(path, "rb");
            if (!fp) {
                SDL_Log("bga: movie not found, skipped: %s", path);
                continue;
            }
            fclose(fp);
            img->is_movie = 1;
            img->movie_presented_ms = -1.0;
            if (!play_movie) {
                /* プレイ動画 OFF（config の play_movie）:
                 * 再生はせず黒表示で登録する。loaded にするので
                 * 土台 BGA あり扱いが保たれ、生成映像への
                 * 置き換えは起きない。寸法だけデコーダを開いて
                 * 確認し、すぐ閉じる（レイアウト判定と黒矩形の
                 * アスペクト比を再生時と揃えるため） */
                char used[1400];
                int up = 0, mw = 0, mh = 0;
                Movie *probe = movie_open_bga(path, used,
                                              sizeof used, &up);
                if (probe) {
                    mw = movie_width(probe);
                    mh = movie_height(probe);
                    movie_close(probe);
                }
                bga_set_black_movie(img, mw, mh);
                SDL_Log("bga: movie disabled (play_movie=0), "
                        "black: %s", path);
                bank->loaded[id] = 1;
                bank->loaded_count++;
                bank->movie_count++;
                continue;
            }
            char used[1400];
            int up = 0;
            Movie *mv = movie_open_bga(path, used, sizeof used, &up);
            if (mv) {
                img->movie = mv;
                img->movie_path = strdup(used);
                img->movie_upscaled = up;
                img->w = img->src_w = movie_width(mv);
                img->h = img->src_h = movie_height(mv);
                img->alpha_opaque = 1;
                SDL_Log("bga: movie opened: %s (backend=%s %dx%d "
                        "fps=%.2f upscaled=%d)",
                        used, movie_backend_name(mv), img->w, img->h,
                        movie_fps(mv), up);
            } else {
                SDL_Log("bga: movie decoder unavailable, black: %s", path);
                bga_set_black_movie(img, 0, 0);
            }
            bank->loaded[id] = 1;
            bank->loaded_count++;
            bank->movie_count++;
            continue;
        }
        if (bank->total_bytes > BGA_BANK_LIMIT_BYTES) {
            SDL_Log("bga: bank limit reached, skipped: %s", path);
            continue;
        }
        /* 静止画: アップスケール済みキャッシュ（PNG、変換側の命名
         * 規則 {stem}__{model}__x{scale}__{sha256先頭16}.png）が
         * あればそちらを優先する。デコードに失敗したら原素材へ
         * フォールバックする（動画版 movie_open_bga と同じ流儀） */
        int decoded = 0;
        char cached[1400];
        if (bga_image_find_upscaled(path, cached, sizeof cached)) {
            if (bga_decode_file(cached, img)) {
                img->upscaled = 1;
                img->upscaled_path = strdup(cached);
                /* 透過仕様（BMP の黒抜き）は原素材の形式で決まる。
                 * キャッシュは常に PNG のため、原素材が BMP なら
                 * from_bmp を原素材基準に戻す */
                if (has_ext(path, ".bmp")) img->from_bmp = 1;
                SDL_Log("bga: upscaled image used: %s -> %s (%dx%d)",
                        path, cached, img->src_w, img->src_h);
                decoded = 1;
            } else {
                SDL_Log("bga: upscaled image decode failed, "
                        "falling back: %s", cached);
            }
        }
        if (!decoded && bga_decode_file(path, img)) decoded = 1;
        if (decoded) {
            bank->loaded[id] = 1;
            bank->loaded_count++;
            bank->total_bytes += (size_t)img->w * (size_t)img->h * 4u;
        } else {
            SDL_Log("bga: decode failed, skipped: %s", path);
        }
    }
    return 1;
}

int bga_has_loaded_base(const BgaBank *bank, const BmsChart *chart)
{
    if (!bank || !chart) return 0;
    for (int i = 0; i < chart->bga_count; i++) {
        const BmsBgaEvent *e = &chart->bga[i];
        if (e->kind != BMS_BGA_BASE) continue;
        if (e->bmp >= 0 && e->bmp < BMS_MAX_DEFS &&
            bank->loaded[e->bmp])
            return 1;
    }
    return 0;
}

/* 生成映像のライブ注入（bga.h の契約参照）。失敗時は
 * bank/chart とも無変更で -1 を返す */
int bga_inject_genbga_live(BgaBank *bank, BmsChart *chart, int w, int h)
{
    if (!bank || !chart) return -1;
    if (w < 1 || h < 1 || w > BGA_MAX_DIM || h > BGA_MAX_DIM) {
        SDL_Log("genbga: bad live size %dx%d, not injected", w, h);
        return -1;
    }
    if (bga_has_loaded_base(bank, chart)) {
        SDL_Log("genbga: loaded base BGA exists, not injected");
        return -1;
    }
    /* 未使用 ID（00 は「空スロット」規約のため 1 から探す）。
     * レイヤー/ミスイベントが参照する未定義 ID も避ける
     * （注入画像がそのままレイヤー/ミスとして出てしまうため。
     * 土台イベントの参照 ID は未ロード分を後段で除去するので
     * 避けなくてよい） */
    int id = -1;
    for (int i = 1; i < BMS_MAX_DEFS && id < 0; i++) {
        if (chart->bmp_defined[i] || bank->loaded[i]) continue;
        int referenced = 0;
        for (int e = 0; e < chart->bga_count; e++) {
            if (chart->bga[e].kind != BMS_BGA_BASE &&
                chart->bga[e].bmp == i) { referenced = 1; break; }
        }
        if (!referenced) id = i;
    }
    if (id < 0) {
        SDL_Log("genbga: no free bmp id, not injected");
        return -1;
    }

    /* 初期フレームは黒（最初の生成フレームが届くまでの土台） */
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(
        0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!surf) {
        SDL_Log("genbga: cannot create live surface %dx%d", w, h);
        return -1;
    }
    SDL_FillRect(surf, NULL,
                 SDL_MapRGBA(surf->format, 0, 0, 0, 255));

    /* イベント配列を先に 1 件分広げておく（この後の除去・挿入は
     * 失敗しないため、失敗時に chart を無変更で返せる） */
    BmsBgaEvent *grown = realloc(chart->bga,
        sizeof(BmsBgaEvent) * (size_t)(chart->bga_count + 1));
    if (!grown) {
        SDL_FreeSurface(surf);
        SDL_Log("genbga: out of memory, not injected");
        return -1;
    }
    chart->bga = grown;

    /* 既存の土台イベントのうち読み込めていないもの（#BMP 未定義・
     * 素材未ロード）を除去する。残すと時刻 0 の注入イベントより
     * 後のものが生成映像を未ロード画像（黒）で上書きしてしまう。
     * レイヤー/ミスイベントはそのまま残す */
    int kept = 0, removed = 0;
    for (int i = 0; i < chart->bga_count; i++) {
        BmsBgaEvent e = chart->bga[i];
        if (e.kind == BMS_BGA_BASE &&
            !(e.bmp >= 0 && e.bmp < BMS_MAX_DEFS &&
              bank->loaded[e.bmp])) {
            removed++;
            continue;
        }
        chart->bga[kept++] = e;
    }
    chart->bga_count = kept;

    /* 先頭へ土台イベントを挿入する（bga_state_at は時刻昇順前提。
     * 先頭の時刻 0 なら昇順は保たれる） */
    memmove(&chart->bga[1], &chart->bga[0],
            sizeof(BmsBgaEvent) * (size_t)chart->bga_count);
    chart->bga[0].time_ms = 0.0;
    chart->bga[0].kind = BMS_BGA_BASE;
    chart->bga[0].bmp = id;
    chart->bga[0].seq = -1;   /* 既存イベントより前に現れた扱い */
    chart->bga_count++;

    BgaImage *img = &bank->images[id];
    memset(img, 0, sizeof(*img));
    img->surf = surf;
    img->w = img->src_w = w;
    img->h = img->src_h = h;
    img->is_movie = 0;
    img->is_live = 1;
    img->alpha_opaque = 1;
    bank->loaded[id] = 1;
    bank->loaded_count++;
    bank->total_bytes += (size_t)w * (size_t)h * 4u;
    SDL_Log("genbga: injected live id=%d %dx%d "
            "(removed %d unloaded base events)", id, w, h, removed);
    return id;
}

void bga_genbga_apply_frame(BgaBank *bank, const unsigned char *rgba,
                            int w, int h, int pitch)
{
    if (!bank || !rgba || w < 1 || h < 1 || pitch < w * 4) return;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        BgaImage *img = &bank->images[id];
        if (!img->is_live || !img->surf) continue;
        if (img->w != w || img->h != h) return;   /* 寸法不一致は無視 */
        for (int y = 0; y < h; y++) {
            memcpy((unsigned char *)img->surf->pixels +
                       (size_t)y * (size_t)img->surf->pitch,
                   rgba + (size_t)y * (size_t)pitch,
                   (size_t)w * 4u);
        }
        /* テクスチャは保持し、描画スレッド側で UpdateTexture
         * させる（破棄・再作成は毎フレームの確保＋全面アップ
         * ロードでカクつき要因だった） */
        img->tex_dirty = 1;
        return;
    }
}

int bga_remove_genbga_live(BgaBank *bank, BmsChart *chart)
{
    if (!bank || !chart) return 0;
    int removed = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        BgaImage *img = &bank->images[id];
        if (!img->is_live) continue;
        /* 注入土台イベント（この ID を参照する土台）を除去 */
        int kept = 0;
        for (int i = 0; i < chart->bga_count; i++) {
            BmsBgaEvent e = chart->bga[i];
            if (e.kind == BMS_BGA_BASE && e.bmp == id) continue;
            chart->bga[kept++] = e;
        }
        chart->bga_count = kept;
        if (bank->loaded[id]) {
            bank->loaded[id] = 0;
            if (bank->loaded_count > 0) bank->loaded_count--;
            size_t bytes = (size_t)img->w * (size_t)img->h * 4u;
            bank->total_bytes = bank->total_bytes >= bytes
                ? bank->total_bytes - bytes : 0;
        }
        bga_image_free(img);
        removed = 1;
    }
    if (removed) SDL_Log("genbga: live injection removed");
    return removed;
}

void bga_bank_free(BgaBank *bank)
{
    if (!bank) return;
    for (int id = 0; id < BMS_MAX_DEFS; id++)
        if (bank->loaded[id] || bank->images[id].surf)
            bga_image_free(&bank->images[id]);
    memset(bank, 0, sizeof(*bank));
}

/* ------------------------------------------------------------------ */
/* 状態計算（Miyoo版 bga_state_at のロジックをそのまま移植）           */
/* ------------------------------------------------------------------ */

void bga_state_at(const BmsChart *chart, double pos_ms, double last_poor_ms,
                  BgaState *out)
{
    out->base_bmp = -1;
    out->layer_bmp = -1;
    out->miss_bmp = -1;
    out->miss_visible = 0;
    out->base_since_ms = -1.0;
    out->layer_since_ms = -1.0;
    out->miss_since_ms = -1.0;
    out->pos_ms = pos_ms;
    /* bga テーブルは時刻昇順。pos_ms までの最新イベントを kind ごとに取る */
    for (int i = 0; i < chart->bga_count; i++) {
        const BmsBgaEvent *e = &chart->bga[i];
        if (e->time_ms > pos_ms) break;
        /* イベントは全て bmp >= 1（00 はパーサーが読み捨てる）。
         * 最新イベントの画像がそのまま現在表示として持続する */
        int id = e->bmp;
        if (e->kind == BMS_BGA_BASE) {
            out->base_bmp = id;
            out->base_since_ms = e->time_ms;
        }
        else if (e->kind == BMS_BGA_LAYER) {
            out->layer_bmp = id;
            out->layer_since_ms = e->time_ms;
        }
        else if (e->kind == BMS_BGA_MISS) {
            out->miss_bmp = id;
            out->miss_since_ms = e->time_ms;
        }
    }
    if (out->miss_bmp >= 0 && last_poor_ms >= 0.0 &&
        pos_ms >= last_poor_ms &&
        (pos_ms - last_poor_ms) < BGA_MISS_SHOW_MS)
        out->miss_visible = 1;
}

/* ------------------------------------------------------------------ */
/* テクスチャ化と描画                                                  */
/* ------------------------------------------------------------------ */

/* keyed=0: 不透明版（α を 255 に倒す。α 全面 255 なら変換なし）。
 * keyed=1: 透過版（BMP は黒を α=0 に、PNG は α のまま） */
static SDL_Texture *bga_texture(SDL_Renderer *ren, BgaImage *img, int keyed)
{
    if (!img->surf) return NULL;
    if (!keyed) {
        if (img->tex) {
            if (img->is_live && img->tex_dirty) {
                SDL_UpdateTexture(img->tex, NULL, img->surf->pixels,
                                  img->surf->pitch);
                img->tex_dirty = 0;
            }
            return img->tex;
        }
        if (img->is_live) {
            /* ライブ画像はストリーミングテクスチャで作り、
             * 以後は UpdateTexture で差し替える */
            img->tex = SDL_CreateTexture(
                ren, SDL_PIXELFORMAT_RGBA32,
                SDL_TEXTUREACCESS_STREAMING, img->w, img->h);
            if (img->tex) {
                SDL_SetTextureBlendMode(img->tex, SDL_BLENDMODE_NONE);
                SDL_UpdateTexture(img->tex, NULL, img->surf->pixels,
                                  img->surf->pitch);
                img->tex_dirty = 0;
            }
            return img->tex;
        }
        SDL_Surface *src = img->surf;
        SDL_Surface *opaque = NULL;
        if (!img->alpha_opaque) {
            opaque = SDL_ConvertSurfaceFormat(img->surf,
                                              SDL_PIXELFORMAT_RGBA32, 0);
            if (!opaque) return NULL;
            Uint32 *px = (Uint32 *)opaque->pixels;
            long n = (long)opaque->w * opaque->h;
            for (long i = 0; i < n; i++) px[i] |= 0xFF000000u;
            src = opaque;
        }
        img->tex = SDL_CreateTextureFromSurface(ren, src);
        if (img->tex)
            SDL_SetTextureBlendMode(img->tex, img->alpha_opaque
                                        ? SDL_BLENDMODE_NONE
                                        : SDL_BLENDMODE_BLEND);
        if (opaque) SDL_FreeSurface(opaque);
        return img->tex;
    }
    if (img->tex_key_ready) return img->tex_key;
    img->tex_key_ready = 1;
    if (!img->from_bmp) {
        /* PNG 等は α をそのまま使う。不透明版と共有できる場合は共有 */
        if (img->alpha_opaque) {
            img->tex_key = bga_texture(ren, img, 0);
            img->tex_key_shared = 1;
            return img->tex_key;
        }
        img->tex_key = SDL_CreateTextureFromSurface(ren, img->surf);
        if (img->tex_key)
            SDL_SetTextureBlendMode(img->tex_key, SDL_BLENDMODE_BLEND);
        return img->tex_key;
    }
    /* BMP: 黒 (0,0,0) を透過色にする */
    {
        SDL_Surface *keyed_surf = SDL_ConvertSurfaceFormat(
            img->surf, SDL_PIXELFORMAT_RGBA32, 0);
        if (!keyed_surf) return NULL;
        Uint32 *px = (Uint32 *)keyed_surf->pixels;
        long n = (long)keyed_surf->w * keyed_surf->h;
        for (long i = 0; i < n; i++)
            if ((px[i] & 0x00FFFFFFu) == 0) px[i] = 0;
        img->tex_key = SDL_CreateTextureFromSurface(ren, keyed_surf);
        if (img->tex_key)
            SDL_SetTextureBlendMode(img->tex_key, SDL_BLENDMODE_BLEND);
        SDL_FreeSurface(keyed_surf);
        return img->tex_key;
    }
}

/* 画像を area にアスペクト維持でフィットさせる矩形（Miyoo版と同式） */
static void bga_fit_rect(const BgaImage *img, const SDL_Rect *area,
                         SDL_Rect *dst)
{
    int iw = img->w, ih = img->h;
    if (iw < 1 || ih < 1) { *dst = *area; return; }
    int dw = area->w;
    int dh = (int)((double)dw * ih / iw);
    if (dh > area->h) {
        dh = area->h;
        dw = (int)((double)dh * iw / ih);
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    dst->x = area->x + (area->w - dw) / 2;
    dst->y = area->y + (area->h - dh) / 2;
    dst->w = dw;
    dst->h = dh;
}

static void draw_fit(SDL_Renderer *ren, BgaImage *img, int keyed,
                     const SDL_Rect *area)
{
    SDL_Texture *tex = bga_texture(ren, img, keyed);
    if (!tex) return;
    SDL_Rect dst;
    bga_fit_rect(img, area, &dst);
    SDL_RenderCopy(ren, tex, NULL, &dst);
}

static int bank_image_ok(const BgaBank *bank, int id)
{
    /* 動画は最新フレームが surf に入っていれば静止画と同じ扱い */
    return id >= 0 && id < BMS_MAX_DEFS && bank->loaded[id] &&
           bank->images[id].surf != NULL;
}

/* 動画 ID のフレームを state の時刻まで進める。新しいフレームが
 * 提示されたらキャッシュ済みテクスチャを作り直させる */
static void bga_movie_update(BgaBank *bank, int id, double since_ms,
                             double pos_ms)
{
    if (id < 0 || id >= BMS_MAX_DEFS || !bank->loaded[id]) return;
    BgaImage *img = &bank->images[id];
    if (!img->is_movie || !img->movie) return;
    double rel = pos_ms - since_ms;
    if (rel < 0) rel = 0;
    if (!img->surf) {
        img->surf = SDL_CreateRGBSurfaceWithFormat(
            0, img->w, img->h, 32, SDL_PIXELFORMAT_RGBA32);
        if (!img->surf) return;
        /* 初期状態は黒（デコード前の区間と終端保持の土台） */
        SDL_FillRect(img->surf, NULL, 0xFF000000u);
    }
    int r = movie_frame_at(img->movie, rel, img->surf);
    if (r == 1) {
        img->movie_presented_ms = movie_presented_ms(img->movie);
        img->movie_frames = movie_frames_presented(img->movie);
        if (img->tex_key && !img->tex_key_shared)
            SDL_DestroyTexture(img->tex_key);
        img->tex_key = NULL;
        img->tex_key_ready = 0;
        img->tex_key_shared = 0;
        if (img->tex) { SDL_DestroyTexture(img->tex); img->tex = NULL; }
        if ((img->movie_frames % 600) == 0)
            SDL_Log("bga: movie frames=%ld presented=%.0fms rel=%.0fms",
                    img->movie_frames, img->movie_presented_ms, rel);
    }
}

void bga_render(SDL_Renderer *ren, BgaBank *bank, const BgaState *state,
                const SDL_Rect *area)
{
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderFillRect(ren, area);
    bga_movie_update(bank, state->base_bmp, state->base_since_ms,
                     state->pos_ms);
    bga_movie_update(bank, state->layer_bmp, state->layer_since_ms,
                     state->pos_ms);
    if (state->miss_visible)
        bga_movie_update(bank, state->miss_bmp, state->miss_since_ms,
                         state->pos_ms);
    if (bank_image_ok(bank, state->base_bmp))
        draw_fit(ren, &bank->images[state->base_bmp], 0, area);
    if (bank_image_ok(bank, state->layer_bmp))
        draw_fit(ren, &bank->images[state->layer_bmp], 1, area);
    if (state->miss_visible && bank_image_ok(bank, state->miss_bmp))
        draw_fit(ren, &bank->images[state->miss_bmp], 1, area);
}

int bga_base_is_movie(const BgaBank *bank, const BgaState *state)
{
    int id = state->base_bmp;
    return id >= 0 && id < BMS_MAX_DEFS && bank->loaded[id] &&
           bank->images[id].is_movie;
}

int bga_layer_is_movie(const BgaBank *bank, const BgaState *state)
{
    int id = state->layer_bmp;
    return id >= 0 && id < BMS_MAX_DEFS && bank->loaded[id] &&
           bank->images[id].is_movie;
}
