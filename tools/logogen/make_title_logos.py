# -*- coding: utf-8 -*-
"""
FUEKEY169 fallback thumbnail: procedural song-title logo generator
(production version, bundled with the app; based on prototypes v4+v5).
beatmania 4thMIX-6thMIX style per-song title logos.

Usage:
  python3 make_title_logos.py --title T --artist A --genre G \
      [--png out.png] [--gif out.gif]

--png: static logo thumbnail (v4 render: monochrome, app-neutral
       palette, static CRT finish).
--gif: animated hover logo (v5 animation over the same logo, with
       the strengthened "video jump" events added 2026-12-09).
Both outputs are deterministic: sha256(title + "|" + artist) drives
pattern / font / scheme / animation assignment, so the same song
always regenerates the identical image and animation.

Fonts are the bundled Google Fonts (SIL OFL 1.1) in ./fonts next to
this script (see fonts/FONTS.txt). The v4 prototype's Linux system
font fallbacks ("bold" / "notocjk") are replaced by bundled fonts.

v4 changes (per user request 2026-12-09, diffs from v3 ONLY):
1. Finish effect is FIXED to CRT for every song (no per-song effect
   assignment). The CRT keeps v3's parameters (barrel factor 0.10,
   scanline rows 1.0/0.84/0.70, vignette 0.38) but its two chromatic
   parts are reworked to luminance-only so no hue can appear:
   - chromatic aberration (v3: R/B channel rolls) -> a luminance
     difference fringe: (lum shifted +2px) - (lum shifted -2px),
     added equally to all channels (bright/dark edge fringes).
   - aperture grille (v3: per-channel column tint) -> a per-column
     brightness modulation applied equally to all channels.
2. MONOCHROME only: the usable palette is restricted to the NEUTRAL
   subset of the v3 app palette (the 46 white->gray->black entries of
   PALETTE_DEFS; no orange/blue/amber/etc.). The 12 color schemes are
   replaced by 8 monochrome schemes (dark bg + white type, light bg +
   black type, gray-tone role distributions). Variation comes from
   pattern / font / scheme role assignment, not hue. Chromatic
   hard-codes inside patterns (red seal, LED green, gold gradient,
   red tag) are replaced by neutral grays / silver.
- Enforcement (same as v3): after rendering and again after CRT, the
  image is quantized to the (now neutral-only) palette, so every
  output pixel is exactly one of the 46 neutral app colors.

Kept from v3: 21 Google Fonts (SIL OFL 1.1), 18 patterns, app-palette
extraction (JuiceTheme.swift / playview.c / fx.c, see PALETTE_DEFS).

Deterministic assignment:
  h = sha256(title + "|" + artist)
  pattern = h[0] % 18, font = pool[h[1]], scheme = h[3] % 8,
  effect = CRT always. Same song -> byte-identical image.

Output: 480x270 PNG (logo rendered at 2x, downscaled, then CRT at 1x).
"""
import argparse, hashlib, math, os, random, re, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter, ImageChops, ImageEnhance

SS = 2
W, H = 480 * SS, 270 * SS
OW, OH = 480, 270
OUT = os.path.dirname(os.path.abspath(__file__))
FD = os.path.join(OUT, "fonts")

# key -> (file, kind)  kind: latin / cjk
FONT_FILES = {
    "anton":     ("Anton.ttf", "latin"),
    "archivo":   ("ArchivoBlack.ttf", "latin"),
    "bebas":     ("BebasNeue.ttf", "latin"),
    "alfa":      ("AlfaSlabOne.ttf", "latin"),
    "michroma":  ("Michroma.ttf", "latin"),
    "monoton":   ("Monoton.ttf", "latin"),
    "bangers":   ("Bangers.ttf", "latin"),
    "bungee":    ("Bungee.ttf", "latin"),
    "rubikmono": ("RubikMonoOne.ttf", "latin"),
    "wallpoet":  ("Wallpoet.ttf", "latin"),
    "zendots":   ("ZenDots.ttf", "latin"),
    "pirata":    ("PirataOne.ttf", "latin"),
    "righteous": ("Righteous.ttf", "latin"),
    "dotgothic": ("DotGothic16.ttf", "cjk"),
    "kaisei":    ("KaiseiDecol-Bold.ttf", "cjk"),
    "zenmaru":   ("ZenMaruGothic-Black.ttf", "cjk"),
    "shippori":  ("ShipporiMinchoB1-ExtraBold.ttf", "cjk"),
    "trainone":  ("TrainOne.ttf", "cjk"),
    "zentokyo":  ("ZenTokyoZoo.ttf", "cjk"),
    "mplusround": ("MPLUSRounded1c-ExtraBold.ttf", "cjk"),
    "zenoldmincho": ("ZenOldMincho-Black.ttf", "cjk"),
    # small text / fallback (system)
    "bold":      (None, "latin"),
    "notocjk":   (None, "cjk"),
}
FONT_PATHS = {}
for k, (fn, _kind) in FONT_FILES.items():
    if k == "bold":
        # prototype: Linux NotoSans-Bold -> production: bundled font
        FONT_PATHS[k] = os.path.join(FD, "ArchivoBlack.ttf")
    elif k == "notocjk":
        # prototype: Linux NotoSansCJK-Bold -> production: bundled font
        FONT_PATHS[k] = os.path.join(FD, "MPLUSRounded1c-ExtraBold.ttf")
    else:
        FONT_PATHS[k] = os.path.join(FD, fn)

def has_cjk(s):
    return any(ord(c) > 0x2E7F for c in s)

def load_font(key, size):
    idx = 0 if FONT_PATHS[key].endswith(".ttc") else None
    if idx is not None:
        return ImageFont.truetype(FONT_PATHS[key], size, index=idx)
    return ImageFont.truetype(FONT_PATHS[key], size)

def load_ui_font(text, size):
    """Small UI text (chips / tags / kickers): pick a bundled heavy
    font by the script of the actual text, so Japanese labels do not
    fall back to a Latin-only face (the prototype's single "bold"
    system font covered both on Linux; the bundled set cannot).
    Coverage-checked: a face that lacks a glyph of the text (e.g.
    Archivo Black has no ★) falls through to the next candidate."""
    text = text or ""
    cands = ["mplusround", "zenmaru"] if has_cjk(text) \
        else ["archivo", "mplusround", "zenmaru"]
    for key in cands:
        f = load_font(key, size)
        if _covers(f, text):
            return f
    return load_font(cands[0], size)

