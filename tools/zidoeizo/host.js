// ZIDOEIZO host for FUEKEY169: builds Playlist-mode parameters from chart
// metadata and exposes a frame renderer. The zidoeizo scripts (fonts.js,
// engine.js, set01..set12, playlist-colors.js) are loaded unmodified before
// this file; the native side (ZidoeizoEngine.swift) provides OffscreenCanvas,
// setTimeout and the input object.
//
//   ZidoeizoHost.create(input, canvas, coverCanvas|null) -> { renderFrame(tSec), engine }
//
// input: {
//   title, artist, genre, bpm, durationSec, seed,
//   structure: { sections: [{start, len, label}],            // bars
//                rhythm: { nokick: [{start, len, trend}],    // bars
//                          rolls:  [{beat, len, per}] },     // beats
//                groups: [{kind, len, starts}] },            // bars
//   onsetsMs: [ms, ...],          // note + BGM onset times (pseudo waveform)
//   availableFonts: [family, ...] // bundled families; others leave the draw
// }
(function (root) {
  'use strict';

  function mulberry32(a) {
    return function () {
      a |= 0; a = (a + 0x6d2b79f5) | 0;
      let t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }
  function hashSeed(seed, salt) {
    let h = (seed | 0) ^ Math.imul(salt | 0, 0x9e3779b1);
    h = Math.imul(h ^ (h >>> 16), 0x85ebca6b);
    h ^= h >>> 13;
    return h | 0;
  }

  // Families that are not bundled with the app. Used only when the native
  // side does not pass availableFonts.
  const UNBUNDLED = ['Dela Gothic One', 'Noto Sans JP', 'Libre Barcode 128',
    'Libre Barcode 39 Extended', 'Redacted Script', 'Flow Rounded',
    'DotGothic16', 'Inter', 'IBM Plex Sans', 'Instrument Serif', 'Tenor Sans'];

  // Pseudo waveform from onset times: every onset adds a short decaying
  // sine burst, so density and accents follow the chart. sr = 8000.
  function buildMono(onsetsMs, durationSec, bpm) {
    const sr = 8000;
    const len = Math.max(sr, Math.ceil(durationSec * sr));
    const mono = new Float32Array(len);
    const burstLen = Math.floor(sr * 0.06); // 60 ms
    const kernel = new Float32Array(burstLen);
    for (let k = 0; k < burstLen; k++) {
      const t = k / sr;
      kernel[k] = Math.sin(2 * Math.PI * 160 * t) * Math.exp(-t / 0.014)
        + 0.5 * Math.sin(2 * Math.PI * 720 * t) * Math.exp(-t / 0.006);
    }
    const add = (atSec, amp) => {
      if (!Number.isFinite(atSec)) return;
      const s0 = Math.floor(atSec * sr);
      if (s0 >= len || s0 + burstLen <= 0) return;
      const k0 = Math.max(0, -s0);
      const n = Math.min(burstLen, len - s0);
      for (let k = k0; k < n; k++) mono[s0 + k] += kernel[k] * amp;
    };
    const onsets = Array.isArray(onsetsMs) ? onsetsMs : [];
    if (onsets.length) {
      for (let i = 0; i < onsets.length; i++) {
        // slight deterministic per-onset variation so stacks are not uniform
        const v = 0.75 + 0.45 * (((i * 2654435761) >>> 0) % 1000) / 1000;
        add(onsets[i] / 1000, v);
      }
    } else {
      // no onsets: fall back to a plain beat pulse
      const beatSec = 60 / Math.max(1, bpm || 120);
      for (let t = 0; t < durationSec; t += beatSec) add(t, 1);
    }
    let peak = 0;
    for (let i = 0; i < len; i++) { const a = Math.abs(mono[i]); if (a > peak) peak = a; }
    return { mono, sr, peak: peak || 1 };
  }

  // Main colors of the cover image, via a small downscale + imageColors.
  function coverColors(pal, cover) {
    const N = 96;
    const c = new OffscreenCanvas(N, N);
    const x = c.getContext('2d');
    x.drawImage(cover, 0, 0, N, N);
    const data = x.getImageData(0, 0, N, N).data;
    return PlaylistColors.imageColors(pal, data);
  }

  // phraseLock equivalent: a repeated phrase (group occurrence after the
  // first) reuses the main element of the same position in the first
  // occurrence. About 30% of groups are adopted, decided by a SEED stream.
  // primFix receives and returns step indices (see Engine.buildScene), so
  // positions are converted through the engine's section table.
  function makePrimFix(engine, groups, seed) {
    const adopted = [];
    (groups || []).forEach((g, gi) => {
      if (!g || !Array.isArray(g.starts) || g.starts.length < 2 || !(g.len > 0)) return;
      const rng = mulberry32(hashSeed(seed, 0x7072 + gi * 131));
      if (rng() >= 0.3) return;
      adopted.push({
        lenBeats: g.len * 4,
        startsBeats: g.starts.map((s) => s * 4).sort((a, b) => a - b),
      });
    });
    if (!adopted.length) return null;
    if (!engine.secs || !engine.secs.length) return null;

    const rate = (sec) => sec.div * (sec.mul || 1);
    function beatOfStep(step) {
      const secs = engine.secs;
      let sec = secs[0];
      for (const s of secs) if (step >= s.off) sec = s;
      return sec.sb + (step - sec.off) / rate(sec);
    }
    function stepOfBeat(bf) {
      const secs = engine.secs;
      let sec = secs[0];
      for (const s of secs) if (bf + 1e-9 >= s.sb) sec = s;
      return sec.off + Math.floor((bf - sec.sb) * rate(sec) + 1e-9);
    }
    return function primFix(step) {
      const bf = beatOfStep(step);
      for (const g of adopted) {
        for (let i = 1; i < g.startsBeats.length; i++) {
          const start = g.startsBeats[i];
          if (bf >= start && bf < start + g.lenBeats) {
            const first = g.startsBeats[0] + (bf - start);
            const c = stepOfBeat(first);
            return c !== step && c >= 0 ? c : null;
          }
        }
      }
      return null;
    };
  }

  function create(input, canvas, cover) {
    const seed = input.seed | 0;
    const bpm = Math.max(1, input.bpm || 120);
    const duration = Math.max(0.1, input.durationSec || 0);
    const title = String(input.title || '');
    const artist = String(input.artist || '');
    const genre = String(input.genre || '');
    const structure = input.structure || {};

    // Determinism: any stray Math.random use in the engine draws from a
    // SEED stream. (The engine itself is seeded per step; this is a guard.)
    Math.random = mulberry32(hashSeed(seed, 0x5eed));

    // Font availability: unbundled families leave the draw (Fonts.pick and
    // Fonts.ending check ok === false).
    if (Array.isArray(input.availableFonts)) {
      const avail = new Set(input.availableFonts);
      for (const f of Fonts.FONTS) f.ok = avail.has(f.f);
    } else {
      const un = new Set(UNBUNDLED);
      for (const f of Fonts.FONTS) f.ok = !un.has(f.f);
    }

    // --- colors (Playlist mode) ---
    const pal = Object.keys(PlaylistColors.WORDS);
    const words = PlaylistColors.wordColors(title + ' ' + artist).map((x) => x.color);
    const covers = cover ? [coverColors(pal, cover)] : [];
    const rnd = mulberry32(hashSeed(seed, 0xc010));
    const list = PlaylistColors.schemes(pal, words, covers, rnd, null);
    const beats = duration * bpm / 60;
    const planSections = (structure.sections || []).map((s) => ({
      start: (s.start || 0) * 4, // bars -> beats
      label: s.label,
    }));
    const changes = PlaylistColors.plan({
      beats, list, base: list[0], intro: null, first: 0,
      sections: planSections, endTo: null, min: 1, startIdx: 1,
    });
    // 切り替え加速の展開（rolls: セクション境界直前の連打に合わせて
    // div を 2〜4 へ上げ、8分・16分で切り替える演出）は撤廃
    // （2026-12-19 本人指示）。切り替えは最大でも4分音符に1回。
    // rolls を渡さなければ通常区間は div=1（4分音符ごと）、
    // nokick 区間は spd=0.5 で2拍に1回と、それ以下にしかならない。
    // zidoeizo JS 本体は無改変で、host 側の入力で制御する。
    const rhythm = Object.assign({}, structure.rhythm || {}, { rolls: [] });
    const sections = PlaylistColors.sections(changes, rhythm, beats);

    // --- pseudo waveform ---
    const wave = buildMono(input.onsetsMs, duration, bpm);

    // --- info items (empty values dropped) ---
    const items = [
      { key: 'file', label: 'TITLE', value: title },
      { key: 'ARTIST', label: 'ARTIST', value: artist },
      // ALBUM スロットへジャンルを入れるが、表示ラベルは
      // GENRE にする（ALBUM と誤表示しないため）
      { key: 'ALBUM', label: 'GENRE', value: genre },
      { key: 'bpm', label: 'BPM', value: String(Math.round(bpm)) },
    ].filter((it) => it.value && it.value.trim())
      .map((it) => Object.assign({ on: true }, it));

    const engine = new Engine();
    // HUD は撤廃（2026-12-19 本人指示）。hudStyle を設定せず、
    // x:hud 要素自体を off にして通常 HUD も playlist HUD も出さない
    engine.setup({
      mono: wave.mono, sr: wave.sr, srcRate: 44100, peak: wave.peak,
      duration, bpm, offset: 0,
      colorA: list[0].A, colorB: list[0].B,
      seed, fps: 60, envMode: 'element', maxLayers: 4,
      // outro: 最後の曲情報表示（intro と同じ要素）を曲末尾の
      // 4拍＋終了後の余韻（呼び出し側が duration 以降も描画を
      // 続ける）に出す。playlist 仕様の noOutro は使わない
      // （2026-12-19 本人指示: 最後のノート後にフリーズして
      // 終わるのではなく、最初と同じ曲情報要素を最後にも出す）
      introBeats: 4, introExt: 0, outroBeats: 4, noOutro: false,
      infoLayout: 'auto', off: new Set(['x:hud']), items,
      cover: cover || null, sections, coverStyle: 'random',
    });
    engine.primFix = makePrimFix(engine, structure.groups, seed);

    const ctx = canvas.getContext('2d');
    return {
      engine,
      list,
      changes,
      // tSec is chart time (0 = song start). The caller passes t = f / 30.
      renderFrame(tSec) {
        engine.render(ctx, tSec - engine.videoStart);
      },
    };
  }

  root.ZidoeizoHost = { create };
})(typeof self !== 'undefined' ? self : this);
