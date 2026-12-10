/*
 * fontjp.c - 日本語フォント描画の実装（FUEKEY169 移植版）。
 * 方針は fontjp.h 参照。Miyoo版からの切り分けは src/render/NOTES.md:
 * GENBGA 実験用の計測キャッシュ（FUEKEY_EXP_GB_FASTTEXT）と実験
 * プロファイル（FUEKEY_EXP_GB_PROF）は持ち込まず、描画中核
 * （stb_truetype ラスタライズ＋文字列テクスチャ LRU）のみ移植した。
 */

#include "fontjp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_STB_TRUETYPE
#include "stb_truetype.h"
#endif

#define FONTJP_CACHE_MAX 64

typedef struct {
    char *text;
    int size;
    SDL_Texture *tex;
    int w, h;
    unsigned last_used;
} CacheEntry;

struct FontJp {
#ifdef HAVE_STB_TRUETYPE
    stbtt_fontinfo info;
#endif
    unsigned char *data;        /* フォントファイル全体 */
    int ascent, descent, line_gap;
    SDL_Renderer *cache_ren;    /* キャッシュのテクスチャが属するレンダラ */
    CacheEntry cache[FONTJP_CACHE_MAX];
    unsigned tick;
};

FontJp *fontjp_load(const char *path)
{
#ifdef HAVE_STB_TRUETYPE
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0) { fclose(fp); return NULL; }
    unsigned char *data = malloc((size_t)size);
    if (!data) { fclose(fp); return NULL; }
    if (fread(data, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp);
        free(data);
        return NULL;
    }
    fclose(fp);

    FontJp *font = calloc(1, sizeof(FontJp));
    if (!font) { free(data); return NULL; }
    font->data = data;
    int offset = stbtt_GetFontOffsetForIndex(data, 0);
    if (offset < 0 || !stbtt_InitFont(&font->info, data, offset)) {
        free(data);
        free(font);
        return NULL;
    }
    stbtt_GetFontVMetrics(&font->info, &font->ascent, &font->descent,
                          &font->line_gap);
    return font;
#else
    (void)path;
    return NULL;
#endif
}

