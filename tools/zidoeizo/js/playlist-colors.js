// Playlist mode: the two colors of each song, and when they change.
//   - colors from the artwork (main colors of each image), from color words in the title / artist (English and Japanese),
//     otherwise random — always one of the 16 ZIDOEIZO palette colors, two colors with enough contrast
//   - a plan of smooth color changes (the 展開 colors of ZIDOEIZO with a fade) for the song: at least one change,
//     never closer than 1 bar (4 beats) to the previous change, also across the switch from one song to the next
// Loadable in Node (tests) and in the page (window.PlaylistColors).
(function (root) {
  'use strict';
  const MIN_CONTRAST = 3;   // WCAG "large text": both colors stay readable on each other
  const FADE = 8;           // beats of a smooth color change (2 bars: slow)
  const GAP = 4;            // beats between the end of one change and the start of the next (epilepsy: >= 1 bar)

  // ---------------------------------------------------------------- color math
  const hexRgb = (h) => [1, 3, 5].map((i) => parseInt(h.substr(i, 2), 16));
  function lum(h) { return hexRgb(h).map((v) => v / 255).map((v) => (v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4))).reduce((a, v, i) => a + v * [0.2126, 0.7152, 0.0722][i], 0); }
  function contrast(a, b) { const x = lum(a), y = lum(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); }
  function lab(rgb) {
    const [r, g, b] = rgb.map((v) => v / 255).map((v) => (v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4)));
    const f = (t) => (t > 0.008856 ? Math.cbrt(t) : 7.787 * t + 16 / 116);
    const X = f((0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.95047), Y = f(0.2126 * r + 0.7152 * g + 0.0722 * b), Z = f((0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.08883);
    return [116 * Y - 16, 500 * (X - Y), 200 * (Y - Z)];
  }
  // nearest palette color, the way people name colors: a grayish color -> the nearest neutral (by lightness); a colorful
  // one -> the palette color of the nearest hue (lightness and chroma count less). Plain Lab / CIE94 distances pull
  // muted colors (teal, olive, dull green) to gray, which is not what "the main color of the image" means.
  const lch = (L) => [L[0], Math.hypot(L[1], L[2]), (Math.atan2(L[2], L[1]) * 180 / Math.PI + 360) % 360];
  function nearest(pal, rgb) {
    const p = lch(lab(rgb)), gray = p[1] < 15;
    let best = pal[0], bd = Infinity;
    for (const h of pal) {
      const q = lch(labOf(h));
      if (gray ? q[1] >= 25 : q[1] < 20) continue; // gray: neutrals (and SAND); colorful: colors (and SAND)
      let dh = Math.abs(p[2] - q[2]); if (dh > 180) dh = 360 - dh;
      const d = gray ? Math.abs(p[0] - q[0]) + 0.5 * Math.abs(p[1] - q[1]) : dh + 0.8 * Math.abs(p[0] - q[0]) + 0.2 * Math.abs(p[1] - q[1]);
      if (d < bd) { bd = d; best = h; }
    }
    return best;
  }
  const LAB = new Map(); const labOf = (h) => { if (!LAB.has(h)) LAB.set(h, lab(hexRgb(h))); return LAB.get(h); };

  // ---------------------------------------------------------------- color words
  // palette color -> words. English: whole words (plural s ok), any case. Japanese: anywhere in the text.
  const WORDS = {
    '#0B0B0C': { en: ['black', 'noir', 'ink', 'dark', 'darkness', 'shadow', 'obsidian', 'jet'], ja: ['黒', '闇', '墨', 'ブラック', 'ダーク', 'くろ'] },
    '#F2EFE6': { en: ['white', 'snow', 'ivory', 'cream', 'milk', 'paper', 'cloud', 'pearl', 'blanc'], ja: ['白', '雪', 'ホワイト', 'ミルク', '雲', 'しろ'] },
    '#8C8C8C': { en: ['gray', 'grey', 'silver', 'concrete', 'ash', 'smoke', 'fog', 'mist', 'stone'], ja: ['灰', 'グレー', 'グレイ', '銀', 'シルバー', '煙', '霧', 'コンクリート'] },
    '#2A2B30': { en: ['graphite', 'charcoal', 'steel', 'iron', 'carbon', 'slate'], ja: ['鉄', '炭', '鋼', 'グラファイト'] },
    '#FF2D4B': { en: ['red', 'crimson', 'scarlet', 'ruby', 'blood', 'cherry', 'strawberry', 'fire', 'rouge', 'rojo'], ja: ['赤', '紅', '朱', '血', 'レッド', '苺', 'いちご', 'イチゴ', '炎', 'あか'] },
    '#FF6B1A': { en: ['orange', 'tangerine', 'mandarin', 'amber', 'sunset', 'flame', 'copper', 'pumpkin'], ja: ['橙', 'オレンジ', '夕焼', '夕日', '柿', 'みかん', '蜜柑', 'だいだい'] },
    '#FFD500': { en: ['yellow', 'lemon', 'gold', 'golden', 'sun', 'sunshine', 'honey', 'banana', 'sunflower'], ja: ['黄', 'レモン', '檸檬', 'イエロー', 'ゴールド', '黄金', '太陽', '向日葵', 'ひまわり', 'きいろ'] },
    '#C8FF1E': { en: ['lime', 'volt', 'neon', 'acid', 'chartreuse', 'electric', 'toxic'], ja: ['ライム', '黄緑', 'ネオン'] },
    '#00E07A': { en: ['green', 'emerald', 'mint', 'jade', 'forest', 'leaf', 'leaves', 'grass', 'jungle', 'verde'], ja: ['緑', '翠', 'グリーン', 'ミント', '森', '若葉', 'みどり'] },
    '#00E1FF': { en: ['cyan', 'aqua', 'turquoise', 'sky', 'ice', 'icy', 'glacier'], ja: ['水色', '空色', '青空', 'シアン', 'アクア', '氷', 'みずいろ'] },
    '#2F55FF': { en: ['blue', 'azure', 'cobalt', 'sapphire', 'ocean', 'sea', 'bleu', 'azul'], ja: ['青', '蒼', 'ブルー', '海', 'あお'] },
    '#141E5C': { en: ['navy', 'indigo', 'midnight', 'night', 'nights'], ja: ['紺', '藍', 'ネイビー', '夜', '真夜中'] },
    '#7A2CFF': { en: ['violet', 'purple', 'lavender', 'lilac', 'amethyst', 'grape', 'ultraviolet'], ja: ['紫', 'パープル', 'ラベンダー', 'すみれ', '菫', '葡萄', 'むらさき'] },
    '#FF3BC6': { en: ['magenta', 'fuchsia', 'hotpink'], ja: ['マゼンタ', 'ショッキングピンク'] },
    '#FFB5CB': { en: ['pink', 'rose', 'roses', 'peach', 'blossom', 'sakura', 'bubblegum'], ja: ['ピンク', '桃', '桜', 'さくら', 'サクラ', 'ローズ', '薔薇'] },
    '#CBB993': { en: ['sand', 'beige', 'khaki', 'desert', 'dune', 'dunes', 'tan', 'latte'], ja: ['砂', 'ベージュ', 'カーキ', '砂漠'] },
  };
  // color words in a text, in the order they appear: [{ color, word, at }]
  function wordColors(text) {
    text = String(text || ''); const low = text.toLowerCase(), out = [];
    for (const color in WORDS) {
      for (const w of WORDS[color].en) {
        const re = new RegExp('(^|[^a-z])' + w + '(s|es)?(?![a-z])', 'g'); let m;
        while ((m = re.exec(low))) out.push({ color, word: w, at: m.index + m[1].length });
      }
      if (/hot pink/.test(low) && color === '#FF3BC6') out.push({ color, word: 'hot pink', at: low.indexOf('hot pink') });
      for (const w of WORDS[color].ja) { let i = text.indexOf(w); while (i >= 0) { out.push({ color, word: w, at: i }); i = text.indexOf(w, i + w.length); } }
    }
    out.sort((a, b) => a.at - b.at || b.word.length - a.word.length);
    // a longer word wins over a shorter one inside it (ショッキングピンク, not ピンク; 黄緑, not 黄 / 緑)
    const res = [];
    for (const o of out) if (!res.some((r) => o.at < r.at + r.word.length && r.at < o.at + o.word.length)) res.push(o);
    return res;
  }

  // ---------------------------------------------------------------- artwork colors
  // main colors of an image (RGBA pixels): palette colors by share, colorful pixels counted a little more
  function imageColors(pal, data) {
    const w = new Map(); let tot = 0;
    for (let i = 0; i < data.length; i += 4) {
      if (data[i + 3] < 128) continue;
      const rgb = [data[i], data[i + 1], data[i + 2]], L = lab(rgb), chroma = Math.hypot(L[1], L[2]);
      const h = nearest(pal, rgb), v = 1 + Math.min(1.5, chroma / 60);
      w.set(h, (w.get(h) || 0) + v); tot += v;
    }
    return Array.from(w, ([color, v]) => ({ color, share: v / (tot || 1) })).sort((a, b) => b.share - a.share);
  }

  // ---------------------------------------------------------------- color schemes of a song
  const same = (p, q) => !!p && !!q && ((p[0] === q[0] && p[1] === q[1]) || (p[0] === q[1] && p[1] === q[0]));
  // -> [{ A, B, cover }] (at least 2 different pairs; cover = index of the artwork the pair comes from, or -1)
  // words: palette colors from color words; covers: [[{color, share}]] per artwork image; rnd: random numbers in [0, 1)
  function schemes(pal, words, covers, rnd, avoid) {
    words = (words || []).filter((c, i, a) => a.indexOf(c) === i);
    const out = [];
    const partner = (main, prefer) => {
      for (const c of prefer) if (c !== main && contrast(main, c) >= MIN_CONTRAST) return c;
      const ok = pal.filter((c) => c !== main && contrast(main, c) >= MIN_CONTRAST);
      if (ok.length) return ok[Math.floor(rnd() * ok.length)];
      return pal.reduce((a, c) => (contrast(main, c) > contrast(main, a) ? c : a), pal[0]);
    };
    const push = (A, B, cover) => { const p = [A, B]; if (A && B && A !== B && !out.some((s) => same([s.A, s.B], p))) out.push({ A, B, cover }); };
    covers.forEach((cc, i) => {
      const main = cc.filter((x) => x.share >= 0.04).map((x) => x.color);
      if (!main.length) return;
      const first = i === 0 && words.length ? words[0] : main[0];
      push(first, partner(first, main.concat(words)), i);
      if (covers.length === 1) { // one image: a second pair from its other colors (or the words)
        const used = [out[0].A, out[0].B];
        const second = (words[1] && !used.includes(words[1])) ? words[1] : main.find((c) => !used.includes(c));
        if (second) push(second, partner(second, main.concat(words).filter((c) => c !== second)), i);
        // only two colors in the image: keep its main color with a new partner
        if (out.length < 2) push(first, partner(first, pal.filter((c) => !used.includes(c))), i);
      }
    });
    if (!covers.length && words.length) {
      push(words[0], partner(words[0], words.slice(1)), -1);
      const w2 = words[1] || words[0];
      push(w2, partner(w2, pal.filter((c) => !out.some((s) => s.A === c || s.B === c))), -1);
    }
    for (let k = 0; out.length < 2 && k < 40; k++) { const a = pal[Math.floor(rnd() * pal.length)]; push(a, partner(a, []), covers.length ? 0 : -1); }
    // the song must start in other colors than the previous song ended with
    if (avoid && same([out[0].A, out[0].B], avoid) && out.length > 1) out.push(out.shift());
    return out;
  }

  // ---------------------------------------------------------------- when the colors change
  // Every change is a FADE-beat blend that ENDS at its position `pos` (beats from the song's beat 0 = its offset); it
  // starts at pos - FADE. Between the end of one change and the start of the next there are always GAP beats or more
  // (epilepsy: 1 bar), also across songs (the caller passes `first`, the earliest start allowed by the change before).
  //   o.beats     song length in beats (from beat 0)
  //   o.list      the song's color pairs [{A, B, cover}]
  //   o.base      the pair on screen when the song starts
  //   o.intro     pair to fade to from the song start (the colors on screen are not the song's own yet), or null
  //   o.first     earliest start (beats) of the first change
  //   o.sections  [{ start, label }] section starts in beats (from the structure analysis): a change completes at each
  //               section start (sections with the same music get the same colors); without them: one every 32 bars
  //   o.endTo     pair to fade to at the very end of the song (the next song's first colors), or null
  //   o.min       at least this many changes inside the song when there is room (e.g. one per artwork image)
  // -> [{ pos, start, A, B, cover }] in time order
  function plan(o) {
    const list = o.list, E = Math.floor(o.beats), first = Math.max(0, Math.ceil((o.first || 0) - 1e-9));
    const out = [];
    let free = first; // earliest start for the next change
    const add = (pos, pair) => { out.push({ pos, start: pos - FADE, A: pair.A, B: pair.B, cover: pair.cover }); free = pos + GAP; };
    let cur = o.base || null; // the pair on screen when the song starts
    if (o.intro && first + FADE <= E && !(cur && same([cur.A, cur.B], [o.intro.A, o.intro.B]))) { add(first + FADE, o.intro); cur = o.intro; out[0].intro = true; }
    // the end of the song: room for the closing fade (when there is one)
    const last = o.endTo ? E - FADE - GAP : E - GAP; // the last in-song change must end by here (room for the closing fade)
    // in-song changes: at the section starts, or every 32 bars
    const bar = (b) => Math.ceil(b / 4 - 1e-9) * 4;
    let marks = (o.sections || []).filter((x) => x.start > 0).map((x) => ({ pos: x.start, label: x.label }));
    if (!marks.length || (o.min > 1 && marks.length < o.min)) {
      // evenly inside the song, about one per 32 bars (128 beats), at least o.min when they fit
      const p0 = Math.max(free + FADE, 16), room = last - p0;
      const n = room < 0 ? 0 : Math.min(Math.floor(room / (FADE + GAP)) + 1, Math.max(1, Math.floor(room / 128), o.min || 0));
      marks = []; for (let k = 0; k < n; k++) marks.push({ pos: Math.min(Math.floor(last / 4) * 4, bar(p0 + room * (k + 1) / (n + 1))), label: null });
    }
    // colors: sections with the same music share a pair; otherwise the next pair in the list
    const byLabel = new Map(); let nextIdx = o.startIdx || 0;
    const pairFor = (label) => {
      if (label != null && byLabel.has(label)) return byLabel.get(label);
      const p = list[nextIdx % list.length]; nextIdx++;
      if (label != null) byLabel.set(label, p);
      return p;
    };
    if (cur && o.startIdx == null) { const k = list.findIndex((x) => same([x.A, x.B], [cur.A, cur.B])); if (k >= 0) nextIdx = k + 1; }
    if (o.sections && o.sections.length && o.sections[0].start <= 0 && cur) byLabel.set(o.sections[0].label, cur);
    for (const m of marks) {
      if (m.pos - FADE < free || m.pos > last) continue;
      let pair = pairFor(m.label);
      if (cur && same([cur.A, cur.B], [pair.A, pair.B])) { if (m.label != null) continue; pair = pairFor(null); if (same([cur.A, cur.B], [pair.A, pair.B])) continue; }
      add(m.pos, pair); cur = pair;
    }
    // at least one change inside the song when there is room
    const inSong = out.filter((c) => !c.intro).length;
    if (!inSong) {
      const pos = bar(Math.max(free + FADE, (free + last) / 2));
      if (pos <= last && pos - FADE >= free) { let pair = pairFor(null); if (cur && same([cur.A, cur.B], [pair.A, pair.B])) pair = pairFor(null); if (!cur || !same([cur.A, cur.B], [pair.A, pair.B])) { add(pos, pair); cur = pair; } }
    }
    if (o.endTo && E - FADE >= free && !(cur && same([cur.A, cur.B], [o.endTo.A, o.endTo.B]))) add(E, o.endTo);
    return out;
  }
  // ---------------------------------------------------------------- rhythm settings (展開の刻み・濃淡)
  // From the analysis (bpm-detect.js rhythm()), in beats from beat 0:
  //   bars without kick -> half notes (4分 at BPM 1/2: one step per 2 beats, slower motion), fade in or out with the sound
  //   rolls / build-ups -> the steps follow the roll: 8th notes, 16th notes; never finer than 16ths (the finest 刻み
  //                        ZIDOEIZO offers)
  //   everything else   -> quarter notes, 良い感じ (element)
  const NORMAL = { div: 1, spd: 1, env: 'element' };
  function rhythmMarks(rh, beats) {
    if (!rh) return [];
    const n = Math.max(0, Math.ceil(beats)), set = new Array(n).fill(NORMAL);
    for (const g of rh.nokick || []) { const r = { div: 1, spd: 0.5, env: g.trend === 'rise' ? 'rise' : 'decay' }; for (let b = g.start * 4; b < (g.start + g.len) * 4 && b < n; b++) if (b >= 0) set[b] = r; }
    for (const g of rh.rolls || []) { const r = { div: Math.min(4, g.per), spd: 1, env: 'element' }; for (let b = g.beat; b < g.beat + g.len && b < n; b++) if (b >= 0) set[b] = r; }
    const out = []; let prev = NORMAL;
    for (let b = 0; b < n; b++) if (set[b] !== prev && JSON.stringify(set[b]) !== JSON.stringify(prev)) { out.push(Object.assign({ pos: b }, set[b])); prev = set[b]; }
    return out;
  }
  // the color changes + rhythm settings as ZIDOEIZO sections (展開). A color change's fade runs backwards from its row
  // (cf < 0), so the new colors are complete at that point. Rows at the same beat are merged.
  function sections(changes, rhythm, beats) {
    const marks = rhythmMarks(rhythm, beats);
    const pts = new Map();
    const at = (p) => { if (!pts.has(p)) pts.set(p, {}); return pts.get(p); };
    for (const m of marks) Object.assign(at(m.pos), { r: m });
    for (const c of changes) Object.assign(at(c.pos), { c });
    const rows = [Object.assign({ bar: 1, beat: 1, dyn: 'normal' }, NORMAL)];
    let r = NORMAL;
    for (const p of Array.from(pts.keys()).sort((a, b) => a - b)) {
      const x = pts.get(p); if (x.r) r = x.r;
      const row = { bar: Math.floor(p / 4) + 1, beat: (p % 4) + 1, div: r.div, spd: r.spd, env: r.env, dyn: 'normal' };
      if (x.c) Object.assign(row, { ca: x.c.A, cb: x.c.B, cf: -FADE });
      if (p === 0) Object.assign(rows[0], row); else rows.push(row);
    }
    return rows;
  }

  const api = { MIN_CONTRAST, FADE, GAP, rhythmMarks, contrast, nearest, wordColors, imageColors, schemes, plan, sections, same, WORDS };
  if (typeof module !== 'undefined' && module.exports) module.exports = api; else root.PlaylistColors = api;
})(typeof self !== 'undefined' ? self : this);