# ---- glyph coverage guard -------------------------------------------
# Several bundled display faces have limited coverage (Train One and
# Zen Tokyo Zoo lack many kanji; some Latin faces lack symbols).
# The Linux prototype never hit this because its system fallback
# fonts covered everything. Without a guard, the production
# hash assignment can pick a face that renders a title as .notdef
# boxes (verified 2026-12-09: '暁月～蒼い夢 夢うつつ' in Train One).
def _glyph_bytes(font, ch):
    """Render one char on a scratch canvas and return its pixels.
    (font.getmask's ImagingCore has no tobytes(); drawing is the
    stable way to compare glyphs.)"""
    s = max(8, font.size)
    img = Image.new("L", (s * 2, s * 2), 0)
    d = ImageDraw.Draw(img)
    d.text((s // 2, s // 2), ch, font=font, fill=255)
    return img.tobytes()

def _char_missing(font, ch):
    """True if the face renders ch as its .notdef glyph (compared
    against an unassigned codepoint, which always maps to .notdef)."""
    try:
        return _glyph_bytes(font, ch) == _glyph_bytes(font, "\U0010FFFF")
    except Exception:
        return False

def _covers(font, text):
    return all(not _char_missing(font, c)
               for c in set(text) if not c.isspace())

_CJK_SAFE = ["zenmaru", "mplusround", "shippori", "kaisei"]
_LATIN_SAFE = ["archivo", "anton", "mplusround"]

_pick_cache = {}

def pick_font(pair, size, text):
    """pair = (latin_key, cjk_key). Choose by script of text, then
    verify glyph coverage of the title: if the chosen face cannot
    render every character, fall back to a full-coverage face (the
    pattern's look is kept; only the typeface swaps)."""
    ck = (pair, size, text)
    hit = _pick_cache.get(ck)
    if hit is not None:
        return hit
    key = pair[1] if has_cjk(text) else pair[0]
    font = load_font(key, size)
    # Legibility guard: Train One / Zen Tokyo Zoo are outline-style
    # CJK display faces. Their glyphs exist, but the hairline strokes
    # collapse into empty-looking boxes at thumbnail scale (verified
    # 2026-12-09 on '暁月～蒼い夢 夢うつつ' at 480x270). They only
    # ever occupy the CJK slot of a pair, so swap them for CJK title
    # text; Latin titles keep the designed pairing.
    thin_cjk = has_cjk(text) and key in ("trainone", "zentokyo")
    if thin_cjk or not _covers(font, text):
        safe = _CJK_SAFE if has_cjk(text) else _LATIN_SAFE
        for alt in safe:
            if alt == key:
                continue
            f2 = load_font(alt, size)
            if _covers(f2, text):
                font, key = f2, alt
                break
    result = (font, key)
    _pick_cache[ck] = result
    return result

# ---------------- app palette (v3: the ONLY colors allowed) ----------------
# Extracted 2026-12-09 from:
#   app/macos/Sources/FUEKEY169/JuiceTheme.swift  (shell tokens, light/dark)
#   src/render/playview.c PAL[light/dark]        (play screen, 17 roles each)
#   src/render/playview.c JUDGE_COL(_DARK)       (judge text colors)
#   src/render/playview.c gauge fill             (gradient #F97316 -> #F9D716)
#   src/render/fx.c KIND_PARAM                   (hit-burst colors)
#   src/render/playview.c PMS_COL                (PMS button colors)
#   src/render/playview.c margin-mode stops      (gradient stops)
# (name, hex, source group)
PALETTE_DEFS = [
    # --- neutrals: JuiceTheme + playview ---
    ("#FFFFFF", "bg/note_white (light)"),
    ("#F5F2ED", "juiceInk (dark)"),
    ("#F2F0ED", "note_white (dark)"),
    ("#F2F2F4", "lane_black (light)"),
    ("#FFF1E6", "lane_scratch (light)"),
    ("#FFF2E6", "juiceAccentSoft (light)"),
    ("#F7F7F7", "keycap (light)"),
    ("#F0F0F0", "juiceSurface (light)"),
    ("#ECECEC", "juiceSurfaceAlt (light)"),
    ("#E9E6E1", "ln_wbody (light)"),
    ("#F0EFEE", "gauge_bg (light)"),
    ("#EEEDEC", "timebar (light)"),
    ("#E6E6E6", "juiceHairline (light)"),
    ("#E0E0E0", "line (light)"),
    ("#D2D0CD", "measure (light)"),
    ("#CCCCCC", "juiceHairlineStrong (light)"),
    ("#B0ABA3", "ln_wrail (light)"),
    ("#A8A199", "juiceMuted (dark)"),
    ("#A6A098", "muted (dark)"),
    ("#9E9E9E", "fx EMPTY burst"),
    ("#968F88", "ln_wrail (dark)"),
    ("#807873", "juiceFaint (dark)"),
    ("#7A766F", "muted (light)"),
    ("#757575", "juiceFaint (light)"),
    ("#737373", "juiceMuted (light)"),
    ("#635E58", "ln_bbody (light)"),
    ("#625D56", "ln_wbody (dark)"),
    ("#56524E", "measure (dark)"),
    ("#4D4540", "juiceHairlineStrong (dark)"),
    ("#4A4642", "line (dark)"),
    ("#422D1D", "lane_scratch (dark)"),
    ("#3A2415", "juiceAccentSoft (dark)"),
    ("#2B2826", "note_black (light)"),
    ("#2B2622", "juiceHairline (dark)"),
    ("#2A2826", "gauge_bg (dark)"),
    ("#2E2C2A", "timebar (dark)"),
    ("#282726", "lane_black (dark)"),
    ("#241D19", "juiceSurfaceAlt (dark)"),
    ("#242220", "keycap (dark)"),
    ("#1B1A19", "lane_white (dark)"),
    ("#1A1512", "ink / juiceOnAccent / surface (dark)"),
    ("#141414", "juiceInk (light)"),
    ("#14110E", "juiceOnInk (dark)"),
    ("#100F0E", "bg (dark, playview)"),
    ("#0E0B0A", "juiceBackground (dark)"),
    ("#000000", "pause veil (dark)"),
    # --- oranges / ambers ---
    ("#F97316", "juiceAccent / GREAT"),
    ("#EA580C", "PGREAT (judge/fx)"),
    ("#C2410C", "juiceAccentText (light)"),
    ("#F9D716", "gauge gradient top"),
    ("#FFCE2F", "fx GREAT burst"),
    ("#FFD54A", "PMS yellow"),
    ("#FFBB45", "margin gradient stop"),
    # --- blues ---
    ("#64A8FF", "note_black (dark)"),
    ("#7291C8", "ln_bbody (dark)"),
    ("#5496F6", "PMS blue"),
    # --- fx pastels ---
    ("#85D5E9", "fx PGREAT burst"),
    ("#97C897", "fx GOOD burst"),
    ("#EAACF8", "fx BAD burst"),
    ("#C85046", "fx POOR burst"),
    # --- PMS ---
    ("#5EC460", "PMS green"),
    ("#F0544C", "PMS red"),
    # --- margin gradient stops ---
    ("#FF9FD5", "margin gradient stop"),
    ("#A57AED", "margin gradient stop"),
    # --- danger ---
    ("#C73321", "juiceDanger (light)"),
    ("#EB7359", "juiceDanger (dark)"),
]
# v4: MONOCHROME — only the neutral block of PALETTE_DEFS (the first 46
# entries, #FFFFFF .. #000000) may be used. All chromatic app colors
# (accent orange, judge amber, note blue, fx pastels, PMS, danger) are
# excluded.
PALETTE = []
_seen = set()
for _hexv, _src in PALETTE_DEFS[:46]:
    if _hexv not in _seen:
        _seen.add(_hexv)
        PALETTE.append(_hexv)
assert len(PALETTE) == 46, len(PALETTE)
PALETTE_RGB = np.array([[int(h[i:i + 2], 16) for i in (1, 3, 5)]
                        for h in PALETTE], dtype=np.float32)

def quantize_palette(img):
    """Snap every pixel to the nearest app-palette color (deterministic)."""
    a = np.asarray(img.convert("RGB")).astype(np.float32)
    hgt, wid, _ = a.shape
    flat = a.reshape(-1, 3)
    idx = np.empty(len(flat), dtype=np.int64)
    for i in range(0, len(flat), 20000):
        d = ((flat[i:i + 20000, None, :] - PALETTE_RGB[None, :, :]) ** 2).sum(-1)
        idx[i:i + 20000] = d.argmin(1)
    return Image.fromarray(PALETTE_RGB[idx].reshape(hgt, wid, 3).astype(np.uint8), "RGB")

# ---------------- color schemes (palette colors only) ----------------
# Variation comes from role assignment (bg gradient stops / primary /
# secondary) and light-vs-dark use of the same palette. Genre NEVER picks
# a color in v3; it is shown as tag text only.
def hx(c):
    c = c.lstrip('#'); return tuple(int(c[i:i + 2], 16) for i in (0, 2, 4))

def _S(name, bg0, bg1, pri, sec):
    return {"name": name, "bg0": hx(bg0), "bg1": hx(bg1),
            "pri": hx(pri), "sec": hx(sec)}
# v4: 8 MONOCHROME schemes — neutral palette colors only. Variation is
# bg gradient (dark<->light) + pri/sec gray-tone role assignment.
SCHEMES = [
    _S("MONO DARK",    "#1A1512", "#0E0B0A", "#FFFFFF", "#A8A199"),
    _S("MONO LIGHT",   "#FFFFFF", "#F0F0F0", "#141414", "#737373"),
    _S("GRAPHITE",     "#2B2826", "#1B1A19", "#F5F2ED", "#807873"),
    _S("SILVER PAPER", "#F7F7F7", "#E0E0E0", "#2B2826", "#968F88"),
    _S("BLACKOUT",     "#000000", "#141414", "#E6E6E6", "#56524E"),
    _S("ASH",          "#4A4642", "#2A2826", "#FFFFFF", "#CCCCCC"),
    _S("FOG",          "#E6E6E6", "#CCCCCC", "#1A1512", "#4D4540"),
    _S("CONTRAST",     "#141414", "#000000", "#FFFFFF", "#D2D0CD"),
]
LIGHT_SCHEMES = {1, 3, 6}   # light bg: un-outlined white text would vanish

def lum(c):
    return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]

def fix_combo(pat, sch):
    """Guard pattern/scheme pairs that break under monochrome roles."""
    S = SCHEMES[sch]
    if pat in (5, 11) and lum(S["bg0"]) > 110:
        sch = 0   # NEON GLOW / CLUB MINIMAL draw light type: need dark bg
    elif pat == 9 and lum(S["pri"]) > 100:
        sch = 1   # STAMP FLAT uses pri as the bg fill: need a dark pri
    elif pat == 16 and lum(S["sec"]) < 110:
        sch = 0   # IMPACT FRAME line 2 is sec on a dark panel: keep it light
    elif pat == 13 and lum(S["sec"]) < 100:
        sch = 0   # DOT MATRIX LED color is sec: keep it bright enough
    return sch

def norm_genre(g):
    return re.sub(r"\(.*?\)", "", g or "").strip().upper()

def genre_label(genre):
    g = norm_genre(genre)
    return g.title() if g else ""

def hx(c):
    c = c.lstrip('#'); return tuple(int(c[i:i+2], 16) for i in (0, 2, 4))

def mix(c1, c2, t):
    return tuple(int(a + (b - a) * t) for a, b in zip(c1, c2))

# ---------------- text helpers ----------------
_d = ImageDraw.Draw(Image.new("RGB", (10, 10)))

def wrap_title(title, pair, max_lines=2):
    words = title.split()
    if len(words) <= 1 or has_cjk(title):
        # CJK: split near middle by characters if long
        if has_cjk(title) and len(title) > 7:
            mid = len(title) // 2
            return [title[:mid], title[mid:]]
        return [title]
    best = None
    for i in range(1, len(words)):
        a, b = " ".join(words[:i]), " ".join(words[i:])
        score = abs(len(a) - len(b))
        if best is None or score < best[0]:
            best = (score, [a, b])
    return best[1]

def fit_block(lines, pair, max_w, max_h, stroke=0, tracking=0):
    lo, hi = 8, 420
    while lo < hi:
        mid = (lo + hi + 1) // 2
        f, _ = pick_font(pair, mid, lines[0])
        ws = [_d.textlength(s, font=f) + tracking * max(0, len(s) - 1) + stroke * 2 for s in lines]
        asc, desc = f.getmetrics()
        lh = int((asc + desc) * 0.98)
        if max(ws) <= max_w and lh * len(lines) <= max_h:
            lo = mid
        else:
            hi = mid - 1
    size = lo
    f, key = pick_font(pair, size, lines[0])
    ws = [_d.textlength(s, font=f) + tracking * max(0, len(s) - 1) + stroke * 2 for s in lines]
    asc, desc = f.getmetrics()
    lh = int((asc + desc) * 0.98)
    return size, f, key, lh, lh * len(lines), ws

def draw_tracked(d, xy, s, font, fill, tracking=0, stroke_width=0, stroke_fill=None):
    x, y = xy
    for ch in s:
        d.text((x, y), ch, font=font, fill=fill,
               stroke_width=stroke_width, stroke_fill=stroke_fill)
        x += _d.textlength(ch, font=font) + tracking
    return x

def text_mask(lines, font, lh, total_h, block_w, stroke=0, tracking=0):
    m = Image.new("L", (block_w, total_h + 8), 0)
    d = ImageDraw.Draw(m)
    for i, s in enumerate(lines):
        w = _d.textlength(s, font=font) + tracking * max(0, len(s) - 1)
        x = (block_w - w) / 2
        if tracking:
            draw_tracked(d, (x, i * lh), s, font, 255, tracking, stroke)
        else:
            d.text((x, i * lh), s, font=font, fill=255, stroke_width=stroke)
    return m

def vgrad(size, stops):
    w, h = size
    img = Image.new("RGB", (1, h))
    px = img.load()
    for y in range(h):
        t = y / max(1, h - 1)
        for i in range(len(stops) - 1):
            p0, c0 = stops[i]; p1, c1 = stops[i + 1]
            if p0 <= t <= p1:
                tt = 0 if p1 == p0 else (t - p0) / (p1 - p0)
                px[0, y] = mix(c0, c1, tt); break
        else:
            px[0, y] = stops[-1][1]
    return img.resize((w, h))

def hgrad(size, c0, c1):
    w, h = size
    img = Image.new("RGB", (w, 1))
    px = img.load()
    for x in range(w):
        px[x, 0] = mix(c0, c1, x / max(1, w - 1))
    return img.resize((w, h))

def draw_block(base, lines, pair, cx, cy, fill_img=None, fill_color=None,
               outline=None, outline_w=0, shadow=None, shadow_off=(10, 10),
               shadow_blur=0, max_w=None, max_h=None, tracking=0,
               ghost=None, ghost_off=(-16, 0)):
    """ghost: color -> draw an outline-only echo copy behind, offset."""
    max_w = max_w or int(W * 0.92); max_h = max_h or int(H * 0.62)
    size, font, _key, lh, total_h, ws = fit_block(lines, pair, max_w, max_h, outline_w, tracking)
    bw = int(max(ws)) + 8
    layer = Image.new("RGBA", (bw, total_h + 8), (0, 0, 0, 0))
    x0 = int(cx - bw / 2); y0 = int(cy - total_h / 2)
    if ghost:
        gm = text_mask(lines, font, lh, total_h, bw, outline_w, tracking)
        gl = Image.new("RGBA", (bw, total_h + 8), (0, 0, 0, 0))
        # outline-only: mask minus eroded mask
        er = gm.filter(ImageFilter.MinFilter(9))
        edge = ImageChops.subtract(gm, er)
        gl.paste(Image.new("RGBA", gl.size, ghost + (150,)), (0, 0), edge)
        base.alpha_composite(gl, (x0 + ghost_off[0], y0 + ghost_off[1]))
    if shadow:
        sm = text_mask(lines, font, lh, total_h, bw, 0, tracking)
        sh = Image.new("RGBA", (bw, total_h + 8), shadow + (255,))
        if shadow_blur:
            sm = sm.filter(ImageFilter.GaussianBlur(shadow_blur))
        base.paste(sh, (x0 + shadow_off[0], y0 + shadow_off[1]), sm)
    mask = text_mask(lines, font, lh, total_h, bw, 0, tracking)
    if outline:
        om = text_mask(lines, font, lh, total_h, bw, outline_w, tracking)
        base.paste(Image.new("RGBA", (bw, total_h + 8), outline + (255,)), (x0, y0), om)
    if fill_img is not None:
        fill = fill_img.resize((bw, total_h + 8)).convert("RGBA")
    else:
        fill = Image.new("RGBA", (bw, total_h + 8), fill_color + (255,))
    layer.paste(fill, (0, 0), mask)
    base.alpha_composite(layer, (x0, y0))
    return size, bw, total_h

# ---------------- backgrounds (from v1, extended) ----------------
def base_bg(sch):
    return vgrad((W, H), [(0, sch["bg0"]), (1, sch["bg1"])]).convert("RGBA")

def bg_stripes(img, pri, angle=25, alpha=26, gap=46):
    lay = Image.new("RGBA", (W * 2, H * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(lay)
    for x in range(-H * 2, W * 2, gap):
        d.line([(x, 0), (x + H * 2, H * 2)], fill=pri + (alpha,), width=16)
    lay = lay.rotate(angle, center=(W, H))
    img.alpha_composite(lay.crop((W // 2, H // 2, W // 2 + W, H // 2 + H)))

def bg_dots(img, pri, alpha=34):
    d = ImageDraw.Draw(img)
    step = 34
    for yy in range(step // 2, H, step):
        for xx in range(step // 2, W, step):
            r = 3 + 4 * ((xx // step + yy // step) % 3 == 0)
            d.ellipse([xx - r, yy - r, xx + r, yy + r], fill=pri + (alpha,))

def bg_rays(img, pri, alpha=20, n=24):
    lay = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(lay)
    cx, cy = W // 2, H // 2
    for i in range(n):
        if i % 2: continue
        a0 = 2 * math.pi * i / n; a1 = 2 * math.pi * (i + 1) / n
        d.polygon([(cx, cy), (cx + W * math.cos(a0), cy + W * math.sin(a0)),
                   (cx + W * math.cos(a1), cy + W * math.sin(a1))], fill=pri + (alpha,))
    img.alpha_composite(lay)

def bg_speedlines(img, col, rng, alpha=60):
    d = ImageDraw.Draw(img)
    for _ in range(46):
        y = rng.randrange(H); x = rng.randrange(-100, W)
        ln = rng.randrange(60, 320)
        d.line([(x, y), (x + ln, y)], fill=col + (alpha,), width=rng.choice([2, 3, 4]))

def bg_grid(img, pri, alpha=26):
    d = ImageDraw.Draw(img)
    for x in range(0, W, 44): d.line([(x, 0), (x, H)], fill=pri + (alpha,), width=2)
    for y in range(0, H, 44): d.line([(0, y), (W, y)], fill=pri + (alpha,), width=2)

def bg_circles(img, pri, rng, alpha=30):
    d = ImageDraw.Draw(img)
    for _ in range(7):
        r = rng.randrange(40, 190); x = rng.randrange(W); y = rng.randrange(H)
        d.ellipse([x - r, y - r, x + r, y + r], outline=pri + (alpha,), width=5)

def bg_grain(img, amount=18, seed=7):
    # numpy noise with explicit seed (PIL effect_noise is not deterministic)
    gen = np.random.default_rng(seed)
    n = gen.normal(128, 42, (H, W)).clip(0, 255).astype(np.uint8)
    nimg = Image.fromarray(n, "L")
    black = Image.new("RGBA", (W, H), (0, 0, 0, 255))
    img.paste(black, (0, 0), nimg.point(lambda v: int(v * amount / 255)))

def bg_vignette(img):
    m = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(m)
    d.ellipse([-W // 3, -H // 3, W + W // 3, H + H // 3], fill=255)
    m = m.filter(ImageFilter.GaussianBlur(120))
    black = Image.new("RGBA", (W, H), (0, 0, 0, 190))
    img.paste(black, (0, 0), m.point(lambda v: 255 - v))

def bg_checker(img, pri, alpha=16, cell=54):
    d = ImageDraw.Draw(img)
    for yy in range(0, H, cell):
        for xx in range(0, W, cell):
            if (xx // cell + yy // cell) % 2 == 0:
                d.rectangle([xx, yy, xx + cell, yy + cell], fill=pri + (alpha,))

# ---------------- deco elements ----------------
def genre_chip(img, label, pri, pos="tl", dark_text=True):
    if not label: return
    f = load_ui_font(label, 30)
    d = ImageDraw.Draw(img)
    tw = d.textlength(label.upper(), font=f)
    pad_x, pad_y = 20, 8
    cw, ch = int(tw + pad_x * 2), 30 + pad_y * 2 + 8
    if pos == "tl": x, y = 28, 26
    elif pos == "bc": x, y = (W - cw) // 2, H - ch - 24
    else: x, y = W - cw - 28, 26
    d.rounded_rectangle([x, y, x + cw, y + ch], radius=ch // 2, fill=pri + (255,))
    # v4: chip text auto-picked by fill luminance (mono pri can be near
    # white OR near black depending on the scheme)
    txt = (26, 21, 18, 255) if lum(pri) > 140 else (255, 255, 255, 255)
    d.text((x + pad_x, y + pad_y), label.upper(), font=f, fill=txt)

def artist_tag(img, artist, pos="br", color=(255, 255, 255, 170)):
    if not artist: return
    f = load_ui_font(artist, 26)
    d = ImageDraw.Draw(img)
    tw = d.textlength(artist, font=f)
    x = W - tw - 30 if pos == "br" else 30
    d.text((x, H - 52), artist, font=f, fill=color)

def kicker(img, text, cx, y, color, size=26, tracking=10):
    """Small tracked-out caps line (artist / 'FUEKEY169 ORIGINAL THUMBNAIL')."""
    if not text: return
    f = load_ui_font(text, size)
    d = ImageDraw.Draw(img)
    s = text.upper()
    tw = _d.textlength(s, font=f) + tracking * max(0, len(s) - 1)
    draw_tracked(d, (cx - tw / 2, y), s, f, color + (230,), tracking)

def seal(img, x, y, r=44, char="音", color=(96, 92, 88)):
    """Hanko-style seal badge (v4: neutral gray instead of hanko red)."""
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([x - r, y - r, x + r, y + r], radius=12, fill=color + (235,))
    f = load_font("zenmaru", int(r * 1.15))
    tw = d.textlength(char, font=f)
    asc, desc = f.getmetrics()
    ch_fill = (26, 21, 18, 255) if lum(color) > 140 else (255, 250, 245, 255)
    d.text((x - tw / 2, y - (asc + desc) / 2 + 4), char, font=f, fill=ch_fill)

def barcode(img, seed, x, y, color=(235, 235, 235), h=44, scale=1):
    """Pseudo barcode derived from the song hash + micro caption."""
    rng = random.Random(seed ^ 0xBACC0DE)
    d = ImageDraw.Draw(img)
    xx = x
    while xx < x + 150 * scale:
        wdt = rng.choice([2, 2, 3, 4, 6]) * scale
        if rng.random() < 0.62:
            d.rectangle([xx, y, xx + wdt, y + h], fill=color + (200,))
        xx += wdt + rng.choice([2, 3]) * scale
    f = load_font("archivo", 17)
    d.text((x, y + h + 4), "FUEKEY169-ORIGINAL", font=f, fill=color + (150,))

def frame_rules(img, color, inset=18, double=True):
    d = ImageDraw.Draw(img)
    d.rectangle([inset, inset, W - inset, H - inset], outline=color + (200,), width=3)
    if double:
        i2 = inset + 10
        d.rectangle([i2, i2, W - i2, H - i2], outline=color + (90,), width=2)

def corner_marks(img, color, inset=22, ln=42):
    d = ImageDraw.Draw(img)
    for (x, y, sx, sy) in ((inset, inset, 1, 1), (W - inset, inset, -1, 1),
                           (inset, H - inset, 1, -1), (W - inset, H - inset, -1, -1)):
        d.line([(x, y), (x + sx * ln, y)], fill=color + (220,), width=5)
        d.line([(x, y), (x, y + sy * ln)], fill=color + (220,), width=5)

def sparkle(d, cx, cy, r, color, alpha=230):
    """4-point star accent (SAMUNE entertainment thumbnails use these heavily)."""
    k = r * 0.18
    pts = [(cx, cy - r), (cx + k, cy - k), (cx + r, cy), (cx + k, cy + k),
           (cx, cy + r), (cx - k, cy + k), (cx - r, cy), (cx - k, cy - k)]
    d.polygon(pts, fill=color + (alpha,))

def pill_outline(img, cx, y, text, color, size=25):
    """Outline-only pill tag (seen in SAMUNE music thumbnails). Returns width."""
    f = load_ui_font(text, size)
    d = ImageDraw.Draw(img)
    s = text.upper()
    tw = d.textlength(s, font=f)
    wdt, hgt = int(tw + 44), size + 22
    d.rounded_rectangle([cx - wdt / 2, y, cx + wdt / 2, y + hgt], radius=hgt // 2,
                        outline=color + (255,), width=3)
    d.text((cx - tw / 2, y + 8), s, font=f, fill=color + (255,))
    return wdt

def shear_layer(img, k=-0.22):
    """Horizontal shear (italicize) around vertical center."""
    return img.transform(img.size, Image.AFFINE, (1, k, -k * img.size[1] / 2, 0, 1, 0),
                         resample=Image.BICUBIC)

# ---------------- patterns v2 ----------------
# Each pattern: font pool of (latin_key, cjk_key) pairs.
PATTERN_DEFS = [
    ("BLOCK BUSTER II", [("anton", "zenmaru"), ("archivo", "mplusround")]),
    ("SUNSET GRADIENT", [("archivo", "zenmaru"), ("righteous", "kaisei")]),
    ("DOUBLE OUTLINE",  [("rubikmono", "dotgothic"), ("anton", "zenmaru")]),
    ("ITALIC SPEED",    [("bebas", "zenmaru"), ("anton", "kaisei")]),
    ("CHROME SERIF",    [("alfa", "shippori"), ("alfa", "zenoldmincho")]),
    ("NEON GLOW",       [("michroma", "kaisei"), ("wallpoet", "trainone")]),
    ("POP SPLIT",       [("bungee", "mplusround"), ("bangers", "zenmaru")]),
    ("STACK BAR",       [("bebas", "dotgothic"), ("anton", "zenmaru")]),
    ("TILT PLAY",       [("righteous", "kaisei"), ("bangers", "zenmaru")]),
    ("STAMP FLAT",      [("anton", "zenmaru"), ("archivo", "mplusround")]),
    ("DUO WORDS",       [("archivo", "kaisei"), ("anton", "zenmaru")]),
    ("CLUB MINIMAL",    [("michroma", "trainone"), ("wallpoet", "kaisei")]),
    ("RETRO SIGN",      [("monoton", "trainone"), ("monoton", "zentokyo")]),
    ("DOT MATRIX",      [("zendots", "dotgothic"), ("wallpoet", "dotgothic")]),
    ("BLACKLETTER SILVER", [("pirata", "zenoldmincho"), ("pirata", "shippori")]),
    ("VERTICAL POSTER", [("wallpoet", "kaisei"), ("bebas", "shippori")]),
    ("IMPACT FRAME",    [("anton", "zenmaru"), ("archivo", "mplusround")]),
    ("EDITORIAL MIX",   [("alfa", "shippori"), ("righteous", "kaisei")]),
]
PATTERN_NAMES = [d[0] for d in PATTERN_DEFS]

def render_logo(title, genre, artist, pat, pair, sch):
    pri, sec = sch["pri"], sch["sec"]
    glabel = genre_label(genre)
    seed = int(hashlib.sha256((title + "|" + artist).encode()).hexdigest()[:8], 16)
    rng = random.Random(seed)
    img = base_bg(sch)
    lines = wrap_title(title, pair)
    cx, cy = W // 2, H // 2

    if pat == 0:  # BLOCK BUSTER II: 3-step hard shadow stack
        bg_stripes(img, pri, alpha=22)
        for off, col in ((26, mix(pri, (0, 0, 0), 0.45)), (16, pri), (8, (26, 21, 18))):
            lay = Image.new("RGBA", (W, H), (0, 0, 0, 0))
            draw_block(lay, lines, pair, cx, cy, fill_color=col,
                       max_w=int(W * 0.9), max_h=int(H * 0.6))
            img.alpha_composite(lay, (off, off))
        draw_block(img, lines, pair, cx, cy, fill_color=(255, 255, 255),
                   outline=(26, 21, 18), outline_w=14, max_w=int(W * 0.9), max_h=int(H * 0.6))
        genre_chip(img, glabel, pri, "tl")
        barcode(img, seed, 30, H - 108)
        artist_tag(img, artist)
    elif pat == 1:  # SUNSET GRADIENT + double frame
        bg_rays(img, pri, alpha=18)
        g = vgrad((W, H), [(0, sec), (0.55, pri), (1, mix(pri, sec, 0.35))])
        draw_block(img, lines, pair, cx, cy - 8, fill_img=g,
                   outline=(58, 36, 21), outline_w=6, shadow=(0, 0, 0),
                   shadow_off=(8, 10), shadow_blur=6)
        frame_rules(img, mix(pri, (255, 255, 255), 0.35))
        genre_chip(img, glabel, sec, "tr")
        kicker(img, artist, cx, H - 78, mix(sec, (255, 255, 255), 0.2))
    elif pat == 2:  # DOUBLE OUTLINE (two stacked passes)
        bg_dots(img, pri, alpha=30)
        draw_block(img, lines, pair, cx, cy, fill_color=(26, 21, 18),
                   outline=(255, 255, 255), outline_w=22,
                   shadow=(0, 0, 0), shadow_off=(0, 12), shadow_blur=8)
        draw_block(img, lines, pair, cx, cy, fill_color=pri,
                   outline=(26, 21, 18), outline_w=9)
        genre_chip(img, glabel, pri, "bc")
    elif pat == 3:  # ITALIC SPEED: shear the whole logo layer
        bg_speedlines(img, (255, 255, 255), rng, alpha=42)
        lay = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        g = hgrad((W, H), (255, 255, 255), pri)
        draw_block(lay, lines, pair, cx, cy, fill_img=g,
                   outline=(16, 15, 14), outline_w=10, shadow=pri, shadow_off=(-12, 8))
        img.alpha_composite(shear_layer(lay, -0.18))
        genre_chip(img, glabel, pri, "tl")
        kicker(img, "high speed edition", cx, 44, (255, 255, 255), size=22, tracking=14)
    elif pat == 4:  # CHROME SERIF
        g = vgrad((W, H), [(0, (247, 247, 247)), (0.42, (176, 171, 163)),
                           (0.52, (240, 239, 238)), (1, (99, 94, 88))])
        draw_block(img, lines, pair, cx, cy - 6, fill_img=g,
                   outline=(16, 15, 14), outline_w=8, shadow=(0, 0, 0),
                   shadow_off=(6, 12), shadow_blur=10)
        bg_vignette(img)
        frame_rules(img, mix(pri, (255, 255, 255), 0.5))
        kicker(img, glabel, cx, H - 84, mix(pri, (255, 255, 255), 0.45), size=28, tracking=16)
    elif pat == 5:  # NEON GLOW
        bg_grid(img, pri, alpha=24)
        size, font, _k, lh, total_h, ws = fit_block(lines, pair, int(W * 0.92), int(H * 0.62), 0)
        bw = int(max(ws)) + 8
        m = text_mask(lines, font, lh, total_h, bw, 0)
        for r, a in ((26, 120), (14, 170)):
            gm = m.filter(ImageFilter.GaussianBlur(r))
            tmp = Image.new("RGBA", (bw, total_h + 8), pri + (a,))
            img.paste(tmp, (int(cx - bw / 2), int(cy - total_h / 2)), gm)
        draw_block(img, lines, pair, cx, cy, fill_color=mix(pri, (255, 255, 255), 0.3),
                   outline=mix(pri, (0, 0, 0), 0.55), outline_w=4)
        genre_chip(img, glabel, pri, "tr")
    elif pat == 6:  # POP SPLIT + checker
        bg_checker(img, pri, alpha=14)
        two = Image.new("RGB", (W, H))
        # v4: a near-black pri would merge with the dark outline; lift
        # it to a mid gray so the second tone stays readable in mono
        tone2 = pri if lum(pri) > 70 else mix(pri, (255, 255, 255), 0.45)
        two.paste((255, 255, 255), (0, 0, W, H // 2)); two.paste(tone2, (0, H // 2, W, H))
        draw_block(img, lines, pair, cx, cy, fill_img=two,
                   outline=(26, 21, 18), outline_w=14, shadow=(0, 0, 0), shadow_off=(10, 10))
        genre_chip(img, glabel, (255, 255, 255), "tl"); artist_tag(img, artist)
    elif pat == 7:  # STACK BAR + vertical genre strip
        size, font, _k, lh, total_h, ws = fit_block(lines, pair, int(W * 0.84), int(H * 0.66), 0)
        bw = int(max(ws)) + 56
        d = ImageDraw.Draw(img)
        d.rectangle([cx - bw // 2, cy - total_h // 2 - 20, cx + bw // 2, cy + total_h // 2 + 20], fill=pri + (255,))
        d.rectangle([cx - bw // 2, cy - total_h // 2 - 34, cx + bw // 2, cy - total_h // 2 - 26], fill=sec + (255,))
        # v4: bar is pri, which can be near-white in mono -> ink text then
        bar_txt = (26, 21, 18) if lum(pri) > 140 else (255, 255, 255)
        draw_block(img, lines, pair, cx, cy, fill_color=bar_txt,
                   max_w=int(W * 0.84), max_h=int(H * 0.66))
        if glabel:  # vertical text on right edge
            vf = load_ui_font(glabel, 24)
            strip = Image.new("RGBA", (400, 40), (0, 0, 0, 0))
            sd = ImageDraw.Draw(strip)
            sd.text((6, 6), glabel.upper(), font=vf, fill=mix(pri, (255, 255, 255), 0.3) + (220,))
            strip = strip.rotate(-90, expand=True)
            img.alpha_composite(strip, (W - 74, (H - strip.size[1]) // 2))
        genre_chip(img, glabel, (26, 21, 18), "bc", dark_text=False)
    elif pat == 8:  # TILT PLAY: rotated long-shadow echoes
        bg_stripes(img, pri, angle=90, alpha=14, gap=70)
        lay = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        for i in range(5, 0, -1):
            draw_block(lay, lines, pair, cx + i * 6, cy + i * 4,
                       fill_color=mix(pri, (0, 0, 0), 0.2 + i * 0.11),
                       max_w=int(W * 0.9), max_h=int(H * 0.6))
        lay2 = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        # v4: white fill + white pri outline would merge; use ink then
        ol8 = pri if lum(pri) < 140 else (26, 21, 18)
        draw_block(lay2, lines, pair, cx, cy, fill_color=(255, 255, 255),
                   outline=ol8, outline_w=8, max_w=int(W * 0.9), max_h=int(H * 0.6))
        lay.alpha_composite(lay2)
        lay = lay.rotate(4, center=(cx, cy), resample=Image.BICUBIC)
        img.alpha_composite(lay)
        genre_chip(img, glabel, pri, "tl")
        sd = ImageDraw.Draw(img)
        sparkle(sd, W - 96, 84, 30, sec)
        sparkle(sd, 110, H - 80, 20, (255, 255, 255), alpha=200)
    elif pat == 9:  # STAMP FLAT + seal + barcode
        img = vgrad((W, H), [(0, mix(pri, (255, 255, 255), 0.08)),
                             (1, mix(pri, (0, 0, 0), 0.18))]).convert("RGBA")
        draw_block(img, lines, pair, cx, cy + 16, fill_color=(255, 255, 255),
                   outline=(26, 21, 18), outline_w=12)
        bg_grain(img, 14, seed=seed)
        if glabel:
            f = load_ui_font(glabel, 30)
            d = ImageDraw.Draw(img)
            tw = d.textlength(glabel.upper(), font=f)
            d.rectangle([28, 26, 28 + tw + 36, 26 + 56], fill=(16, 15, 14, 255))
            d.text((46, 34), glabel.upper(), font=f, fill=(255, 255, 255, 255))
        seal(img, W - 92, 92)
        barcode(img, seed, 30, H - 108, color=(26, 21, 18))
        artist_tag(img, artist)
    elif pat == 10:  # DUO WORDS
        bg_circles(img, pri, rng, alpha=26)
        words = title.split()
        if len(words) >= 2 and not has_cjk(title):
            size, font, _k, lh, total_h, ws = fit_block([title], pair, int(W * 0.94), int(H * 0.5), 10)
            d = ImageDraw.Draw(img)
            total_w = d.textlength(title, font=font)
            x = cx - total_w / 2; y = cy - lh / 2
            space_w = d.textlength(" ", font=font)
            for i, wd in enumerate(words):
                col = pri if i % 2 == 0 else (255, 255, 255)
                d.text((x, y), wd, font=font, fill=col + (255,),
                       stroke_width=9, stroke_fill=(26, 21, 18, 255))
                x += d.textlength(wd, font=font) + space_w
            kicker(img, artist, cx, cy + lh // 2 + 26, (255, 255, 255), size=24, tracking=8)
        else:
            draw_block(img, lines, pair, cx, cy, fill_color=pri,
                       outline=(26, 21, 18), outline_w=10, shadow=(255, 255, 255), shadow_off=(6, 6))
        genre_chip(img, glabel, pri, "bc")
    elif pat == 11:  # CLUB MINIMAL: tracked type + rings
        d = ImageDraw.Draw(img)
        r = 185
        d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=pri + (255,), width=10)
        d.ellipse([cx - r + 28, cy - r + 28, cx + r - 28, cy + r - 28], outline=pri + (90,), width=4)
        draw_block(img, lines, pair, cx, cy - 16, fill_color=(255, 255, 255),
                   max_w=int(W * 0.8), max_h=int(H * 0.44), tracking=6)
        if glabel:
            kicker(img, glabel, cx, cy + 104, mix(pri, (255, 255, 255), 0.25), size=27, tracking=18)
    elif pat == 12:  # RETRO SIGN: framed neon-sign board
        img = base_bg(sch)
        frame_rules(img, pri)
        glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        draw_block(glow, lines, pair, cx, cy - 10, fill_color=pri,
                   max_w=int(W * 0.86), max_h=int(H * 0.55))
        img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(10)))
        draw_block(img, lines, pair, cx, cy - 10, fill_color=mix(pri, (255, 255, 255), 0.55),
                   max_w=int(W * 0.86), max_h=int(H * 0.55))
        d = ImageDraw.Draw(img)
        d.rectangle([cx - 150, cy + 118, cx + 150, cy + 126], fill=pri + (255,))
        kicker(img, (glabel + "  ★  MUSIC SELECT") if glabel else "MUSIC SELECT",
               cx, cy + 140, mix(pri, (255, 255, 255), 0.4), size=24, tracking=10)
    elif pat == 13:  # DOT MATRIX: LED board (v4: gray LED, no green)
        img = Image.new("RGBA", (W, H), (16, 15, 14, 255))
        bg_grid(img, (110, 110, 110), alpha=14)
        led = sec
        draw_block(img, lines, pair, cx, cy - 8, fill_color=led,
                   shadow=mix(led, (0, 0, 0), 0.4), shadow_off=(5, 5),
                   max_w=int(W * 0.9), max_h=int(H * 0.58))
        kicker(img, "BMS FILE  //  " + (glabel.upper() if glabel else "NO GENRE"),
               cx, 40, (204, 204, 204), size=23, tracking=8)
        artist_tag(img, artist, color=(190, 190, 190, 190))
    elif pat == 14:  # BLACKLETTER SILVER (v4: silver gradient, no gold)
        img = vgrad((W, H), [(0, (26, 21, 18)), (1, (16, 15, 14))]).convert("RGBA")
        silver = vgrad((W, H), [(0, (247, 247, 247)), (0.5, (204, 204, 204)),
                                (0.78, (240, 239, 238)), (1, (99, 94, 88))])
        draw_block(img, lines, pair, cx, cy - 6, fill_img=silver,
                   outline=(26, 21, 18), outline_w=6, shadow=(0, 0, 0),
                   shadow_off=(6, 10), shadow_blur=8)
        d = ImageDraw.Draw(img)
        for yy in (cy - 128, cy + 118):
            d.line([(cx - 300, yy), (cx - 26, yy)], fill=(204, 204, 204, 220), width=3)
            d.line([(cx + 26, yy), (cx + 300, yy)], fill=(204, 204, 204, 220), width=3)
            d.polygon([(cx, yy - 11), (cx + 13, yy), (cx, yy + 11), (cx - 13, yy)],
                      fill=(204, 204, 204, 255))
        bg_vignette(img)
        kicker(img, glabel, cx, H - 76, (220, 220, 220), size=25, tracking=14)
    elif pat == 15:  # VERTICAL POSTER (tategaki for CJK)
        frame_rules(img, mix(pri, (255, 255, 255), 0.4))
        if has_cjk(title):
            chars = [c for c in title if c not in "～〜・ "]
            cols = [chars[i:i + 6] for i in range(0, len(chars), 6)][:3]
            size = min(120, int((H * 0.78) // 6))
            f, _k = pick_font(pair, size, title)
            col_w = size * 1.18
            total_w = col_w * len(cols)
            x = cx + total_w / 2 - col_w / 2
            d = ImageDraw.Draw(img)
            for col in cols:
                y = cy - (len(col) * size * 1.06) / 2
                for ch in col:
                    d.text((x - size / 2 + 6, y), ch, font=f, fill=(255, 255, 255, 255),
                           stroke_width=5, stroke_fill=pri + (255,))
                    y += size * 1.06
                x -= col_w
            seal(img, 92, H - 92, r=40)
            if glabel:
                kicker(img, glabel, cx, 44, mix(pri, (255, 255, 255), 0.4), size=24, tracking=14)
        else:
            draw_block(img, lines, pair, cx, cy, fill_color=(255, 255, 255),
                       outline=pri, outline_w=8, max_w=int(W * 0.78), max_h=int(H * 0.6))
            seal(img, W - 92, H - 92, r=40)
            if glabel:
                kicker(img, glabel, cx, 44, mix(pri, (255, 255, 255), 0.4), size=24, tracking=14)
            artist_tag(img, artist)
    elif pat == 16:  # IMPACT FRAME (SAMUNE: flat color frame + huge white type + tag)
        img = Image.new("RGBA", (W, H), pri + (255,))
        d = ImageDraw.Draw(img)
        d.rectangle([26, 26, W - 26, H - 26], fill=(16, 15, 14, 255))
        d.rectangle([26, 26, W - 26, H - 26], outline=(255, 255, 255, 70), width=2)
        if glabel:  # tag label, top-left overlapping the frame
            # v4: no red tag — neutral tag chosen against the pri frame
            f = load_ui_font(glabel, 27)
            tw = d.textlength(glabel.upper(), font=f)
            if lum(pri) < 140:
                tag_fill, tag_text = (255, 255, 255, 255), (26, 21, 18, 255)
            else:
                tag_fill, tag_text = (26, 21, 18, 255), (255, 255, 255, 255)
            d.rectangle([44, 8, 44 + tw + 34, 58], fill=tag_fill)
            d.text((61, 17), glabel.upper(), font=f, fill=tag_text)
        # title: line1 white / line2 accent (SAMUNE one-point accent coloring)
        ow = 13
        size, font, _k, lh, total_h, ws = fit_block(lines, pair, int(W * 0.9), int(H * 0.64), ow)
        y = cy - total_h / 2
        for i, s in enumerate(lines):
            col = (255, 255, 255) if i == 0 else sec
            d.text((cx, y + i * lh), s, font=font, fill=col + (255,), anchor="ma",
                   stroke_width=ow, stroke_fill=(16, 15, 14, 255))
        d.rectangle([cx - 120, cy + total_h / 2 + 16, cx + 120, cy + total_h / 2 + 24], fill=sec + (255,))
        if artist:  # vertical artist credit on the right edge
            vf = load_ui_font(artist, 23)
            strip = Image.new("RGBA", (500, 36), (0, 0, 0, 0))
            sd = ImageDraw.Draw(strip)
            sd.text((4, 4), artist, font=vf, fill=(255, 255, 255, 190))
            strip = strip.crop((0, 0, int(sd.textlength(artist, font=vf)) + 10, 36))
            strip = strip.rotate(-90, expand=True)
            img.alpha_composite(strip, (W - 66, (H - strip.size[1]) // 2))
        sparkle(ImageDraw.Draw(img), 84, H - 84, 26, sec)
    elif pat == 17:  # EDITORIAL MIX (SAMUNE playlist/jazz: serif + tracked caps + pill tags)
        paper = (255, 241, 230)
        img = Image.new("RGBA", (W, H), paper + (255,))
        ink = (26, 21, 18)
        d = ImageDraw.Draw(img)
        d.line([(70, 66), (W - 70, 66)], fill=ink + (255,), width=3)
        d.line([(70, H - 66), (W - 70, H - 66)], fill=ink + (255,), width=3)
        kicker(img, (glabel or "music") + " — fuekey169", cx, 82, ink, size=22, tracking=8)
        draw_block(img, lines, pair, cx, cy - 14, fill_color=ink,
                   max_w=int(W * 0.9), max_h=int(H * 0.44))
        # outline pill tags row: genre + BMS
        w1 = pill_outline(img, cx - 105, H - 158, glabel or "no genre", ink)
        pill_outline(img, cx - 105 + w1 // 2 + 92, H - 158, "BMS", ink)
        if artist:
            kicker(img, artist, cx, H - 104, mix(ink, paper, 0.25), size=21, tracking=6)
    return img

# ---------------- finish effects (post layer, at 480x270) ----------------
def _np(img):
    return np.asarray(img.convert("RGB")).astype(np.float32)

def _pil(arr):
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGB")

def _noise(rng, shape, sigma):
    gen = np.random.default_rng(rng.randrange(1 << 30))
    return gen.normal(0, sigma, shape).astype(np.float32)

def fx_none(img, rng):
    return img.convert("RGB")

def fx_crt(img, rng):
    """v4 CRT: v3 geometry/strength, but fringe and grille are
    luminance-only so the effect itself introduces no hue."""
    a = _np(img)
    h, w, _ = a.shape
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    cx, cy = w / 2, h / 2
    nx, ny = (xx - cx) / cx, (yy - cy) / cy
    r2 = nx * nx + ny * ny
    f = 1.0 + 0.10 * r2                      # barrel curvature (crt-geom style)
    sx = np.clip((cx + (xx - cx) * f).astype(int), 0, w - 1)
    sy = np.clip((cy + (yy - cy) * f).astype(int), 0, h - 1)
    out = a[sy, sx]
    # luminance fringe (replaces R/B channel rolls): horizontal
    # luminance difference, added equally to all channels -> bright /
    # dark edge fringes with zero hue.
    lum_arr = 0.299 * out[:, :, 0] + 0.587 * out[:, :, 1] + 0.114 * out[:, :, 2]
    fringe = (np.roll(lum_arr, 2, axis=1) - np.roll(lum_arr, -2, axis=1)) * 0.45
    out = out + fringe[:, :, None]
    rows = np.array([1.0, 0.84, 0.70], np.float32)    # scanlines
    out *= rows[np.arange(h) % 3][:, None, None]
    # monochrome grille (replaces per-channel column tint): per-column
    # brightness modulation, identical on all channels.
    cols = np.ones(w, np.float32) * 0.97
    cols[np.arange(w) % 3 == 0] = 1.08
    out *= cols[None, :, None]
    vig = 1.0 - 0.38 * np.clip(r2 / 2.2, 0, 1)
    out *= vig[:, :, None]
    return _pil(out)


# ---------------- top-level render ----------------
def song_hash(title, artist):
    return hashlib.sha256((title + "|" + artist).encode()).digest()

def assign(title, artist):
    """v4: pattern / font / scheme from the hash; effect is always CRT."""
    h = song_hash(title, artist)
    pat = h[0] % len(PATTERN_DEFS)
    pool = PATTERN_DEFS[pat][1]
    pair = pool[h[1] % len(pool)]
    sch = fix_combo(pat, h[3] % len(SCHEMES))
    return pat, pair, sch

def render_full(title, genre, artist, pat=None, pair=None, sch=None):
    d_pat, d_pair, d_sch = assign(title, artist)
    if pat is None: pat = d_pat
    if pair is None: pair = d_pair
    if sch is None: sch = d_sch
    scheme = SCHEMES[sch]
    img = render_logo(title, genre, artist, pat, pair, scheme)
    img = img.resize((OW, OH), Image.LANCZOS)
    img = quantize_palette(img)            # base logo: neutral palette only
    rng = random.Random(song_hash(title, artist)[:4])
    out = fx_crt(img, rng)                 # v4: CRT for every song
    return quantize_palette(out)           # CRT output: neutral palette only


# ---------------- animation (v5 + strengthened "video jump") ----------------
# The static logo above becomes the base frame; a CRT noise layer is
# animated over it as a ~15fps GIF:
#   * animated film grain (per-frame gaussian noise, per-song sigma)
#   * brightness flicker (sine gain, per-song cycles / phase / amp)
#   * a soft rolling bar (dark band travelling vertically)
#   * scanlines with a slowly drifting phase
#   * occasional line jitter (rare frames, a few row bands shift 1-2px)
#   * VIDEO JUMP events (added for production, per user request
#     2026-12-09 "もう少し映像飛び"): a few times per loop the picture
#     visibly jumps like a VHS tracking error —
#       - "vjump": the whole frame rolls vertically by 4..18px for
#         1-2 frames (np.roll: the wrapped edge is part of the effect)
#       - "tear": one horizontal band (10..36px tall) shears sideways
#         by 12..47px for 1 frame
#       - "ghost": the frame is blended with a copy of itself shifted
#         vertically by 6..13px (double image) for 1 frame
#     Events are pre-scheduled per song (2..4 per 45-frame loop, min
#     gap 4 frames, never on frame 0), strong enough to read as a
#     tracking glitch but brief enough that the title stays legible.
# All animation parameters derive deterministically from
# sha256(title + "|" + artist): v4 assignment uses digest bytes
# 0/1/3, v5 noise uses bytes 8..23, jump events use bytes 24..31 —
# the three assignments are independent. Periodic components complete
# an integer number of cycles per loop, so the GIF loops seamlessly.

FPS = 15
NFRAMES = 45                   # ~3.0 s loop
# GIF delays are stored in 10ms units, so an exact 66.67ms is
# impossible; alternate 70/60ms per frame -> avg 65.1ms (~15.4fps),
# 2.93s per loop. (A flat 67ms would be truncated by PIL to 60ms.)
FRAME_MS = [70 if t % 2 == 0 else 60 for t in range(NFRAMES)]

def _static_crt(img):
    """v4 fx_crt minus the scanlines (those are animated): barrel
    curvature + luminance fringe + monochrome grille + vignette,
    with v4's exact parameters."""
    a = _np(img)
    h, w, _ = a.shape
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    cx, cy = w / 2, h / 2
    nx, ny = (xx - cx) / cx, (yy - cy) / cy
    r2 = nx * nx + ny * ny
    f = 1.0 + 0.10 * r2
    sx = np.clip((cx + (xx - cx) * f).astype(int), 0, w - 1)
    sy = np.clip((cy + (yy - cy) * f).astype(int), 0, h - 1)
    out = a[sy, sx]
    lum_arr = 0.299 * out[:, :, 0] + 0.587 * out[:, :, 1] + 0.114 * out[:, :, 2]
    fringe = (np.roll(lum_arr, 2, axis=1) - np.roll(lum_arr, -2, axis=1)) * 0.45
    out = out + fringe[:, :, None]
    cols = np.ones(w, np.float32) * 0.97
    cols[np.arange(w) % 3 == 0] = 1.08
    out *= cols[None, :, None]
    vig = 1.0 - 0.38 * np.clip(r2 / 2.2, 0, 1)
    out *= vig[:, :, None]
    return _pil(out)

def render_base(title, genre, artist, pat, pair, sch):
    """Static base frame for the GIF: v4 logo -> palette snap ->
    static CRT (no scanlines) -> snap. Returns a float32 array."""
    scheme = SCHEMES[sch]
    img = render_logo(title, genre, artist, pat, pair, scheme)
    img = img.resize((OW, OH), Image.LANCZOS)
    img = quantize_palette(img)
    img = _static_crt(img)
    img = quantize_palette(img)      # same double-snap as v4
    return _np(img)

def anim_params(title, artist):
    """Deterministic animation assignment (digest bytes 8..31)."""
    h = song_hash(title, artist)
    p = {
        "seed": int.from_bytes(h[8:12], "little"),
        "flicker_cycles": 2 + h[12] % 4,                    # 2..5 / loop
        "flicker_phase": h[13] / 255.0 * 2 * math.pi,
        "flicker_amp": 0.022 + (h[14] % 10) * 0.002,        # 0.022..0.040
        "roll_trav": 1 + h[15] % 2,                         # 1..2 traversals
        "roll_phase": h[16] / 255.0,                        # start position
        "roll_depth": 0.09 + (h[17] % 8) * 0.01,            # 0.09..0.16
        "roll_width": 26.0 + h[18] % 20,                    # 26..45 px sigma
        "scan_drift": 3 * (1 + h[19] % 2),                  # 3 or 6 px / loop
        "grain_sigma": 4.5 + (h[20] % 6) * 0.5,             # 4.5..7.0
        "jitter_seed": int.from_bytes(h[21:24], "little"),
        "jitter_prob": 0.06 + (h[23] % 6) * 0.02,           # 0.06..0.16
        # video jump events (bytes 24..31)
        "jump_seed": int.from_bytes(h[24:28], "little"),
        "jump_prob": 0.05 + (h[28] % 4) * 0.015,            # 0.05..0.095
        "jump_max": 2 + h[29] % 3,                          # 2..4 events
        "jump_mag": 0.7 + (h[30] % 5) * 0.15,               # 0.7..1.3 scale
        "jump_ghost": h[31] % 2 == 0,                       # ghost allowed
    }
    return p

def jitter_schedule(p, nframes=NFRAMES, height=OH):
    """Per-song line jitter: {frame: [(y0, height, dx), ...]}."""
    rng = np.random.default_rng(p["jitter_seed"])
    sched = {}
    for t in range(nframes):
        if rng.random() < p["jitter_prob"]:
            bands = []
            for _ in range(1 + int(rng.integers(0, 3))):
                y0 = int(rng.integers(0, height - 6))
                bh = int(rng.integers(2, 7))
                dx = int(rng.choice([-2, -1, 1, 2]))
                bands.append((y0, bh, dx))
            sched[t] = bands
    return sched

def jump_schedule(p, nframes=NFRAMES, height=OH):
    """Per-song video-jump events: {frame: [event, ...]} where event is
    ("vjump", dy) / ("tear", y0, bh, dx) / ("ghost", dy, alpha).
    An event lasts 1-2 consecutive frames; events are separated by at
    least 4 clean frames and never start on frame 0, so the loop point
    itself stays calm and the title remains readable overall."""
    rng = np.random.default_rng(p["jump_seed"])
    sched = {}
    t = 1
    events = 0
    while t < nframes and events < p["jump_max"]:
        if rng.random() >= p["jump_prob"]:
            t += 1
            continue
        kind = rng.choice(["vjump", "tear", "ghost"],
                          p=[0.45, 0.35, 0.20])
        dur = 1 + int(rng.integers(0, 2))                   # 1..2 frames
        if kind == "vjump":
            dy = int(rng.integers(4, 15)) * int(rng.choice([-1, 1]))
            dy = int(round(dy * p["jump_mag"]))
            if dy == 0: dy = 4
            ev = ("vjump", dy)
        elif kind == "tear":
            y0 = int(rng.integers(0, height - 40))
            bh = int(rng.integers(10, 37))
            dx = int(rng.integers(12, 37)) * int(rng.choice([-1, 1]))
            dx = int(round(dx * p["jump_mag"]))
            if dx == 0: dx = 12
            ev = ("tear", y0, bh, dx)
        else:
            if not p["jump_ghost"]:
                # ghost not allowed for this song: fall back to a tear
                y0 = int(rng.integers(0, height - 40))
                bh = int(rng.integers(10, 37))
                dx = int(rng.integers(12, 37)) * int(rng.choice([-1, 1]))
                ev = ("tear", y0, bh, dx)
            else:
                dy = int(rng.integers(6, 11)) * int(rng.choice([-1, 1]))
                ev = ("ghost", dy, 0.35)
        for k in range(dur):
            if t + k < nframes:
                sched.setdefault(t + k, []).append(ev)
        events += 1
        t += dur + 4 + int(rng.integers(0, 5))              # cooldown
    return sched

def _shift_band(a, y0, bh, dx):
    """Shift one horizontal band sideways, filling the exposed edge
    with the band's edge column (same construction as line jitter,
    just with much larger dx for tear events)."""
    band = a[y0:y0 + bh]
    if dx > 0:
        band = np.concatenate(
            [np.repeat(band[:, :1], dx, axis=1), band[:, :-dx]], axis=1)
    else:
        band = np.concatenate(
            [band[:, -dx:], np.repeat(band[:, -1:], -dx, axis=1)], axis=1)
    a[y0:y0 + bh] = band

_SCAN = np.array([1.0, 0.84, 0.70], np.float32)   # v4 scanline strengths

def _scanline_factor(height, phase):
    pos = (np.arange(height, dtype=np.float32) + phase) % 3.0
    k = pos.astype(int)
    frac = pos - k
    return _SCAN[k] * (1 - frac) + _SCAN[(k + 1) % 3] * frac

def make_frames(base, p, nframes=NFRAMES):
    """Animate the base frame. Returns a list of float32 RGB arrays."""
    h, w, _ = base.shape
    sched = jitter_schedule(p, nframes, h)
    jsched = jump_schedule(p, nframes, h)
    yy = np.arange(h, dtype=np.float32)
    margin = 60.0
    frames = []
    for t in range(nframes):
        a = base.copy()
        # video jump events (signal-level, before grain/gains)
        for ev in jsched.get(t, ()):
            if ev[0] == "vjump":
                a = np.roll(a, ev[1], axis=0)
            elif ev[0] == "tear":
                _shift_band(a, ev[1], ev[2], ev[3])
            elif ev[0] == "ghost":
                a = a * (1.0 - ev[2]) + np.roll(a, ev[1], axis=0) * ev[2]
        # line jitter (signal-level)
        for (y0, bh, dx) in sched.get(t, ()):
            _shift_band(a, y0, bh, dx)
        # animated grain (seeded per song + frame -> deterministic)
        gen = np.random.default_rng(p["seed"] * 1000 + t)
        a += gen.normal(0, p["grain_sigma"], a.shape).astype(np.float32)
        # flicker (integer cycles per loop -> seamless)
        gain = 1.0 + p["flicker_amp"] * math.sin(
            2 * math.pi * (p["flicker_cycles"] * t / nframes)
            + p["flicker_phase"])
        a *= gain
        # rolling bar (integer traversals per loop -> seamless)
        ypos = ((p["roll_phase"] + p["roll_trav"] * t / nframes) % 1.0) \
            * (h + 2 * margin) - margin
        band = 1.0 - p["roll_depth"] * np.exp(
            -((yy - ypos) ** 2) / (2 * p["roll_width"] ** 2))
        a *= band[:, None, None]
        # scanlines with drifting phase (drift is a multiple of the
        # 3px period over the loop -> seamless)
        phase = (p["scan_drift"] * t / nframes) % 3.0
        a *= _scanline_factor(h, phase)[:, None, None]
        frames.append(a)
    return frames

# ------------------------------------------------------------- encoding

def _gray_palette_image():
    """Shared 256-step warm-gray palette (same as v5 prototype)."""
    anchors = [(0.0, (0, 0, 0)), (0.52, (134, 128, 120)), (1.0, (255, 255, 255))]
    pal = []
    for i in range(256):
        t = i / 255.0
        for (t0, c0), (t1, c1) in zip(anchors, anchors[1:]):
            if t0 <= t <= t1:
                u = 0.0 if t1 == t0 else (t - t0) / (t1 - t0)
                pal.extend(round(c0[k] + (c1[k] - c0[k]) * u) for k in range(3))
                break
    img = Image.new("P", (1, 1))
    img.putpalette(pal)
    return img

_PAL_IMG = _gray_palette_image()

def save_gif(frames, path):
    pframes = [_pil(a).quantize(palette=_PAL_IMG, dither=Image.NONE)
               for a in frames]
    pframes[0].save(path, format="GIF", save_all=True,
                    append_images=pframes[1:], duration=FRAME_MS,
                    loop=0, optimize=True)

# ----------------------------------------------------------------- CLI

def _atomic_save_png(img, path):
    tmp = path + ".tmp.png"
    img.save(tmp, format="PNG")
    os.replace(tmp, path)

def _atomic_save_gif(frames, path):
    tmp = path + ".tmp.gif"
    save_gif(frames, tmp)
    os.replace(tmp, path)

def main(argv=None):
    ap = argparse.ArgumentParser(
        description="FUEKEY169 title-logo thumbnail generator")
    ap.add_argument("--title", required=True)
    ap.add_argument("--artist", default="")
    ap.add_argument("--genre", default="")
    ap.add_argument("--png", help="output path for the static logo PNG")
    ap.add_argument("--gif", help="output path for the animated logo GIF")
    args = ap.parse_args(argv)
    if not args.png and not args.gif:
        ap.error("nothing to do: pass --png and/or --gif")
    title = args.title
    artist = args.artist or ""
    genre = args.genre or ""
    if args.png:
        img = render_full(title, genre, artist)
        _atomic_save_png(img, args.png)
    if args.gif:
        pat, pair, sch = assign(title, artist)
        base = render_base(title, genre, artist, pat, pair, sch)
        frames = make_frames(base, anim_params(title, artist))
        _atomic_save_gif(frames, args.gif)
    print("OK logogen title=%r" % (title,))
    return 0

if __name__ == "__main__":
    sys.exit(main())