static char *dup_str(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void cache_flush(FontJp *font)
{
    for (int i = 0; i < FONTJP_CACHE_MAX; i++) {
        if (font->cache[i].tex) SDL_DestroyTexture(font->cache[i].tex);
        free(font->cache[i].text);
        font->cache[i].tex = NULL;
        font->cache[i].text = NULL;
    }
    font->cache_ren = NULL;
}

void fontjp_cache_flush(FontJp *font)
{
    if (font) cache_flush(font);
}

void fontjp_free(FontJp *font)
{
    if (!font) return;
    cache_flush(font);
    free(font->data);
    free(font);
}

/* UTF-8 の1文字をデコードする。cp にコードポイント、戻り値はバイト数。
 * 不正なバイトは '?' として1バイト進む */
static int utf8_decode(const char *s, unsigned int *cp)
{
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) { *cp = c; return 1; }
    int n;
    unsigned int v;
    if ((c & 0xE0) == 0xC0) { n = 2; v = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { n = 3; v = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { n = 4; v = c & 0x07; }
    else { *cp = '?'; return 1; }
    for (int i = 1; i < n; i++) {
        unsigned char cc = (unsigned char)s[i];
        if ((cc & 0xC0) != 0x80) { *cp = '?'; return 1; }
        v = (v << 6) | (cc & 0x3F);
    }
    *cp = v;
    return n;
}

#ifdef HAVE_STB_TRUETYPE
static float font_scale(const FontJp *font, int pixel_size)
{
    if (pixel_size < 6) pixel_size = 6;
    if (pixel_size > 96) pixel_size = 96;
    return stbtt_ScaleForPixelHeight(&font->info, (float)pixel_size);
}

static int glyph_advance(const FontJp *font, unsigned int cp, float scale)
{
    int adv = 0, lsb = 0;
    int gi = stbtt_FindGlyphIndex(&font->info, (int)cp);
    if (gi == 0 && cp != 0) {
        gi = stbtt_FindGlyphIndex(&font->info, '?');
        if (gi == 0) return 0;
    }
    stbtt_GetGlyphHMetrics(&font->info, gi, &adv, &lsb);
    return (int)(adv * scale + 0.5f);
}
#endif

int fontjp_text_width(const FontJp *font, const char *utf8, int pixel_size)
{
#ifdef HAVE_STB_TRUETYPE
    if (!font || !utf8) return 0;
    /* 描画済み文字列の幅はテクスチャキャッシュが保持している
     * （render_surface の幅はこの関数の戻り値そのもの）ので、
     * グリフ走査をせず即答する */
    for (int i = 0; i < FONTJP_CACHE_MAX; i++) {
        const CacheEntry *e = &font->cache[i];
        if (e->tex && e->size == pixel_size &&
            strcmp(e->text, utf8) == 0)
            return e->w;
    }
    float scale = font_scale(font, pixel_size);
    int w = 0;
    unsigned int prev = 0;
    const char *p = utf8;
    while (*p) {
        unsigned int cp;
        p += utf8_decode(p, &cp);
        if (prev)
            w += (int)(stbtt_GetCodepointKernAdvance(
                            &font->info, (int)prev, (int)cp) * scale + 0.5f);
        w += glyph_advance(font, cp, scale);
        prev = cp;
    }
    return w;
#else
    (void)font; (void)utf8; (void)pixel_size;
    return 0;
#endif
}

int fontjp_line_height(const FontJp *font, int pixel_size)
{
#ifdef HAVE_STB_TRUETYPE
    if (!font) return pixel_size;
    float scale = font_scale(font, pixel_size);
    return (int)((font->ascent - font->descent) * scale + 0.5f);
#else
    (void)font;
    return pixel_size;
#endif
}

long fontjp_cache_bytes(const FontJp *font)
{
    if (!font) return 0;
    long total = 0;
    for (int i = 0; i < FONTJP_CACHE_MAX; i++)
        if (font->cache[i].tex)
            total += (long)font->cache[i].w * font->cache[i].h * 4;
    return total;
}

int fontjp_text_ink_center(const FontJp *font, const char *utf8,
                           int pixel_size)
{
#ifdef HAVE_STB_TRUETYPE
    if (!font || !utf8) return pixel_size / 2;
    float scale = font_scale(font, pixel_size);
    float baseline = font->ascent * scale;
    int have = 0;
    int y0min = 0, y1max = 0;
    const char *p = utf8;
    while (*p) {
        unsigned int cp;
        p += utf8_decode(p, &cp);
        int gi = stbtt_FindGlyphIndex(&font->info, (int)cp);
        if (gi == 0) continue;
        int x0, y0, x1, y1;
        stbtt_GetGlyphBitmapBox(&font->info, gi, scale, scale,
                                &x0, &y0, &x1, &y1);
        if (x1 <= x0 || y1 <= y0) continue;   /* 空白などインク無し */
        if (!have || y0 < y0min) y0min = y0;
        if (!have || y1 > y1max) y1max = y1;
        have = 1;
    }
    if (!have)
        return (int)((font->ascent - font->descent) * scale * 0.5f + 0.5f);
    return (int)(baseline + (y0min + y1max) * 0.5f + 0.5f);
#else
    (void)font; (void)utf8;
    return pixel_size / 2;
#endif
}

int fontjp_text_ink_center_x(const FontJp *font, const char *utf8,
                             int pixel_size)
{
#ifdef HAVE_STB_TRUETYPE
    if (!font || !utf8) return 0;
    float scale = font_scale(font, pixel_size);
    int pen = 0;
    unsigned int prev = 0;
    int have = 0;
    int x0min = 0, x1max = 0;
    const char *p = utf8;
    while (*p) {
        unsigned int cp;
        p += utf8_decode(p, &cp);
        if (prev)
            pen += (int)(stbtt_GetCodepointKernAdvance(
                            &font->info, (int)prev, (int)cp) * scale + 0.5f);
        int gi = stbtt_FindGlyphIndex(&font->info, (int)cp);
        if (gi != 0) {
            int x0, y0, x1, y1;
            stbtt_GetGlyphBitmapBox(&font->info, gi, scale, scale,
                                    &x0, &y0, &x1, &y1);
            if (x1 > x0) {
                if (!have || pen + x0 < x0min) x0min = pen + x0;
                if (!have || pen + x1 > x1max) x1max = pen + x1;
                have = 1;
            }
            pen += glyph_advance(font, cp, scale);
        }
        prev = cp;
    }
    if (!have) return pen / 2;
    return (x0min + x1max) / 2;
#else
    (void)font; (void)utf8;
    return pixel_size / 2;
#endif
}

#ifdef HAVE_STB_TRUETYPE
/* 文字列を白＋アルファのサーフェスに焼く */
static SDL_Surface *render_surface(FontJp *font, const char *utf8,
                                   int pixel_size, int *out_w, int *out_h)
{
    float scale = font_scale(font, pixel_size);
    int w = fontjp_text_width(font, utf8, pixel_size);
    int h = (int)((font->ascent - font->descent) * scale + 0.5f);
    if (w <= 0 || h <= 0) return NULL;
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32,
                                                       SDL_PIXELFORMAT_RGBA32);
    if (!surf) return NULL;
    int baseline = (int)(font->ascent * scale + 0.5f);
    int x = 0;
    unsigned int prev = 0;
    const char *p = utf8;
    while (*p) {
        unsigned int cp;
        p += utf8_decode(p, &cp);
        if (prev)
            x += (int)(stbtt_GetCodepointKernAdvance(
                            &font->info, (int)prev, (int)cp) * scale + 0.5f);
        int gi = stbtt_FindGlyphIndex(&font->info, (int)cp);
        if (gi == 0 && cp != 0) gi = stbtt_FindGlyphIndex(&font->info, '?');
        if (gi != 0) {
            int gw = 0, gh = 0, xo = 0, yo = 0;
            unsigned char *bmp = stbtt_GetGlyphBitmap(
                &font->info, scale, scale, gi, &gw, &gh, &xo, &yo);
            if (bmp) {
                for (int gy = 0; gy < gh; gy++) {
                    int sy = baseline + yo + gy;
                    if (sy < 0 || sy >= h) continue;
                    Uint32 *row = (Uint32 *)((Uint8 *)surf->pixels +
                                             sy * surf->pitch);
                    for (int gx = 0; gx < gw; gx++) {
                        int sx = x + xo + gx;
                        if (sx < 0 || sx >= w) continue;
                        unsigned char a = bmp[gy * gw + gx];
                        if (a == 0) continue;
                        Uint32 cur = row[sx];
                        unsigned char ca = (unsigned char)(cur >> 24);
                        if (a > ca)
                            row[sx] = 0x00FFFFFFu | ((Uint32)a << 24);
                            /* RGBA32（LE）: 下位から R,G,B,A。白＋アルファ */
                    }
                }
                stbtt_FreeBitmap(bmp, NULL);
            }
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&font->info, gi, &adv, &lsb);
            x += (int)(adv * scale + 0.5f);
        }
        prev = cp;
    }
    *out_w = w;
    *out_h = h;
    return surf;
}
#endif

