// Google Fonts catalog + loader
(function (root) {
  'use strict';
  // tier: gothic (heavy sans), symbol (letters mapped to symbols), display (others)
  // jp: covers Japanese glyphs
  const FONTS = [
    // --- heavy gothic (Latin) ---
    { f: 'Anton', w: 400, t: 'gothic' },
    { f: 'Archivo Black', w: 400, t: 'gothic' },
    { f: 'Bebas Neue', w: 400, t: 'gothic' },
    { f: 'Big Shoulders Display', w: 900, t: 'gothic' },
    { f: 'Unbounded', w: 900, t: 'gothic' },
    { f: 'Inter Tight', w: 900, t: 'gothic' },
    { f: 'Rubik Mono One', w: 400, t: 'gothic' },
    { f: 'Bowlby One', w: 400, t: 'gothic' },
    { f: 'Oswald', w: 700, t: 'gothic' },
    { f: 'Barlow Condensed', w: 900, t: 'gothic' },
    { f: 'Syne', w: 800, t: 'gothic' },
    { f: 'Archivo', w: 900, t: 'gothic' },
    // --- heavy gothic (Japanese) ---
    { f: 'Dela Gothic One', w: 400, t: 'gothic', jp: true },
    { f: 'Noto Sans JP', w: 900, t: 'gothic', jp: true },
    { f: 'M PLUS 1p', w: 900, t: 'gothic', jp: true },
    { f: 'Zen Kaku Gothic New', w: 900, t: 'gothic', jp: true },
    { f: 'RocknRoll One', w: 400, t: 'gothic', jp: true },
    // --- symbol-mapped alphabets ---
    { f: 'Libre Barcode 39', w: 400, t: 'symbol', upper: true, wrap: '*' },
    { f: 'Libre Barcode 128', w: 400, t: 'symbol' },
    { f: 'Libre Barcode 39 Extended', w: 400, t: 'symbol', wrap: '*' },
    { f: 'Redacted', w: 400, t: 'symbol' },
    { f: 'Redacted Script', w: 700, t: 'symbol' },
    { f: 'Flow Block', w: 400, t: 'symbol' },
    { f: 'Flow Circular', w: 400, t: 'symbol' },
    { f: 'Flow Rounded', w: 400, t: 'symbol' },
    // --- other display ---
    { f: 'Monoton', w: 400, t: 'display' },
    { f: 'Major Mono Display', w: 400, t: 'display' },
    { f: 'Silkscreen', w: 700, t: 'display' },
    { f: 'Rubik Glitch', w: 400, t: 'display' },
    { f: 'Bungee Outline', w: 400, t: 'display' },
    { f: 'DotGothic16', w: 400, t: 'display', jp: true },
    { f: 'Train One', w: 400, t: 'display', jp: true },
    { f: 'Rampart One', w: 400, t: 'display', jp: true },
    // --- small text / serif (lyric-swarm style) ---
    { f: 'Inter', w: 600, t: 'text' },
    { f: 'IBM Plex Sans', w: 600, t: 'text' },
    { f: 'Instrument Serif', w: 400, t: 'serif' },
    { f: 'DM Serif Display', w: 400, t: 'serif' },
    { f: 'Shippori Mincho', w: 800, t: 'serif', jp: true },
    // --- ending typography only (title / quote / credit block; never picked at random) ---
    { f: 'Josefin Sans', w: 300, t: 'ending', k: 'geo' },
    { f: 'Tenor Sans', w: 400, t: 'ending', k: 'quote' },
    { f: 'Antonio', w: 300, t: 'ending', k: 'cond' },
    // --- HUD mono ---
    { f: 'Space Mono', w: 700, t: 'mono' },
    { f: 'JetBrains Mono', w: 800, t: 'mono' }
  ];
  const TIER_WEIGHT = { gothic: 0.58, symbol: 0.27, display: 0.15 };
  const JP_FALLBACK = '"Dela Gothic One", "Noto Sans JP", "Hiragino Sans", sans-serif';

  function cssUrl(x) {
    const fam = x.f.replace(/ /g, '+');
    return 'https://fonts.googleapis.com/css2?family=' + fam + (x.w !== 400 ? ':wght@' + x.w : '') + '&display=block';
  }

  let loadedPromise = null;
  function injectLinks() {
    if (typeof document === 'undefined') return;
    for (const x of FONTS) {
      if (document.querySelector('link[data-font="' + x.f + '"]')) continue;
      const l = document.createElement('link');
      l.rel = 'stylesheet'; l.href = cssUrl(x); l.dataset.font = x.f;
      document.head.appendChild(l);
    }
  }
  async function loadAll(sampleText, onProgress) {
    injectLinks();
    // wait stylesheets
    await Promise.all(Array.from(document.querySelectorAll('link[data-font]')).map((l) => l.sheet ? 1 : new Promise((r) => { l.onload = r; l.onerror = r; setTimeout(r, 8000); })));
    const ascii = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .:-/*';
    const txt = ascii + (sampleText || '');
    let done = 0; const ok = [];
    await Promise.all(FONTS.map(async (x) => {
      try {
        const res = await Promise.race([document.fonts.load(x.w + ' 64px "' + x.f + '"', x.jp ? txt : ascii + (sampleText || '').replace(/[^\x20-\x7e]/g, '')), new Promise((r) => setTimeout(() => r([]), 12000))]);
        if (res && res.length) { x.ok = true; ok.push(x.f); } else x.ok = false;
      } catch (e) { x.ok = false; }
      done++; onProgress && onProgress(done, FONTS.length);
    }));
    return ok;
  }

  function hasJP(s) { return /[　-ヿ㐀-鿿＀-￯가-힯]/.test(s); }

  // pick a font for text using rng. opts.tiers restricts tiers
  function pick(rng, text, opts) {
    opts = opts || {};
    const jp = hasJP(text);
    let tier;
    if (opts.tier) tier = opts.tier;
    else {
      const r = rng(); const tw = opts.weights || TIER_WEIGHT;
      tier = r < tw.gothic ? 'gothic' : r < tw.gothic + tw.symbol ? 'symbol' : 'display';
    }
    let pool = FONTS.filter((x) => x.t === tier && x.ok !== false);
    if (jp && tier !== 'symbol') { const p2 = pool.filter((x) => x.jp); if (p2.length) pool = p2; }
    if (!pool.length) pool = FONTS.filter((x) => x.t === 'gothic');
    const x = pool[Math.floor(rng() * pool.length)];
    let t = text;
    if (x.upper) t = t.toUpperCase();
    if (x.wrap) t = x.wrap + t + x.wrap;
    return { family: '"' + x.f + '", ' + JP_FALLBACK, weight: x.w, text: t, name: x.f, tier };
  }
  function mono(rng) { const p = FONTS.filter((x) => x.t === 'mono'); const x = p[Math.floor((rng ? rng() : 0) * p.length)]; return { family: '"' + x.f + '", ui-monospace, Menlo, monospace', weight: x.w, name: x.f }; }

  // ending typography: kind = geo (thin geometric title) / quote (humanist caps) / cond (condensed credit block)
  function ending(kind) {
    const x = FONTS.find((y) => y.t === 'ending' && y.k === kind);
    if (x && x.ok !== false) return { family: '"' + x.f + '", ' + JP_FALLBACK, weight: x.w, name: x.f, tier: 'ending' };
    return { family: '"Inter", ' + JP_FALLBACK, weight: 300, name: 'Inter', tier: 'ending' };
  }
  root.Fonts = { FONTS, loadAll, pick, mono, ending, hasJP, injectLinks };
})(typeof self !== 'undefined' ? self : this);

