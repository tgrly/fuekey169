// Set 12 — SEED 200000 and up only (SEED 0-199999 keep their pictures exactly).
// bouncing "mp3" badge (screensaver style), coin laundry with three drum washers (first-person, hand-held),
// subway door-top displays (release ad + next station = the element of the next step), apartment corridor at dusk
// with ceiling lights switching on from the far end. Two colours only, no people.
(function () {
  'use strict';
  const { ink, knock, rand, hash, mkCanvas, fontStr, fit } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const TAU = Math.PI * 2;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const lerp = (a, b, t) => a + (b - a) * t;
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const poly = (L, p) => { L.beginPath(); L.moveTo(p[0][0], p[0][1]); for (let i = 1; i < p.length; i++) L.lineTo(p[i][0], p[i][1]); L.closePath(); };
  const rrect = (L, x, y, w, h, r) => { r = Math.min(r, w / 2, h / 2); L.beginPath(); L.moveTo(x + r, y); L.arcTo(x + w, y, x + w, y + h, r); L.arcTo(x + w, y + h, x, y + h, r); L.arcTo(x, y + h, x, y, r); L.arcTo(x, y, x + w, y, r); L.closePath(); };
  const UI = (w) => ({ family: '"Inter", "Noto Sans JP", "Helvetica Neue", Arial, sans-serif', weight: w || 600 });
  function cam(x, y, z, yaw, pitch, f, ox, oy) {
    const cy = Math.cos(yaw), sy = Math.sin(yaw), cp = Math.cos(pitch), sp = Math.sin(pitch);
    return (p) => { const X = p[0] - x, Y = p[1] - y, Z = p[2] - z; const x1 = X * cy - Z * sy, z1 = X * sy + Z * cy; const y2 = Y * cp - z1 * sp, z2 = Y * sp + z1 * cp; const zz = Math.max(0.03, z2); return [S / 2 + (ox || 0) + f * x1 / zz, S / 2 + (oy || 0) - f * y2 / zz, zz]; };
  }
  // hand-held camera: small smooth wobble from the song time (deterministic)
  const shake = (at, k) => ({ yaw: k * (0.004 * Math.sin(at * 1.7) + 0.0025 * Math.sin(at * 4.1 + 1)), pitch: k * (0.0035 * Math.sin(at * 1.3 + 2) + 0.002 * Math.sin(at * 5.3)), dx: k * 0.006 * Math.sin(at * 2.3), dy: k * 0.005 * Math.sin(at * 1.9 + 0.5) });
  // affine triangle mapping (for textures on planes seen in perspective)
  const tri = (L, img, sp, dp) => {
    const [[x0, y0], [x1, y1], [x2, y2]] = sp, [[X0, Y0], [X1, Y1], [X2, Y2]] = dp;
    const den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0); if (Math.abs(den) < 1e-6) return;
    const a = ((X1 - X0) * (y2 - y0) - (X2 - X0) * (y1 - y0)) / den, b = ((Y1 - Y0) * (y2 - y0) - (Y2 - Y0) * (y1 - y0)) / den;
    const c = ((X2 - X0) * (x1 - x0) - (X1 - X0) * (x2 - x0)) / den, e = ((Y2 - Y0) * (x1 - x0) - (Y1 - Y0) * (x2 - x0)) / den;
    const mx = (X0 + X1 + X2) / 3, my = (Y0 + Y1 + Y2) / 3, ex = (q) => [q[0] + Math.sign(q[0] - mx) * 0.5, q[1] + Math.sign(q[1] - my) * 0.5];
    L.save(); L.beginPath(); const q = dp.map(ex); L.moveTo(q[0][0], q[0][1]); L.lineTo(q[1][0], q[1][1]); L.lineTo(q[2][0], q[2][1]); L.closePath(); L.clip();
    L.transform(a, b, c, e, X0 - a * x0 - c * y0, Y0 - b * x0 - e * y0);
    const bx0 = Math.max(0, Math.floor(Math.min(x0, x1, x2) - 2)), by0 = Math.max(0, Math.floor(Math.min(y0, y1, y2) - 2)), bx1 = Math.min(img.width, Math.ceil(Math.max(x0, x1, x2) + 2)), by1 = Math.min(img.height, Math.ceil(Math.max(y0, y1, y2) + 2));
    if (bx1 > bx0 && by1 > by0) L.drawImage(img, bx0, by0, bx1 - bx0, by1 - by0, bx0, by0, bx1 - bx0, by1 - by0); L.restore();
  };
  // map a texture onto a rectangle given by a function (s, t in 0..1) -> screen point
  const meshMap = (L, img, at, nx, ny) => {
    const G = []; for (let j = 0; j <= ny; j++) { const row = []; for (let i = 0; i <= nx; i++) row.push(at(i / nx, j / ny)); G.push(row); }
    const W = img.width, H = img.height;
    for (let j = 0; j < ny; j++) for (let i = 0; i < nx; i++) {
      const sx0 = i / nx * W, sx1 = (i + 1) / nx * W, sy0 = j / ny * H, sy1 = (j + 1) / ny * H;
      tri(L, img, [[sx0, sy0], [sx1, sy0], [sx1, sy1]], [G[j][i], G[j][i + 1], G[j + 1][i + 1]]); tri(L, img, [[sx0, sy0], [sx1, sy1], [sx0, sy1]], [G[j][i], G[j + 1][i + 1], G[j + 1][i]]);
    }
  };
  const vals = (eng) => (eng.items || []).filter((x) => x.on && x.value).map((x) => ({ key: x.key, label: String(x.label || x.key || ''), value: String(x.value).replace(/\s*\n\s*/g, ' ').trim() })).filter((x) => x.value);
  const ell = (L, t, w) => { if (L.measureText(t).width <= w) return t; let a = 0, b = t.length; while (a < b) { const m = (a + b + 1) >> 1; if (L.measureText(t.slice(0, m) + '…').width <= w) a = m; else b = m - 1; } return t.slice(0, a) + '…'; };
  const fitPx = (L, t, w, px, wt) => { L.font = fontStr(UI(wt), px); const m = L.measureText(t).width; return m > w ? Math.max(10, px * w / m) : px; };
  const level = (eng, fc) => { if (!eng.mono || fc.frozen) return 0.5; const e = eng.env(fc.at, 0.08, 1, true); return clamp01(Math.max(e.mx[0], -e.mn[0])); };

  // ---------------- screensaver: an "mp3" badge drifting diagonally, bouncing off the screen edges ----------------
  // (a plain badge with the letters mp3 — not any company's logo). Constant speed like the classic DVD-player saver:
  // it crosses the screen in about 6-7 seconds; on every bounce the badge switches between filled and outlined.



  // shading helpers (tones = ink alpha; light = knock alpha)
  const lgrad = (L, x0, y0, x1, y1, stops) => { const g = L.createLinearGradient(x0, y0, x1, y1); for (const [o, a] of stops) g.addColorStop(o, 'rgba(0,0,0,' + clamp01(a).toFixed(3) + ')'); return g; };
  const fillG = (L, g, mode) => { (mode === 'k' ? knock : ink)(L); L.fillStyle = g; L.fill(); };

  // ---------------- subway car: the two displays above a door (release ad on the left, next station on the right), looking up ----------------
  const titleCase = (id) => String(id || '').replace(/_v\d+$/, '').replace(/([a-z])([A-Z0-9])/g, '$1 $2').replace(/^./, (c) => c.toUpperCase());
  P.op_subwayDisplay = function (rng) {
    const salt = Math.floor(rng() * 1e5), V = vals(this), fi = V.find((x) => x.key === 'file'), song = fi ? fi.value : (V[0] ? V[0].value : 'New Single');
    const artist = (V.find((x) => /artist|tpe1/i.test(x.key + ' ' + x.label)) || {}).value || '';
    const TW = 640, TH = 360, TL = mkCanvas(TW, TH), TR = mkCanvas(TW, TH), xl = TL.getContext('2d'), xr = TR.getContext('2d');
    const carNo = 1 + Math.floor(rng() * 10), stNo = 2 + Math.floor(rng() * 20), F = S * 1.0;
    const next = (fc) => {
      const endAt = fc.at + (1 - (fc.phase || 0)) * (fc.dur || this.beatSec);
      if (this.outroStart && endAt >= this.outroStart - 1e-3) return 'Last Stop';
      const pk = this.peekPrim ? this.peekPrim((fc.step | 0) + 1) : null;
      return pk ? titleCase(pk) : 'Next Stop';
    };
    let cacheKey = '', cacheName = '';
    return (L, fc) => {
      const at = fc.at, sh = shake(at, 1.4), pr = cam(sh.dx * 0.5, 1.55 + sh.dy * 0.5, 0, sh.yaw, 0.6 + sh.pitch, F);
      const P2 = (x, y, z) => { const q = pr([x, y, z]); return [q[0], q[1]]; };
      const quad = (pts) => { poly(L, pts.map((p) => P2(p[0], p[1], p[2]))); };
      const Z = 0.7, vg = (yTop, yBot, z, stops, mode) => { const a = P2(0, yTop, z), b = P2(0, yBot, z); fillG(L, lgrad(L, 0, a[1], 0, b[1], stops), mode); };
      // ceiling: curved panel with an LED strip (glowing), vent slots; car wall above the door
      ink(L, 0.5); L.fillRect(0, 0, S, S);
      quad([[-2, 2.3, Z], [2, 2.3, Z], [2, 2.42, 0.25], [-2, 2.42, 0.25]]); vg(2.42, 2.3, 0.5, [[0, 0.15], [1, 0.4]], 'k');
      quad([[-2, 2.42, 0.2], [2, 2.42, 0.2], [2, 2.42, 0.34], [-2, 2.42, 0.34]]); knock(L, 0.9); L.fill();
      { const a = P2(0, 2.42, 0.27); const g = L.createLinearGradient(0, a[1] - S * 0.12, 0, a[1] + S * 0.12); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(0.5, 'rgba(0,0,0,0.35)'); g.addColorStop(1, 'rgba(0,0,0,0)'); knock(L); L.fillStyle = g; L.fillRect(0, a[1] - S * 0.12, S, S * 0.24); }
      for (let i = -14; i <= 14; i++) { quad([[i * 0.1, 2.38, 0.42], [i * 0.1 + 0.055, 2.38, 0.42], [i * 0.1 + 0.055, 2.37, 0.56], [i * 0.1, 2.37, 0.56]]); ink(L, 0.8); L.fill(); }
      quad([[-2, 1.86, Z], [2, 1.86, Z], [2, 2.3, Z], [-2, 2.3, Z]]); vg(2.3, 1.86, Z, [[0, 0.18], [1, 0.32]]);
      // grab rail with a few straps in front of the screens (they sway a little with the train)
      { const yR = 2.16, zR = 0.3; const a = P2(-1.5, yR, zR), b = P2(1.5, yR, zR); ink(L, 0.85); L.lineWidth = Math.max(6, 0.03 * F / 0.4); L.lineCap = 'round'; L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b[0], b[1]); L.stroke(); knock(L, 0.35); L.lineWidth = 3; L.beginPath(); L.moveTo(a[0], a[1] - 4); L.lineTo(b[0], b[1] - 4); L.stroke(); L.lineCap = 'butt'; }
      // door: stainless frame (brushed shading), two leaves with dark windows and tunnel lights streaking past
      quad([[-0.68, 1.2, Z], [0.68, 1.2, Z], [0.68, 1.86, Z], [-0.68, 1.86, Z]]); ink(L, 0.45); L.fill();
      for (const [a0, a1] of [[-0.6, -0.02], [0.02, 0.6]]) { quad([[a0, 1.2, Z + 0.01], [a1, 1.2, Z + 0.01], [a1, 1.83, Z + 0.01], [a0, 1.83, Z + 0.01]]); vg(1.83, 1.2, Z, [[0, 0.35], [1, 0.5]]); const l = P2(a0, 1.5, Z), r = P2(a1, 1.5, Z); quad([[a0, 1.2, Z + 0.01], [a1, 1.2, Z + 0.01], [a1, 1.83, Z + 0.01], [a0, 1.83, Z + 0.01]]); fillG(L, lgrad(L, l[0], 0, r[0], 0, [[0, 0.0], [0.5, 0.12], [1, 0.0]]), 'k');
        quad([[a0 + 0.07, 1.2, Z + 0.012], [a1 - 0.07, 1.2, Z + 0.012], [a1 - 0.07, 1.74, Z + 0.012], [a0 + 0.07, 1.74, Z + 0.012]]); ink(L, 0.96); L.fill(); }
      L.save(); quad([[-0.53, 1.2, Z + 0.013], [0.53, 1.2, Z + 0.013], [0.53, 1.74, Z + 0.013], [-0.53, 1.74, Z + 0.013]]); L.clip();
      for (let k = 0; k < 5; k++) { const ph = ((at * 1.4 + k * 0.23 + u(k, 1, salt)) % 1); const x = 0.7 - ph * 1.5, y = 1.28 + k * 0.09, a = P2(x, y, Z + 0.3), b = P2(x + 0.35, y, Z + 0.3); const g = L.createLinearGradient(a[0], 0, b[0], 0); g.addColorStop(0, 'rgba(0,0,0,0.75)'); g.addColorStop(1, 'rgba(0,0,0,0)'); knock(L); L.strokeStyle = g; L.lineWidth = 4; L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b[0], b[1]); L.stroke(); }
      { const a = P2(-0.53, 1.74, Z), b = P2(-0.1, 1.2, Z); L.beginPath(); L.rect(a[0], a[1], b[0] - a[0], b[1] - a[1]); fillG(L, lgrad(L, a[0], a[1], b[0], b[1], [[0, 0], [0.4, 0.1], [0.5, 0], [1, 0]]), 'k'); } // reflection on the glass
      L.restore();
      quad([[-0.02, 1.2, Z + 0.011], [0.02, 1.2, Z + 0.011], [0.02, 1.83, Z + 0.011], [-0.02, 1.83, Z + 0.011]]); ink(L, 0.9); L.fill(); // rubber seal
      quad([[-0.72, 1.835, Z - 0.012], [0.72, 1.835, Z - 0.012], [0.72, 1.87, Z - 0.012], [-0.72, 1.87, Z - 0.012]]); vg(1.87, 1.835, Z, [[0, 0.5], [1, 0.15]], 'k'); // stainless lintel
      // display housing with bevel, speaker / camera between the screens
      quad([[-0.57, 1.89, Z - 0.03], [0.57, 1.89, Z - 0.03], [0.57, 2.24, Z - 0.03], [-0.57, 2.24, Z - 0.03]]); vg(2.24, 1.89, Z, [[0, 0.82], [1, 0.95]]);
      quad([[-0.57, 2.225, Z - 0.031], [0.57, 2.225, Z - 0.031], [0.57, 2.24, Z - 0.031], [-0.57, 2.24, Z - 0.031]]); knock(L, 0.3); L.fill();
      for (let i = 0; i < 4; i++) { const c = P2(-0.012 + (i % 2) * 0.024, 2.03 + Math.floor(i / 2) * 0.04, Z - 0.032); knock(L, 0.18); L.beginPath(); L.arc(c[0], c[1], 3, 0, TAU); L.fill(); }
      // textures (light parts) — left: release ad, right: next station
      const beatSec = this.beatSec || 0.5, b = (at - (this.offset || 0)) / beatSec, slide = Math.floor(b / 8) % 3, sp = (b % 8) / 8;
      const T = (x, t, px, X, Y, wt, al) => { x.font = fontStr(UI(wt || 700), px); x.textAlign = al || 'left'; x.textBaseline = 'middle'; x.fillText(t, X, Y); };
      xl.setTransform(1, 0, 0, 1, 0, 0); xl.clearRect(0, 0, TW, TH); xl.fillStyle = '#000'; xl.globalAlpha = 1; xl.globalCompositeOperation = 'source-over';
      { const g = xl.createLinearGradient(0, 0, TW, TH); g.addColorStop(0, 'rgba(0,0,0,0.22)'); g.addColorStop(1, 'rgba(0,0,0,0.05)'); xl.fillStyle = g; xl.fillRect(0, 0, TW, TH); xl.fillStyle = '#000'; }
      if (slide === 0) { xl.globalAlpha = 0.9; xl.fillRect(0, 0, TW, 54); xl.globalAlpha = 1; xl.globalCompositeOperation = 'destination-out'; T(xl, 'NEW RELEASE', 26, 24, 28, 800); xl.globalCompositeOperation = 'source-over';
        const px = fitPx(xl, song, TW - 60, 88, 800); T(xl, song, px, 30, 150 + (1 - Math.min(1, sp * 6)) * 40, 800); if (artist) T(xl, 'by ' + artist, 30, 30, 230, 600);
        xl.lineWidth = 3; xl.strokeRect(30, 280, 170, 50); T(xl, 'OUT NOW', 26, 115, 306, 800, 'center'); }
      else if (slide === 1) { const lv = level(this, fc); for (let i = 0; i < 28; i++) { const hh = 20 + 180 * Math.abs(Math.sin(i * 0.9 + at * 5)) * (0.4 + lv); xl.globalAlpha = 0.75; xl.fillRect(30 + i * 21, 300 - hh, 13, hh); } xl.globalAlpha = 1;
        const px = fitPx(xl, song, TW - 60, 64, 800); T(xl, song, px, TW / 2, 60, 800, 'center'); T(xl, 'LISTEN NOW', 24, TW / 2, 336, 700, 'center'); }
      else { T(xl, 'STREAMING', 30, 30, 60, 600); T(xl, '& DOWNLOAD', 30, 30, 100, 600); const px = fitPx(xl, song, TW - 60, 74, 800); T(xl, song, px, 30, 190, 800); xl.fillRect(30, 250, TW - 60, 4); T(xl, 'AVAILABLE ON ALL PLATFORMS', 22, 30, 300, 700); }
      xl.globalAlpha = 0.7; xl.fillRect(TW - 70, TH - 40, 50, 24); xl.globalAlpha = 1; xl.globalCompositeOperation = 'destination-out'; T(xl, 'AD', 16, TW - 45, TH - 28, 800, 'center'); xl.globalCompositeOperation = 'source-over';
      const key = (fc.step | 0) + ':' + Math.round(at * 2); if (key !== cacheKey) { cacheKey = key; cacheName = next(fc); }
      xr.setTransform(1, 0, 0, 1, 0, 0); xr.clearRect(0, 0, TW, TH); xr.fillStyle = '#000'; xr.globalAlpha = 1; xr.globalCompositeOperation = 'source-over';
      xr.globalAlpha = 0.12; xr.fillRect(0, 0, TW, TH); xr.globalAlpha = 0.9; xr.fillRect(0, 0, TW, 62); xr.globalAlpha = 1;
      xr.globalCompositeOperation = 'destination-out'; T(xr, 'Next', 30, 24, 32, 800); T(xr, String(Math.floor(at / 60) % 24 + 10).padStart(2, '0') + ':' + String(Math.floor(at) % 60).padStart(2, '0'), 24, TW - 24, 32, 700, 'right'); xr.globalCompositeOperation = 'source-over';
      xr.lineWidth = 6; xr.beginPath(); xr.arc(78, 160, 42, 0, TAU); xr.stroke(); T(xr, String(stNo + ((fc.step | 0) % 7)).padStart(2, '0'), 32, 78, 162, 800, 'center');
      const px = fitPx(xr, cacheName, TW - 170, 84, 800); T(xr, cacheName, px, 140, 160, 800);
      // car position strip: 10 cars, this car highlighted, door side arrow
      for (let i = 0; i < 10; i++) { const x = 30 + i * 52; xr.globalAlpha = i === carNo - 1 ? 1 : 0.45; xr.fillRect(x, 240, 46, 26); } xr.globalAlpha = 1;
      xr.globalCompositeOperation = 'destination-out'; T(xr, String(carNo), 18, 30 + (carNo - 1) * 52 + 23, 254, 800, 'center'); xr.globalCompositeOperation = 'source-over';
      T(xr, 'Car ' + carNo + '  ·  Doors on this side will open', 22, 30, 312, 600); { const ax = TW - 54, ay = 312, w = 14 * Math.sin(at * 4); xr.beginPath(); xr.moveTo(ax - 22 + w * 0.3, ay - 15); xr.lineTo(ax + 14 + w * 0.3, ay); xr.lineTo(ax - 22 + w * 0.3, ay + 15); xr.closePath(); xr.fill(); }
      for (const [x0, img] of [[-0.5, TL], [0.04, TR]]) {
        const x1 = x0 + 0.46, y0 = 1.94, y1 = 2.2, at3 = (s, t) => P2(x0 + (x1 - x0) * s, y1 - (y1 - y0) * t, Z - 0.035), rect = [at3(0, 0), at3(1, 0), at3(1, 1), at3(0, 1)];
        poly(L, rect); ink(L, 0.95); L.fill(); knock(L, 0.1); L.fill();
        knock(L); meshMap(L, img, at3, 8, 4);
        poly(L, rect); fillG(L, lgrad(L, rect[0][0], rect[0][1], rect[2][0], rect[2][1], [[0, 0.06], [0.3, 0.0], [0.7, 0.0], [1, 0.12]])); // LCD falloff
        { const q = [at3(0, 0), at3(0.42, 0), at3(0.22, 1), at3(0, 1)]; poly(L, q); fillG(L, lgrad(L, q[0][0], q[0][1], q[1][0], q[2][1], [[0, 0.1], [1, 0]]), 'k'); } // glass glare
        ink(L, 0.97); L.lineWidth = 3; poly(L, rect); L.stroke();
      }
      // ceiling light falls off towards the bottom of the picture
      { const g = L.createLinearGradient(0, 0, 0, S); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(0.65, 'rgba(0,0,0,0)'); g.addColorStop(1, 'rgba(0,0,0,0.35)'); ink(L); L.fillStyle = g; L.fillRect(0, 0, S, S); }
    };
  };

  // ---------------- apartment corridor at dusk, crouching: ceiling lights switch on one after another from the far end ----------------
  P.op_corridorLights = function (rng) {
    const salt = Math.floor(rng() * 1e5), F = S * 0.82, NL = 13, CW = 0.8, CH = 2.45, DZ = 3, blds = [];
    for (let i = 0; i < 40; i++) blds.push({ x: -20 + i * 1.1 + u(i, 1, salt) * 0.8, w: 0.8 + u(i, 2, salt) * 1.4, h: -1 + u(i, 3, salt) * 7, z: 90 + u(i, 4, salt) * 80 });
    return (L, fc) => {
      const at = fc.at, sh = shake(at, 0.5), pr = cam(0.05 + sh.dx, 0.55 + sh.dy, 0, 0.02 + sh.yaw, 0.15 + sh.pitch, F);
      const P2 = (x, y, z) => { const q = pr([x, y, z]); return [q[0], q[1]]; };
      const quad = (pts) => { poly(L, pts.map((p) => P2(p[0], p[1], p[2]))); };
      const beatSec = this.beatSec || 0.5, bar = (at - (this.offset || 0)) / (beatSec * 4), ph = bar - Math.floor(bar);
      const onAt = (k) => 0.18 + (NL - 1 - k) * 0.026, lit = (k) => ph >= onAt(k), nLit = (() => { let n = 0; for (let k = 0; k < NL; k++) if (lit(k)) n++; return n; })();
      // dusk sky: glow band at the horizon, darker blue above (tones only), distant city with lit windows
      ink(L, 0.62); L.fillRect(0, 0, S, S);
      { const hz = P2(0, 0.55, 200)[1]; L.beginPath(); L.rect(0, 0, S, S); fillG(L, lgrad(L, 0, hz - S * 0.75, 0, hz + S * 0.04, [[0, 0.02], [0.55, 0.28], [0.85, 0.62], [1, 0.8]]), 'k'); }
      L.save(); { const w = [P2(-0.6, 0.85, 60), P2(0.6, 0.85, 60), P2(0.6, 2.2, 60), P2(-0.6, 2.2, 60)]; poly(L, w); L.clip(); } // the city is only seen through the end window
      for (const b of blds) { const p = [P2(b.x, -2, b.z), P2(b.x + b.w, -2, b.z), P2(b.x + b.w, b.h, b.z), P2(b.x, b.h, b.z)]; poly(L, p); ink(L, 0.82 - 0.25 * (b.z - 90) / 80); L.fill(); knock(L, 0.75); for (let j = 0; j < 8; j++) if (u(j, b.x * 10, salt) < 0.4) { const q = P2(b.x + b.w * (0.15 + 0.7 * u(j, 3, salt)), b.h * (0.1 + 0.8 * u(j, 4, salt)), b.z); L.fillRect(q[0], q[1], 2.5, 2); } }
      L.restore();
      // corridor surfaces with a light falloff: darker near the camera, a warmer glow where the lights are on
      const amb = 0.15 * nLit / NL;
      quad([[-CW, CH, 0.3], [CW, CH, 0.3], [CW, CH, 60], [-CW, CH, 60]]); { const a = P2(0, CH, 0.4), b = P2(0, CH, 40); fillG(L, lgrad(L, 0, a[1], 0, b[1], [[0, 0.92 - amb], [1, 0.7 - amb]])); }
      // the two side walls with apartment doors, staggered (left and right offset by half a bay)
      const wall = (sd, z0) => {
        const X = (d) => sd * (CW - d);
        quad([[X(0), 0, 0.3], [X(0), CH, 0.3], [X(0), CH, 60], [X(0), 0, 60]]); { const a = P2(X(0), 1, 0.5), b = P2(X(0), 1, 40); fillG(L, lgrad(L, a[0], 0, b[0], 0, [[0, 0.82 - amb], [1, 0.55 - amb]])); }
        quad([[X(0), CH - 0.02, 0.3], [X(0), CH, 0.3], [X(0), CH, 60], [X(0), CH - 0.02, 60]]); ink(L, 0.95); L.fill(); // corner shadow
        quad([[X(0), 0, 0.3], [X(0), 0.08, 0.3], [X(0), 0.08, 60], [X(0), 0, 60]]); ink(L, 0.9); L.fill(); // skirting
        for (let k = 0; k < 9; k++) { const z = z0 + k * 6; if (z > 58) break;
          quad([[X(0.004), 0, z - 0.08], [X(0.004), 2.15, z - 0.08], [X(0.004), 2.15, z + 1.03], [X(0.004), 0, z + 1.03]]); ink(L, 0.88); L.fill(); // frame
          quad([[X(0.006), 0, z], [X(0.006), 2.06, z], [X(0.006), 2.06, z + 0.95], [X(0.006), 0, z + 0.95]]); { const a = P2(X(0), 1, z), b = P2(X(0), 1, z + 0.95); fillG(L, lgrad(L, a[0], 0, b[0], 0, [[0, 0.78], [1, 0.68]])); }
          const hz = sd < 0 ? z + 0.78 : z + 0.05; // handle on the side away from the hinge
          quad([[X(0.008), 0.98, hz], [X(0.008), 1.04, hz], [X(0.008), 1.04, hz + 0.12], [X(0.008), 0.98, hz + 0.12]]); knock(L, 0.35); L.fill();
          quad([[X(0.008), 1.5, z + 0.47], [X(0.008), 1.53, z + 0.47], [X(0.008), 1.53, z + 0.5], [X(0.008), 1.5, z + 0.5]]); ink(L, 0.95); L.fill(); // peep hole
          quad([[X(0.008), 0.85, z + 0.25], [X(0.008), 0.9, z + 0.25], [X(0.008), 0.9, z + 0.7], [X(0.008), 0.85, z + 0.7]]); ink(L, 0.92); L.fill(); // mail slot
          quad([[X(0.006), 1.48, z + 1.12], [X(0.006), 1.6, z + 1.12], [X(0.006), 1.6, z + 1.32], [X(0.006), 1.48, z + 1.32]]); knock(L, 0.4); L.fill(); // number plate
          quad([[X(0.006), 1.25, z + 1.15], [X(0.006), 1.38, z + 1.15], [X(0.006), 1.38, z + 1.27], [X(0.006), 1.25, z + 1.27]]); ink(L, 0.92); L.fill(); // intercom
          quad([[X(0.006), 0.35, z + 1.5], [X(0.006), 1.45, z + 1.5], [X(0.006), 1.45, z + 2.25], [X(0.006), 0.35, z + 2.25]]); ink(L, 0.8); L.fill(); knock(L, 0.12); L.lineWidth = 1.5; L.stroke(); // meter box
        }
      };
      wall(-1, 1.6); wall(1, 4.6);
      // far end: wall with a window onto the dusk sky
      { const o = [P2(-CW, 0, 60), P2(CW, 0, 60), P2(CW, CH, 60), P2(-CW, CH, 60)], w = [P2(-0.6, 0.85, 60), P2(0.6, 0.85, 60), P2(0.6, 2.2, 60), P2(-0.6, 2.2, 60)];
        L.beginPath(); L.moveTo(o[0][0], o[0][1]); o.slice(1).forEach((q) => L.lineTo(q[0], q[1])); L.closePath(); L.moveTo(w[0][0], w[0][1]); w.slice(1).forEach((q) => L.lineTo(q[0], q[1])); L.closePath(); ink(L, 0.7); L.fill('evenodd');
        ink(L, 0.9); L.lineWidth = 2; const m1 = P2(0, 0.85, 60), m2 = P2(0, 2.2, 60); L.beginPath(); L.moveTo(m1[0], m1[1]); L.lineTo(m2[0], m2[1]); L.stroke(); }
      quad([[-CW, 0, 0.3], [CW, 0, 0.3], [CW, 0, 60], [-CW, 0, 60]]); { const a = P2(0, 0, 0.4), b = P2(0, 0, 40); fillG(L, lgrad(L, 0, a[1], 0, b[1], [[0, 0.85 - amb], [1, 0.6 - amb]])); }
      ink(L, 0.9); L.lineWidth = 1.2; for (let z = 0.6; z < 60; z += 0.6) { const a = P2(-CW, 0, z), b2 = P2(CW, 0, z); L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b2[0], b2[1]); L.stroke(); }
      { const a = P2(0, 0, 0.6), b2 = P2(0, 0, 60); ink(L, 0.8); L.lineWidth = 1.2; L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b2[0], b2[1]); L.stroke(); } // centre joint
      // ceiling lights: pools of light drawn as projected rings on the floor / ceiling / wall (correct perspective)
      const ringOn = (plane, z, R, a) => { // soft pool of light: a radial gradient mapped onto the floor / ceiling / wall plane
        const c3 = plane === 'f' ? [0, 0.003, z] : plane === 'c' ? [0, CH - 0.003, z] : [(plane === 'w2' ? 1 : -1) * (CW - 0.012), CH - 0.6, z];
        const ex3 = plane[0] === 'w' ? [c3[0], c3[1], c3[2] + R] : [c3[0] + R * 0.9, c3[1], c3[2]], ey3 = plane[0] === 'w' ? [c3[0], c3[1] + R * 0.6, c3[2]] : [c3[0], c3[1], c3[2] + R];
        const c = P2(...c3), ex = P2(...ex3), ey = P2(...ey3), g = L.createRadialGradient(0, 0, 0, 0, 0, 1); g.addColorStop(0, 'rgba(0,0,0,' + (0.5 * a).toFixed(3) + ')'); g.addColorStop(0.5, 'rgba(0,0,0,' + (0.2 * a).toFixed(3) + ')'); g.addColorStop(1, 'rgba(0,0,0,0)');
        L.save(); L.transform(ex[0] - c[0], ex[1] - c[1], ey[0] - c[0], ey[1] - c[1], c[0], c[1]); knock(L); L.fillStyle = g; L.beginPath(); L.arc(0, 0, 1, 0, TAU); L.fill(); L.restore(); };
      for (let k = NL - 1; k >= 0; k--) {
        const z = 2 + k * DZ, on = lit(k), fx = [[-0.16, CH - 0.01, z - 0.1], [0.16, CH - 0.01, z - 0.1], [0.16, CH - 0.01, z + 0.1], [-0.16, CH - 0.01, z + 0.1]];
        if (on) { const fade = 1 - Math.min(0.6, z / 60); ringOn('f', z, 1.3, fade); ringOn('c', z, 1.0, fade); ringOn('w', z, 1.1, fade * 0.7); ringOn('w2', z, 1.1, fade * 0.7); quad(fx); knock(L); L.fill(); const c = P2(0, CH - 0.02, z), r = Math.max(4, 0.25 * F / Math.max(0.5, z)); const g = L.createRadialGradient(c[0], c[1], 0, c[0], c[1], r * 2.2); g.addColorStop(0, 'rgba(0,0,0,0.6)'); g.addColorStop(1, 'rgba(0,0,0,0)'); knock(L); L.fillStyle = g; L.fillRect(c[0] - r * 2.2, c[1] - r * 2.2, r * 4.4, r * 4.4); }
        else { quad(fx); ink(L, 0.6); L.fill(); knock(L, 0.15); L.lineWidth = 1.2; L.stroke(); }
      }
      // depth haze at the far end (dusk light coming in) + lens vignette
      { const v = P2(0, 1.5, 60); const g = L.createRadialGradient(v[0], v[1], 0, v[0], v[1], S * 0.12); g.addColorStop(0, 'rgba(0,0,0,0.25)'); g.addColorStop(1, 'rgba(0,0,0,0)'); knock(L); L.fillStyle = g; L.fillRect(0, 0, S, S); }
      { const g = L.createRadialGradient(S / 2, S / 2, S * 0.35, S / 2, S / 2, S * 0.78); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(1, 'rgba(0,0,0,0.4)'); ink(L); L.fillStyle = g; L.fillRect(0, 0, S, S); }
    };
  };

  // next step's main element (for the station display); a light run of buildScene that stops right after the choice
  P.peekPrim = function (step) {
    const c = this.cache && this.cache.get('s' + step); if (c && c.prim) return c.prim;
    if (this.preview || this._peekOnly) return null;
    this._peekOnly = true; try { const r = this.buildScene(step); return r && r.prim; } catch (e) { return null; } finally { this._peekOnly = false; }
  };

  Engine.NO_MIRROR = new Set(['subwayDisplay']); // only set-12 mains here, so SEED 0-199999 are unaffected
  Engine.SET12 = [['subwayDisplay', 6], ['corridorLights', 6]]; // laundry removed (v97), mp3Bounce removed (v99)
  for (const k of ['corridorLights']) Engine.NOTEXT.add(k);
  for (const k of ['subwayDisplay', 'corridorLights']) Engine.CENTER_MOTIF.add(k);
})();

