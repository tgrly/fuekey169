// Bottom layer: big geometric shapes — full-screen / tiled equilateral triangles and rhombuses, outline or fill.
// Outline is drawn *behind* everything (destination-over); fill is combined with XOR so text on top stays readable.
// Shapes are fixed; equilateral triangles may flip upside-down, but only when nothing else on screen moves.
(function () {
  'use strict';
  const { ink, rand, pickArr, weighted } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const R3 = Math.sqrt(3) / 2;

  P.BG_KINDS = ['tri', 'triTile', 'rhombus', 'rhombusTile', 'disc', 'halfDisc', 'chevron', 'ridge', 'comb'];
  P.makeBgShape = function (rng, prim, still, force, off) {
    let kind = weighted(rng, [['tri', 3], ['triTile', 3], ['rhombus', 3], ['rhombusTile', 3]]);
    if (rng() < 0.4) kind = pickArr(rng, ['disc', 'halfDisc', 'chevron', 'ridge', 'comb']); // shapes from the SCer / SAS references
    if (force) kind = force;
    else if (off && off.has('b:' + kind)) { const ok = this.BG_KINDS.filter((x) => !off.has('b:' + x)); if (!ok.length) return null; kind = ok[Math.floor(rng() * ok.length)]; }
    rng(); if (prim === 'cover') return null; // outlines removed by request -> fill only; none on artwork scenes
    const fill = true;
    const n = kind === 'triTile' ? pickArr(rng, [3, 4, 5, 6, 8]) : pickArr(rng, [3, 4, 5, 6, 8]);
    return { kind, fill, n, lw: rand(rng, 3, 10), flip: still && (kind === 'tri' || kind === 'triTile') && rng() < 0.7, down: rng() < 0.5 };
  };

  // path helpers ------------------------------------------------------------
  function triPath(L, cx, cy, side, up) { // equilateral triangle centred on (cx, cy)
    const h = side * R3, s = up ? 1 : -1;
    L.moveTo(cx, cy - s * h * 2 / 3); L.lineTo(cx + side / 2, cy + s * h / 3); L.lineTo(cx - side / 2, cy + s * h / 3); L.closePath();
  }
  function rhombusPath(L, cx, cy, w, h) { L.moveTo(cx, cy - h / 2); L.lineTo(cx + w / 2, cy); L.lineTo(cx, cy + h / 2); L.lineTo(cx - w / 2, cy); L.closePath(); }

  P.drawBgShape = function (L, g, fc) {
    // flip: one turn per beat, quick smooth half-turn at the start of the beat
    let sy = 1;
    if (g.flip) { const k = Math.min(1, (fc.bphase == null ? fc.phase : fc.bphase) / 0.25); const e = k < 0.5 ? 2 * k * k : 1 - Math.pow(-2 * k + 2, 2) / 2; const from = (fc.beat % 2 === 0) ? 1 : -1; sy = from * Math.cos(Math.PI * e); }
    L.save();
    L.translate(S / 2, S / 2); L.scale(1, sy * (g.down ? -1 : 1)); L.translate(-S / 2, -S / 2);
    ink(L);
    L.globalCompositeOperation = g.fill ? 'xor' : 'destination-over';
    if (g.kind === 'comb') { // fine vertical lines (static; moved here from the main list)
      const gap = 9; L.lineWidth = 4; L.beginPath(); // straight fine lines only (lens distortion removed by request)
      for (let x = gap / 2; x < S; x += gap) { L.moveTo(x, 0); L.lineTo(x, S); }
      L.stroke(); L.restore(); return;
    }
    L.lineWidth = g.lw; L.lineJoin = 'miter';
    L.beginPath();
    if (g.kind === 'tri') {
      triPath(L, S / 2, S / 2 + S * (1 - R3) / 6, S, true); // side = screen width, sits inside the square
    } else if (g.kind === 'rhombus') {
      rhombusPath(L, S / 2, S / 2, S, S);
    } else if (g.kind === 'triTile') {
      const a = S / g.n, h = a * R3; const rows = Math.ceil(S / h) + 1;
      for (let r = 0; r < rows; r++) {
        const y = r * h; const shift = (r % 2) * a / 2;
        for (let i = -1; i <= g.n + 1; i++) {
          const x = i * a + shift;
          if (g.fill) { // checkerboard of up-triangles only (alternating rows offset) = clean triangle pattern
            L.moveTo(x, y + h); L.lineTo(x + a / 2, y); L.lineTo(x + a, y + h); L.closePath();
          } else {
            L.moveTo(x, y + h); L.lineTo(x + a / 2, y); L.lineTo(x + a, y + h); L.closePath();
            L.moveTo(x + a / 2, y); L.lineTo(x + a * 1.5, y);
          }
        }
      }
    } else if (g.kind === 'disc') { // one big disc filling most of the screen
      L.arc(S / 2, S / 2, S * 0.46, 0, Math.PI * 2);
    } else if (g.kind === 'halfDisc') { // half disc rising from the bottom edge
      L.arc(S / 2, S, S * 0.5, Math.PI, Math.PI * 2); L.closePath();
    } else if (g.kind === 'chevron') { // big chevron (arrow head) pointing up
      L.moveTo(S / 2, S * 0.08); L.lineTo(S, S * 0.66); L.lineTo(S, S); L.lineTo(S / 2, S * 0.42); L.lineTo(0, S); L.lineTo(0, S * 0.66); L.closePath();
    } else if (g.kind === 'ridge') { // mountain ridge across the lower half
      const pts = [0, 0.18, 0.31, 0.47, 0.6, 0.78, 1]; const hs = [0.62, 0.4, 0.52, 0.28, 0.46, 0.36, 0.58];
      L.moveTo(0, S); pts.forEach((x, i) => L.lineTo(x * S, hs[(i + g.n) % hs.length] * S)); L.lineTo(S, S); L.closePath();
    } else { // rhombusTile
      const w = S / g.n, h = w; // square-rotated diamonds
      for (let r = -1; r <= g.n * 2 + 1; r++) for (let i = -1; i <= g.n + 1; i++) {
        const cx = i * w + (r % 2 ? w / 2 : 0), cy = r * h / 2;
        if (g.fill && (r % 2)) continue; // filled: every other row of diamonds -> checker of diamonds
        rhombusPath(L, cx, cy, w, h);
      }
    }
    if (g.fill) L.fill(); else L.stroke();
    L.restore();
  };
})();

