/*
 * sjis.c - Shift_JIS -> UTF-8 変換の実装。方針は sjis.h 参照。
 */

#include "sjis.h"
#include "sjis_table.h"

#include <string.h>

int sjis_lookup(unsigned int sjis_code)
{
    int lo = 0, hi = SJIS_TABLE_COUNT - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        unsigned int code = SJIS_TABLE[mid].sjis;
        if (code == sjis_code) return SJIS_TABLE[mid].uni;
        if (code < sjis_code) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static int is_lead_byte(unsigned char c)
{
    return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC);
}

/* コードポイントを UTF-8 で out に書き、書いたバイト数を返す */
static size_t put_utf8(unsigned int cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

size_t sjis_to_utf8(const char *in, char *out, size_t out_cap)
{
    if (out_cap == 0) return 0;
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)in;
    while (*p) {
        unsigned int cp;
        size_t adv;
        unsigned char c = *p;
        if (c < 0x80) {
            cp = c;
            adv = 1;
        } else if (c >= 0xA1 && c <= 0xDF) {
            int u = sjis_lookup(c);
            cp = (u >= 0) ? (unsigned int)u : 0xFFFD;
            adv = 1;
        } else if (is_lead_byte(c) && p[1]) {
            int u = sjis_lookup(((unsigned int)c << 8) | p[1]);
            if (u >= 0) {
                cp = (unsigned int)u;
                adv = 2;
            } else {
                cp = '?';
                adv = 1;   /* リードバイトだけ消費し、続きは再解釈する */
            }
        } else {
            cp = '?';
            adv = 1;
        }
        char tmp[3];
        size_t need = put_utf8(cp, tmp);
        if (o + need >= out_cap) break;   /* NUL の分を残して止める */
        memcpy(out + o, tmp, need);
        o += need;
        p += adv;
    }
    out[o] = '\0';
    return o;
}

int utf8_is_valid(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) { p++; continue; }
        int len;
        unsigned long cp;
        if ((*p & 0xE0) == 0xC0)      { len = 2; cp = *p & 0x1F; }
        else if ((*p & 0xF0) == 0xE0) { len = 3; cp = *p & 0x0F; }
        else if ((*p & 0xF8) == 0xF0) { len = 4; cp = *p & 0x07; }
        else return 0;
        for (int i = 1; i < len; i++) {
            if ((p[i] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) ||
            (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return 0;
        p += len;
    }
    return 1;
}

size_t text_to_utf8(const char *in, char *out, size_t out_cap)
{
    if (out_cap == 0) return 0;
    const unsigned char *p = (const unsigned char *)in;
    /* UTF-8 BOM は取り除く */
    if (p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) p += 3;
    if (!utf8_is_valid((const char *)p))
        return sjis_to_utf8((const char *)p, out, out_cap);
    /* 整形式の UTF-8: 文字境界を割らないようそのままコピーする */
    size_t o = 0;
    while (*p) {
        int len = (*p < 0x80) ? 1
                : ((*p & 0xE0) == 0xC0) ? 2
                : ((*p & 0xF0) == 0xE0) ? 3 : 4;
        if (o + (size_t)len >= out_cap) break;
        memcpy(out + o, p, (size_t)len);
        o += (size_t)len;
        p += len;
    }
    out[o] = '\0';
    return o;
}
