// Typography motion & layout set 2 — inspired by the reference videos:
//  DM: lyric "swarm" (tiny repeated phrases, split words, serif/sans mix), exploding words, tick rain, clusters
//  KA: glyphs built from flying bars, letter-spaced caption boxes with leader lines, HUD gauges,
//      wireframe corridor, speed lines, confetti squares, vertical text, terminal readout, letterbox bands, typewriter
(function () {
  'use strict';
  const { textBlock, drawText, ink, knock, measure, fit, fontStr, rand, pickArr, weighted, hash, mkCanvas } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const ease = (t) => (t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2);
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const blk = (f, text, px, x, y) => ({ f, text, px, x, y });
  const words = (t) => t.split(/[\s_\-\/]+/).filter(Boolean);
  function smallFont(rng, text) { return Fonts.pick(rng, text, { tier: rng() < 0.6 ? 'text' : 'serif' }); }

  // draw text with letter-spacing (tracking) ; returns width
  function spaced(L, f, text, px, x, y, track, align) {
    const ch = Array.from(text); L.font = fontStr(f, px); L.textBaseline = 'alphabetic'; L.textAlign = 'left';
    const ws = ch.map((c) => L.measureText(c).width); const tw = ws.reduce((a, b) => a + b, 0) + track * (ch.length - 1);
    let cx = align === 'center' ? x - tw / 2 : align === 'right' ? x - tw : x;
    for (let i = 0; i < ch.length; i++) { L.fillText(ch[i], cx, y); cx += ws[i] + track; }
    return tw;
  }
  // font size so that letter-spaced text fits maxW x maxH (track = k * px)
  function fitSpaced(f, text, maxW, maxH, k) {
    let px = fit(f, text, 1e9, maxH); const w = spacedWidth(f, text, px, px * k);
    if (w > maxW) px *= maxW / w; return px;
  }
  function spacedWidth(f, text, px, track) { const ch = Array.from(text); let w = 0; for (const c of ch) w += measure(f, c, px).w; return w + track * (ch.length - 1); }

  // ---------------------------------------------------------------- DM: lyric swarm
  P.op_swarm = function (rng) {
    const phrase = this.pickShort(rng, 34);
    const n = 30 + Math.floor(rng() * 50);
    const fa = Fonts.pick(rng, phrase.toUpperCase(), { tier: 'text' }), fb = Fonts.pick(rng, phrase, { tier: 'serif' });
    const items = [];
    const cols = 4, rows = Math.ceil(n / cols);
    for (let i = 0; i < n; i++) {
      const kind = weighted(rng, [['line', 5], ['split', 3], ['serif', 2], ['word', 2]]);
      const px = kind === 'serif' ? rand(rng, 22, 38) : rand(rng, 13, 24);
      const f = kind === 'serif' ? fb : fa;
      const txt = kind === 'serif' ? phrase.toLowerCase() : phrase.toUpperCase();
      // loose grid with jitter so copies don't pile up
      const gx = (i % cols + rng()) / cols, gy = (Math.floor(i / cols) + rng()) / rows;
      const it = { kind, f, txt, px, x: S * (0.06 + 0.88 * gx), y: S * (0.07 + 0.86 * gy), t0: rng() * 0.75, vy: rand(rng, -12, -40) };
      if (kind === 'split' || kind === 'word') { const w = words(txt); it.parts = kind === 'word' ? [pickArr(rng, w)] : w; it.stagger = rand(rng, 0.6, 1.4); }
      items.push(it);
    }
    return (L, fc) => {
      ink(L); L.textBaseline = 'alphabetic';
      for (const it of items) {
        if (fc.dphase < it.t0 * 0.9) continue; // copies pop in progressively
        const y = it.y + it.vy * fc.energy * fc.phase;
        if (it.parts && it.kind === 'split') {
          // words broken onto staggered lines
          let yy = y; let xx = it.x;
          for (let k = 0; k < it.parts.length; k++) { const w = it.parts[k]; L.font = fontStr(it.f, it.px); L.fillText(w, xx, yy); xx += measure(it.f, w, it.px).w * it.stagger; yy += it.px * 1.05; if (xx > S * 0.92) xx = it.x; }
        } else {
          const t = it.parts ? it.parts[0] : it.txt;
          const m = measure(it.f, t, it.px); const x = Math.min(it.x, S - m.w - 20);
          drawText(L, blk(it.f, t, it.px, Math.max(20, x), y), 'fill');
        }
      }
    };
  };

  // ---------------------------------------------------------------- DM: words explode outward from a center cluster
  P.op_explode = function (rng) {
    const phrase = this.pickShort(rng, 40); const ws = words(phrase); const reps = 4 + Math.floor(rng() * 6);
    const cx = S * rand(rng, 0.35, 0.65), cy = S * rand(rng, 0.35, 0.65);
    const fa = Fonts.pick(rng, phrase, { tier: 'text' }), fb = Fonts.pick(rng, phrase, { tier: 'serif' });
    const ps = [];
    for (let r = 0; r < reps; r++) for (const w of ws) {
      const a = rng() * Math.PI * 2, d = S * rand(rng, 0.12, 0.62);
      ps.push({ w: rng() < 0.7 ? w.toUpperCase() : w.toLowerCase(), f: rng() < 0.7 ? fa : fb, px: rand(rng, 14, 34), tx: cx + Math.cos(a) * d, ty: cy + Math.sin(a) * d * 0.8, sx: cx + rand(rng, -40, 40), sy: cy + rand(rng, -30, 30), dl: rng() * 0.35 });
    }
    // the full phrase stays readable in the middle
    const core = textBlock(fb, phrase.toLowerCase(), cx, cy, S * 0.5, S * 0.08);
    return (L, fc) => {
      ink(L);
      for (const p of ps) {
        const t = easeOut(clamp01((fc.dphase - p.dl) / 0.6) * Math.min(1.6, fc.energy));
        const x = p.sx + (p.tx - p.sx) * Math.min(1, t), y = p.sy + (p.ty - p.sy) * Math.min(1, t);
        drawText(L, blk(p.f, p.w, p.px, x - measure(p.f, p.w, p.px).w / 2, y), 'fill');
      }
      knock(L); L.fillRect(core.x - 14, core.y - core.asc - 10, core.w + 28, core.h + 20); ink(L); drawText(L, core, 'fill');
    };
  };

  // ---------------------------------------------------------------- DM: dense rain of tiny tick marks + one central motif
  P.op_ticks = function (rng) {
    const glyphs = pickArr(rng, [["'", '|', 'ı', ','], ['/', '|', '\\'], ['.', ':', "'"], ['-', '–', '—']]);
    const cell = pickArr(rng, [10, 13, 16]); const cols = Math.ceil(S / cell), rows = Math.ceil(S / cell);
    const mf = Fonts.mono(rng); const sp = rand(rng, 0.6, 2.2);
    const motif = pickArr(rng, ['dot', 'word']); // (eye motif removed)
    const tk = this.pickShort(rng, 10); const tf = Fonts.pick(rng, tk, { tier: 'gothic' });
    const tb = textBlock(tf, tf.text, S / 2, S / 2, S * 0.4, S * 0.14);
    return (L, fc) => {
      ink(L, 0.9); L.font = mf.weight + ' ' + (cell * 0.95) + 'px ' + mf.family; L.textAlign = 'center'; L.textBaseline = 'middle';
      const fall = fc.mt * sp * 6;
      for (let j = 0; j < rows; j++) for (let i = 0; i < cols; i++) {
        const h = hash(i, Math.floor(j - fall), 31) % 100;
        if (h > 48) continue;
        L.fillText(glyphs[h % glyphs.length], i * cell + cell / 2, ((j + (fall % 1)) * cell) % S);
      }
      L.textAlign = 'left'; L.textBaseline = 'alphabetic';
      const r = S * 0.07 * (1 + 0.15 * Math.sin(fc.mt * 3));
      if (motif === 'eye') { knock(L); L.beginPath(); L.arc(S / 2, S / 2, r * 1.5, 0, 6.283); L.fill(); ink(L); L.beginPath(); L.arc(S / 2, S / 2, r, 0, 6.283); L.fill(); knock(L); L.beginPath(); L.arc(S / 2 + r * 0.25, S / 2, r * 0.45, 0, 6.283); L.fill(); ink(L); L.beginPath(); L.arc(S / 2 + r * 0.25, S / 2, r * 0.2, 0, 6.283); L.fill(); }
      else if (motif === 'dot') { knock(L); L.beginPath(); L.arc(S / 2, S / 2, r * 1.6, 0, 6.283); L.fill(); ink(L); L.beginPath(); L.arc(S / 2, S / 2, r, 0, 6.283); L.fill(); }
      else { knock(L); L.fillRect(tb.x - 20, tb.y - tb.asc - 16, tb.w + 40, tb.h + 32); ink(L); drawText(L, tb, 'fill'); }
    };
  };

  // ---------------------------------------------------------------- DM: phrase copies orbiting in a loose cluster
  P.op_cluster = function (rng) {
    const phrase = this.pickShort(rng, 26); const ws = words(phrase);
    const n = 40 + Math.floor(rng() * 50); const cx = S / 2 + rand(rng, -0.1, 0.1) * S, cy = S / 2 + rand(rng, -0.1, 0.1) * S;
    const fa = Fonts.pick(rng, phrase, { tier: 'text' }), fb = Fonts.pick(rng, phrase, { tier: 'serif' });
    const rx = S * rand(rng, 0.25, 0.42), ry = S * rand(rng, 0.22, 0.4);
    const ps = Array.from({ length: n }, () => ({ w: rng() < 0.3 ? phrase.toUpperCase() : pickArr(rng, ws).toUpperCase(), f: rng() < 0.75 ? fa : fb, px: rand(rng, 12, 26), a: rng() * 6.283, r: Math.sqrt(rng()), sp: rand(rng, 0.1, 0.4) * (rng() < 0.5 ? 1 : -1) }));
    return (L, fc) => {
      ink(L);
      for (const p of ps) {
        const a = p.a + fc.mt * p.sp; const x = cx + Math.cos(a) * rx * p.r, y = cy + Math.sin(a) * ry * p.r;
        const m = measure(p.f, p.w, p.px); drawText(L, blk(p.f, p.w, p.px, x - m.w / 2, y), 'fill');
      }
    };
  };

  // ---------------------------------------------------------------- KA: glyphs assembled from flying bars
  P.op_build = function (rng) {
    const txt = this.pickShort(rng, 8); const f = Fonts.pick(rng, txt, { tier: 'gothic' });
    const cell = pickArr(rng, [10, 12, 14]); const g = Math.ceil(S / cell);
    const c = mkCanvas(g, g); const x = c.getContext('2d', { willReadFrequently: true });
    const b = textBlock(f, f.text, S / 2, S / 2, S * 0.9, S * 0.55);
    x.setTransform(g / S, 0, 0, g / S, 0, 0); x.fillStyle = '#000'; drawText(x, b, 'fill');
    const d = x.getImageData(0, 0, g, g).data; const on = (i, j) => i >= 0 && j >= 0 && i < g && j < g && d[(j * g + i) * 4 + 3] > 120;
    const bars = []; const vertical = rng() < 0.45; const band = pickArr(rng, [1, 2, 3]);
    if (!vertical) {
      for (let j = 0; j < g; j += band) { let i = 0; while (i < g) { if (on(i, j)) { let k = i; while (k < g && on(k, j)) k++; bars.push([i * cell, j * cell, (k - i) * cell, band * cell]); i = k; } else i++; } }
    } else {
      for (let i = 0; i < g; i += band) { let j = 0; while (j < g) { if (on(i, j)) { let k = j; while (k < g && on(i, k)) k++; bars.push([i * cell, j * cell, band * cell, (k - j) * cell]); j = k; } else j++; } }
    }
    const fly = bars.map(() => { const a = rng() * 6.283, dd = S * rand(rng, 0.3, 0.9); return { dx: Math.cos(a) * dd, dy: Math.sin(a) * dd, dl: rng() * 0.45, rot: rand(rng, -1.2, 1.2) }; });
    const outline = rng() < 0.25;
    return (L, fc) => {
      ink(L);
      for (let n = 0; n < bars.length; n++) {
        const [bx, by, bw, bh] = bars[n], q = fly[n];
        const t = ease(clamp01((fc.dphase - q.dl) / 0.45)); const k = 1 - t;
        L.save(); L.translate(bx + bw / 2 + q.dx * k, by + bh / 2 + q.dy * k); L.rotate(q.rot * k);
        if (outline) { L.lineWidth = 2; L.strokeRect(-bw / 2, -bh / 2 + 1, bw, bh - 2); } else L.fillRect(-bw / 2, -bh / 2 + 0.5, bw, Math.max(1, bh - 1.5));
        L.restore();
      }
    };
  };

  // ---------------------------------------------------------------- KA: letter-spaced caption boxes + leader lines (typewriter)
  P.op_label = function (rng) {
    const n = 1 + Math.floor(rng() * 4); const boxes = []; const used = new Set();
    for (let i = 0; i < n; i++) {
      let cxi, cyi; do { cxi = Math.floor(rng() * 3); cyi = Math.floor(rng() * 4); } while (used.has(cxi + ',' + cyi) && used.size < 12); used.add(cxi + ',' + cyi);
      const tk = this.pickShort(rng, 16); const f = rng() < 0.5 ? Fonts.mono(rng) : Fonts.pick(rng, tk, { tier: 'text' });
      const tkK = rand(rng, 0.35, 0.9); const px = Math.min(rand(rng, 20, 44), fitSpaced(f, tk, S * 0.6, 44, tkK)); const track = px * tkK;
      const w = spacedWidth(f, tk, px, track);
      const x = S * (0.08 + cxi * 0.3) + rand(rng, 0, 40), y = S * (0.14 + cyi * 0.21) + rand(rng, 0, 30);
      boxes.push({ tk, f, px, track, w, x: Math.min(x, S - w - 80), y, fill: rng() < 0.5, lead: rng() < 0.7, lx: S * rand(rng, 0.1, 0.9), ly: S * rand(rng, 0.1, 0.9), dl: i * 0.12 });
    }
    return (L, fc) => {
      for (const b of boxes) {
        const t = clamp01((fc.dphase - b.dl) * 1.8); if (t <= 0) continue;
        const shown = Array.from(b.tk).slice(0, Math.max(1, Math.ceil(Array.from(b.tk).length * t))).join('');
        const pad = b.px * 0.55, bw = b.w + pad * 2, bh = b.px * 1.5;
        if (b.lead) { ink(L); L.lineWidth = 1.5; L.beginPath(); L.moveTo(b.x + bw, b.y + bh / 2); L.lineTo(b.lx, b.ly); L.stroke(); L.beginPath(); L.arc(b.lx, b.ly, 6, 0, 6.283); L.stroke(); L.beginPath(); L.arc(b.lx, b.ly, 2.5, 0, 6.283); L.fill(); }
        if (b.fill) { ink(L); L.fillRect(b.x, b.y, bw, bh); knock(L); } else { knock(L); L.fillRect(b.x, b.y, bw, bh); ink(L); L.lineWidth = 2; L.strokeRect(b.x + 1, b.y + 1, bw - 2, bh - 2); }
        spaced(L, b.f, shown, b.px, b.x + pad, b.y + bh * 0.68, b.track, 'left');
        ink(L);
      }
    };
  };

  // ---------------------------------------------------------------- KA: HUD gauge rings
  P.op_gauge = function (rng) {
    const n = 3 + Math.floor(rng() * 4); const rings = [];
    let r = S * rand(rng, 0.36, 0.44);
    for (let i = 0; i < n; i++) { const lw = rand(rng, 4, 34); rings.push({ r, lw, seg: 2 + Math.floor(rng() * 9), gap: rand(rng, 0.05, 0.5), sp: rand(rng, 0.2, 1.1) * (rng() < 0.5 ? 1 : -1), a0: rng() * 6.283, dash: rng() < 0.3 }); r -= lw + rand(rng, 8, 30); if (r < 60) break; }
    const tk = this.pickShort(rng, 10); const f = Fonts.pick(rng, tk, { tier: rng() < 0.5 ? 'text' : 'gothic' });
    const px = Math.min(fitSpaced(f, tk, r * 1.5, r * 0.5, 0.4), 90); const track = px * 0.4;
    return (L, fc) => {
      ink(L);
      for (const g of rings) {
        const a0 = g.a0 + fc.mt * g.sp, seg = (Math.PI * 2) / g.seg;
        L.lineWidth = g.lw; L.lineCap = 'butt';
        if (g.dash) { for (let k = 0; k < 72; k++) { const a = a0 + k * Math.PI / 36; L.beginPath(); L.arc(S / 2, S / 2, g.r, a, a + Math.PI / 120); L.stroke(); } }
        else for (let k = 0; k < g.seg; k++) { L.beginPath(); L.arc(S / 2, S / 2, g.r, a0 + k * seg, a0 + (k + 1 - g.gap) * seg); L.stroke(); }
      }
      // level arc from the audio envelope
      const e = this.env(fc.at, this.beatSec / 4, 1, true); const v = Math.min(1, Math.max(e.mx[0], -e.mn[0]));
      L.lineWidth = 10; L.beginPath(); L.arc(S / 2, S / 2, S * 0.47, -Math.PI / 2, -Math.PI / 2 + v * Math.PI * 2); L.stroke();
      spaced(L, f, f.text, px, S / 2, S / 2 + px * 0.35, track, 'center');
    };
  };

  // ---------------------------------------------------------------- KA: wireframe corridor
  P.op_corridor = function (rng) {
    const n = 10 + Math.floor(rng() * 10); const sp = rand(rng, 0.25, 0.8); const grid = rng() < 0.6;
    const mf = Fonts.mono(rng); const lines = this.items.filter((x) => x.on && x.value).slice(0, 10).map((x) => x.label + ' ' + x.value.replace(/\n/g, ' ').slice(0, 26));
    const corner = pickArr(rng, [[60, 90], [S * 0.62, 90], [60, S * 0.7]]);
    return (L, fc) => {
      ink(L); L.lineWidth = 1.5;
      const cx = S / 2, cy = S / 2;
      for (let i = 0; i < n; i++) {
        const z = ((i / n + fc.mt * sp * 0.25) % 1); const s = Math.pow(z, 2.2); const w = S * 0.04 + S * 1.1 * s;
        ink(L, 0.25 + 0.75 * z); L.strokeRect(cx - w / 2, cy - w / 2, w, w);
      }
      ink(L, 0.6);
      for (const [x, y] of [[0, 0], [S, 0], [0, S], [S, S]]) { L.beginPath(); L.moveTo(cx, cy); L.lineTo(x, y); L.stroke(); }
      if (grid) for (let k = 1; k < 8; k++) { const t = k / 8; L.beginPath(); L.moveTo(cx + (t * S - cx) * 0.05, cy + S * 0.02); L.lineTo(t * S, S); L.stroke(); L.beginPath(); L.moveTo(cx + (t * S - cx) * 0.05, cy - S * 0.02); L.lineTo(t * S, 0); L.stroke(); }
      ink(L); L.font = mf.weight + ' 15px ' + mf.family; L.textBaseline = 'top';
      const shown = Math.ceil(lines.length * clamp01(fc.dphase * 1.5));
      for (let i = 0; i < shown; i++) L.fillText(lines[i], corner[0], corner[1] + i * 20);
      L.textBaseline = 'alphabetic';
      ink(L); L.fillRect(cx - 18, cy - 10, 36, 20); knock(L); L.fillRect(cx - 12, cy - 5, 24, 10);
    };
  };

  // ---------------------------------------------------------------- KA: radial speed lines + boxed caption
  P.op_speed = function (rng) {
    const m = 70 + Math.floor(rng() * 110);
    const rays = Array.from({ length: m }, () => ({ a: rng() * 6.283, sp: rand(rng, 0.4, 1.4), off: rng(), len: rand(rng, 0.08, 0.4), w: rand(rng, 1, 7) }));
    const tk = this.pickShort(rng, 14); const f = Fonts.pick(rng, tk, { tier: 'text' }); const px = Math.min(rand(rng, 26, 48), fitSpaced(f, tk, S * 0.7, 60, 0.5));
    const tw = spacedWidth(f, tk, px, px * 0.5);
    return (L, fc) => {
      ink(L); L.lineCap = 'butt';
      for (const r of rays) {
        const z = (r.off + fc.mt * r.sp * 0.5) % 1; const r0 = S * 0.06 + z * z * S * 0.8; const r1 = r0 + S * r.len * (0.3 + z);
        L.lineWidth = r.w * (0.4 + z); L.beginPath(); L.moveTo(S / 2 + Math.cos(r.a) * r0, S / 2 + Math.sin(r.a) * r0); L.lineTo(S / 2 + Math.cos(r.a) * r1, S / 2 + Math.sin(r.a) * r1); L.stroke();
      }
      const bw = tw + px * 1.2, bh = px * 1.6;
      ink(L); L.fillRect(S / 2 - bw / 2, S / 2 - bh / 2, bw, bh); knock(L); spaced(L, f, f.text, px, S / 2, S / 2 + px * 0.36, px * 0.5, 'center'); ink(L);
    };
  };

  // ---------------------------------------------------------------- KA: confetti squares around composed text
  P.op_confetti = function (rng) {
    const k = 20 + Math.floor(rng() * 40);
    const qs = Array.from({ length: k }, () => ({ x: rng() * S, y: rng() * S, s: rand(rng, 6, rng() < 0.15 ? 120 : 40), vx: rand(rng, -40, 40), vy: rand(rng, -60, 20), r: rand(rng, -1, 1), o: rng() < 0.25 }));
    const tk = this.pickShort(rng, 10); const f = Fonts.pick(rng, tk); const b = textBlock(f, f.text, S / 2, S / 2, S * 0.86, S * 0.4);
    return (L, fc) => {
      ink(L);
      for (const q of qs) {
        const x = ((q.x + q.vx * fc.mt) % S + S) % S, y = ((q.y + q.vy * fc.mt) % S + S) % S;
        L.save(); L.translate(x, y); L.rotate(q.r * fc.mt); if (q.o) { L.lineWidth = 2; L.strokeRect(-q.s / 2, -q.s / 2, q.s, q.s); } else L.fillRect(-q.s / 2, -q.s / 2, q.s, q.s); L.restore();
      }
      knock(L); drawText(L, b, 'stroke', b.px / 14); ink(L); drawText(L, b, 'fill');
    };
  };

  // ---------------------------------------------------------------- KA: vertical text columns
  P.op_vertical = function (rng) {
    const nc = pickArr(rng, [1, 2, 3, 5]); const cols = [];
    for (let i = 0; i < nc; i++) {
      const tk = this.pickShort(rng, 12).replace(/\s+/g, ''); const f = Fonts.pick(rng, tk, { tier: rng() < 0.7 ? 'gothic' : 'serif' });
      const ch = Array.from(f.text); const cw = S / nc;
      const px = Math.min(cw * 0.8, (S * 0.9) / Math.max(1, ch.length) * 0.95);
      cols.push({ ch, f, px, x: cw * (i + 0.5), sp: rand(rng, 30, 140) * (i % 2 ? 1 : -1), bar: rng() < 0.5 });
    }
    return (L, fc) => {
      ink(L); L.textAlign = 'center'; L.textBaseline = 'middle';
      for (const c of cols) {
        const step = c.px * 1.05, tot = step * c.ch.length; const off = ((fc.mt * c.sp) % tot + tot) % tot;
        L.font = fontStr(c.f, c.px);
        for (let rep = -1; rep <= Math.ceil(S / tot); rep++) for (let i = 0; i < c.ch.length; i++) { const y = rep * tot + i * step + off; if (y < -step || y > S + step) continue; L.fillText(c.ch[i], c.x, y); }
        if (c.bar) L.fillRect(c.x + c.px * 0.65, 0, 6, S);
      }
      L.textAlign = 'left'; L.textBaseline = 'alphabetic';
    };
  };

  // ---------------------------------------------------------------- KA: terminal readout + letter-spaced headline
  P.op_terminal = function (rng) {
    const mf = Fonts.mono(rng);
    const lines = this.items.filter((x) => x.on && x.value).map((x) => '> ' + x.label.padEnd(14, '.') + ' ' + x.value.replace(/\n/g, ' ').slice(0, 30));
    const fs = pickArr(rng, [14, 16, 18]);
    const tk = this.pickShort(rng, 12); const f = Fonts.pick(rng, tk, { tier: rng() < 0.5 ? 'text' : 'gothic' });
    const px = Math.min(110, fitSpaced(f, tk, S * 0.86, S * 0.12, 0.45)); const track = px * 0.45;
    const pos = pickArr(rng, ['tl', 'bl', 'tr']);
    return (L, fc) => {
      ink(L); L.font = mf.weight + ' ' + fs + 'px ' + mf.family; L.textBaseline = 'top';
      const t = clamp01(fc.dphase * 1.3); const nLines = Math.min(lines.length, Math.ceil(lines.length * t));
      const x0 = pos === 'tr' ? S * 0.52 : 60, y0 = pos === 'bl' ? S - 90 - lines.length * (fs + 6) : 90;
      for (let i = 0; i < nLines; i++) {
        const ln = i === nLines - 1 ? lines[i].slice(0, Math.ceil(lines[i].length * ((t * lines.length) % 1 || 1))) : lines[i];
        L.fillText(ln, x0, y0 + i * (fs + 6));
      }
      if (Math.floor(fc.mt * 4) % 2 === 0) L.fillRect(x0, y0 + nLines * (fs + 6), fs * 0.6, fs);
      L.textBaseline = 'alphabetic';
      spaced(L, f, f.text, px, S / 2, pos === 'bl' ? S * 0.32 : S * 0.72, track, 'center');
    };
  };

  // ---------------------------------------------------------------- KA: letterbox bands with fine scanlines
  P.op_letterbox = function (rng) {
    const h = S * rand(rng, 0.1, 0.22); const pitch = pickArr(rng, [3, 4, 6]);
    const tk = this.pickShort(rng, 16); const f = Fonts.pick(rng, tk, { tier: rng() < 0.5 ? 'text' : 'gothic' });
    const px = Math.min(80, fitSpaced(f, tk, S * 0.86, S * 0.1, 0.6)); const track = px * 0.6;
    const sub = this.pickShort(rng, 24); const sf = Fonts.mono(rng);
    return (L, fc) => {
      ink(L);
      const slide = (1 - easeOut(clamp01(fc.dphase * 2))) * h;
      for (const y0 of [-slide, S - h + slide]) { L.fillRect(0, y0, S, h); knock(L); for (let y = y0; y < y0 + h; y += pitch) L.fillRect(0, y, S, 1); ink(L); }
      spaced(L, f, f.text, px, S / 2, S / 2 + px * 0.2, track, 'center');
      L.font = sf.weight + ' 16px ' + sf.family; L.textAlign = 'center'; L.fillText(sub.toUpperCase(), S / 2, S / 2 + px * 1.1); L.textAlign = 'left';
      L.fillRect(S / 2 - 60, S / 2 - px * 1.1, 120, 3);
    };
  };

  // ---------------------------------------------------------------- typewriter
  P.op_typewriter = function (rng) {
    const tk = this.pickToken(rng); const f = Fonts.pick(rng, tk, { weights: { gothic: 0.75, symbol: 0, display: 0.25 } });
    const lines = f.text.length > 12 ? (() => { const s = f.text; let cut = s.lastIndexOf(' ', s.length / 2 + 3); if (cut < 2) cut = Math.ceil(s.length / 2); return [s.slice(0, cut).trim(), s.slice(cut).trim()]; })() : [f.text];
    const px = Math.min(...lines.map((l) => fit(f, l + '█', S * 0.9, S * 0.4 / lines.length)));
    const lh = px * 1.1; const y0 = S / 2 - (lines.length * lh) / 2 + px * 0.8;
    return (L, fc) => {
      ink(L);
      const all = lines.join('\n'); const n = Array.from(all).length; const shown = Math.ceil(n * clamp01(fc.dphase * 1.25));
      let k = 0; let cx = 0, cy = 0;
      lines.forEach((ln, li) => {
        const ch = Array.from(ln); const w = measure(f, ln, px).w; let x = S / 2 - w / 2; const y = y0 + li * lh;
        L.font = fontStr(f, px); L.textBaseline = 'alphabetic';
        for (const c of ch) { if (k < shown) { L.fillText(c, x, y); x += L.measureText(c).width; cx = x; cy = y; } k++; }
        k++;
      });
      if (Math.floor(fc.mt * 6) % 2 === 0 || shown < n) L.fillRect(cx + 6, cy - px * 0.75, px * 0.5, px * 0.85);
    };
  };
})();