SDL_Texture *fontjp_texture(FontJp *font, SDL_Renderer *ren,
                            const char *utf8, int pixel_size,
                            int *out_w, int *out_h)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
#ifdef HAVE_STB_TRUETYPE
    if (!font || !ren || !utf8 || !utf8[0]) return NULL;
    if (font->cache_ren && font->cache_ren != ren) cache_flush(font);
    font->cache_ren = ren;
    font->tick++;

    for (int i = 0; i < FONTJP_CACHE_MAX; i++) {
        CacheEntry *e = &font->cache[i];
        if (e->tex && e->size == pixel_size && strcmp(e->text, utf8) == 0) {
            e->last_used = font->tick;
            if (out_w) *out_w = e->w;
            if (out_h) *out_h = e->h;
            return e->tex;
        }
    }

    int w = 0, h = 0;
    SDL_Surface *surf = render_surface(font, utf8, pixel_size, &w, &h);
    if (!surf) return NULL;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ren, surf);
    SDL_FreeSurface(surf);
    if (!tex) return NULL;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    /* 空きが無ければ最古を捨てる */
    CacheEntry *slot = NULL;
    unsigned oldest = 0xFFFFFFFFu;
    for (int i = 0; i < FONTJP_CACHE_MAX; i++) {
        if (!font->cache[i].tex) { slot = &font->cache[i]; break; }
        if (font->cache[i].last_used < oldest) {
            oldest = font->cache[i].last_used;
            slot = &font->cache[i];
        }
    }
    if (slot->tex) SDL_DestroyTexture(slot->tex);
    free(slot->text);
    slot->text = dup_str(utf8);
    if (!slot->text) { SDL_DestroyTexture(tex); return NULL; }
    slot->size = pixel_size;
    slot->tex = tex;
    slot->w = w;
    slot->h = h;
    slot->last_used = font->tick;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return tex;
#else
    (void)font; (void)ren; (void)utf8; (void)pixel_size;
    return NULL;
#endif
}

/* ラウンドDB: 描画アルファ（フェード用）。既定は 255（不透明）。
 * キャッシュ済みテクスチャへ描画のたびに適用するので、使い終わっ
 * たら 255 に戻すこと */
static int g_fontjp_alpha = 255;

void fontjp_set_alpha(int alpha)
{
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    g_fontjp_alpha = alpha;
}

void fontjp_draw(FontJp *font, SDL_Renderer *ren, int x, int y,
                 const char *utf8, int pixel_size, Uint8 r, Uint8 g, Uint8 b)
{
    int w = 0, h = 0;
    SDL_Texture *tex = fontjp_texture(font, ren, utf8, pixel_size, &w, &h);
    if (!tex) return;
    SDL_SetTextureColorMod(tex, r, g, b);
    SDL_SetTextureAlphaMod(tex, (Uint8)g_fontjp_alpha);
    SDL_Rect dst = { x, y, w, h };
    SDL_RenderCopy(ren, tex, NULL, &dst);
}

void fontjp_draw_fit(FontJp *font, SDL_Renderer *ren, int x, int y, int max_w,
                     const char *utf8, int pixel_size,
                     Uint8 r, Uint8 g, Uint8 b)
{
    if (!font || !utf8) return;
    if (fontjp_text_width(font, utf8, pixel_size) <= max_w) {
        fontjp_draw(font, ren, x, y, utf8, pixel_size, r, g, b);
        return;
    }
    /* 収まる所までを文字境界で切って描く */
    char buf[512];
    size_t cap = sizeof(buf) - 1;
    size_t len = strlen(utf8);
    if (len > cap) len = cap;
    memcpy(buf, utf8, len);
    buf[len] = '\0';
    while (len > 0 && fontjp_text_width(font, buf, pixel_size) > max_w) {
        /* 末尾の1文字（UTF-8 の継続バイトを遡る）を落とす */
        len--;
        while (len > 0 && (buf[len] & 0xC0) == 0x80) len--;
        buf[len] = '\0';
    }
    if (len > 0)
        fontjp_draw(font, ren, x, y, buf, pixel_size, r, g, b);
}
