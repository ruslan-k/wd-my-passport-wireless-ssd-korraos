/* Browser-side multi-point, multi-scale TinyASR word-alignment subtitle synchronizer */
'use strict';

window.KorraTinyAsrSync = (() => {
  const SCALES = [
    1.0,
    25 / 23.976023976023978,
    23.976023976023978 / 25,
    25 / 24,
    24 / 25,
    24 / 23.976023976023978,
    23.976023976023978 / 24,
  ];

  function snapScale(scale) {
    for (let i = 1; i < SCALES.length; i++) {
      if (Math.abs(scale - SCALES[i]) < 0.0004) return SCALES[i];
    }
    return scale;
  }

  function normWord(w) {
    return (w || '').toLowerCase().replace(/[^\p{L}\p{N}]+/gu, '');
  }

  function cleanCueText(t) {
    return String(t || '')
      .replace(/♪[^♪]*♪|♫[^♫]*♫|[♪♫]/g, ' ')
      .replace(/\([^)]*\)|\[[^\]]*\]|\{[^}]*\}/g, ' ')
      .replace(/(?:^|\n)\s*[A-Z][A-Z0-9 .'-]{1,22}:\s*/g, ' ');
  }

  function wordsMatch(a, b) {
    if (a === b) return true;
    return a.length >= 5 && b.length >= 5 && a.slice(0, 5) === b.slice(0, 5);
  }

  function parseWavToFloat32(ab) {
    const dv = new DataView(ab);
    if (ab.byteLength < 44) return new Float32Array(0);
    let pos = 12;
    while (pos + 8 <= ab.byteLength) {
      const id = String.fromCharCode(dv.getUint8(pos), dv.getUint8(pos + 1), dv.getUint8(pos + 2), dv.getUint8(pos + 3));
      const sz = dv.getUint32(pos + 4, true);
      if (id === 'data') {
        const s = pos + 8;
        const n = Math.min(sz, ab.byteLength - s) >> 1;
        const out = new Float32Array(n);
        for (let i = 0; i < n; i++) out[i] = dv.getInt16(s + i * 2, true) / 32768;
        return out;
      }
      pos += 8 + sz;
    }
    return new Float32Array(0);
  }

  function median(arr) {
    const s = arr.slice().sort((a, b) => a - b);
    const m = s.length >> 1;
    return s.length % 2 ? s[m] : (s[m - 1] + s[m]) / 2;
  }

  function weightedMedian(items) {
    const s = items.slice().sort((a, b) => a.lag - b.lag);
    const half = s.reduce((acc, x) => acc + x.wt, 0) / 2;
    let sum = 0;
    for (const x of s) {
      sum += x.wt;
      if (sum >= half) return x.lag;
    }
    return s[s.length - 1].lag;
  }

  function fitTheilSen(anchors) {
    if (!anchors.length) return { offset_s: 0, scale: 1 };
    if (anchors.length < 3) return { offset_s: median(anchors.map((a) => a.lag)), scale: 1 };
    const slopes = [];
    for (let i = 0; i < anchors.length; i++) {
      for (let j = i + 1; j < anchors.length; j++) {
        const dt = anchors[j].t - anchors[i].t;
        if (Math.abs(dt) > 60) slopes.push((anchors[j].lag - anchors[i].lag) / dt);
      }
    }
    let scale = 1;
    if (slopes.length) {
      const ms = median(slopes);
      const driftHr = ms * 3600;
      if (Math.abs(driftHr) > 1.8 && Math.abs(driftHr) < 300) {
        scale = snapScale(1 + ms);
      }
    }
    const offset_s = median(anchors.map((a) => a.lag - (scale - 1) * a.t));
    return { offset_s, scale };
  }

  function buildSubIndex(cues) {
    const freq = new Map();
    const cleaned = [];
    for (const c of cues) {
      const ws = cleanCueText(c.t).split(/\s+/).map(normWord).filter((x) => x.length >= 3);
      if (!ws.length) continue;
      for (const w of ws) freq.set(w, (freq.get(w) || 0) + 1);
      cleaned.push({ s: c.s, e: c.e, ws });
    }
    const idf = (w) => 1 / Math.sqrt(1 + (freq.get(w) || 1) / 12);
    return { cleaned, idf };
  }

  function collectClipVotes(clip, ci, cleaned, idf, scale, maxLag) {
    const tLo = clip.ws - maxLag - 5;
    const tHi = clip.ws + clip.dur + maxLag + 5;
    const subTokens = [];
    for (const c of cleaned) {
      const cs = c.s * scale, ce = c.e * scale;
      if (ce < tLo || cs > tHi) continue;
      const n = c.ws.length;
      for (let idx = 0; idx < n; idx++) {
        subTokens.push({ w: c.ws[idx], t: cs + ((ce - cs) * idx) / n });
      }
    }
    const votes = [];
    const awList = clip.words;
    for (let ai = 0; ai < awList.length; ai++) {
      const aw = awList[ai];
      const at = clip.ws + aw.s;
      const nw = aw.nw;
      const baseWt = (nw.length >= 5 ? 2.0 : 1.0) * idf(nw);
      const nextAw = ai + 1 < awList.length ? awList[ai + 1] : null;
      for (let ti = 0; ti < subTokens.length; ti++) {
        const st = subTokens[ti];
        if (!wordsMatch(nw, st.w)) continue;
        const lag = at - st.t;
        if (Math.abs(lag) > maxLag) continue;
        let wt = baseWt;
        if (nextAw) {
          for (let k = 1; k <= 2 && ti + k < subTokens.length; k++) {
            const st2 = subTokens[ti + k];
            if (wordsMatch(nextAw.nw, st2.w) && Math.abs((clip.ws + nextAw.s - st2.t) - lag) <= 1.5) {
              wt += 5.0;
              break;
            }
          }
        }
        votes.push({ ci, lag, wt });
      }
    }
    return votes;
  }

  function bestHistLag(votes) {
    if (!votes.length) return { lag: 0, score: 0 };
    const bins = new Map();
    for (const v of votes) {
      const k = Math.round(v.lag * 2);
      bins.set(k, (bins.get(k) || 0) + v.wt);
    }
    let bestK = 0, bestS = 0;
    for (const [k, w] of bins) {
      const s = w + (bins.get(k - 1) || 0) + (bins.get(k + 1) || 0);
      if (s > bestS) { bestS = s; bestK = k; }
    }
    return { lag: bestK / 2, score: bestS };
  }

  async function run({ path, audioIdx, dur, cues, pack, lang, onProgress }) {
    if (!cues || cues.length < 3) throw new Error('too_few_cues');
    const D = dur > 30 ? dur : cues[cues.length - 1].e;
    const fracs = D < 240 ? [0.25, 0.7] : [0.12, 0.30, 0.50, 0.70, 0.86];
    const clipDur = D < 240 ? Math.min(35, Math.max(15, D * 0.35)) : 40;
    const maxLag = D < 240 ? Math.min(60, D * 0.45) : 120;
    const { cleaned, idf } = buildSubIndex(cues);
    if (!cleaned.length) throw new Error('too_few_cues');

    const worker = new Worker('/video/tinyasr-worker.js');
    const waitMsg = (matchFn) => new Promise((ok, bad) => {
      const h = (ev) => {
        const m = ev.data || {};
        if (m.type === 'error') { worker.removeEventListener('message', h); bad(new Error(m.msg || 'worker_err')); return; }
        if (matchFn(m)) { worker.removeEventListener('message', h); ok(m); }
      };
      worker.addEventListener('message', h);
    });

    const clips = [];
    try {
      if (onProgress) onProgress(`Loading TinyASR (${pack})…`);
      worker.postMessage({ type: 'init', pack });
      await waitMsg((m) => m.type === 'ready');

      for (let i = 0; i < fracs.length; i++) {
        const ws = Math.max(0, Math.min(Math.max(0, D - clipDur - 1), D * fracs[i] - clipDur * 0.5));
        if (onProgress) onProgress(`AI Sync ${i + 1}/${fracs.length} @ ${Math.round(ws)}s…`);
        const u = `/api/video/audio-clip?path=${encodeURIComponent(path)}&t=${ws.toFixed(1)}&dur=${Math.round(clipDur)}&a=${audioIdx || 0}`;
        const r = await fetch(u);
        if (!r.ok) continue;
        const pcm = parseWavToFloat32(await r.arrayBuffer());
        if (pcm.length < 16000) continue;
        worker.postMessage({ type: 'run', id: i, pcm: pcm.buffer, lang: lang || '' }, [pcm.buffer]);
        const res = await waitMsg((m) => m.type === 'words' && m.id === i);
        const words = (res.words || [])
          .map((aw) => ({ nw: normWord(aw.w), s: aw.s }))
          .filter((aw) => aw.nw.length >= 3);
        if (words.length) clips.push({ ws, dur: clipDur, words });
      }
    } finally {
      worker.terminate();
    }

    const totalWords = clips.reduce((acc, c) => acc + c.words.length, 0);
    if (totalWords < 3) throw new Error('no_speech_detected');

    const scalesToTry = clips.length < 2 ? [1.0] : SCALES;
    let best = null;
    for (const s of scalesToTry) {
      const allVotes = [];
      for (let ci = 0; ci < clips.length; ci++) {
        const cv = collectClipVotes(clips[ci], ci, cleaned, idf, s, maxLag);
        for (const v of cv) allVotes.push(v);
      }
      if (!allVotes.length) continue;
      const pk = bestHistLag(allVotes);
      const matched = [];
      let totalW = 0;
      for (let ci = 0; ci < clips.length; ci++) {
        const inl = allVotes.filter((v) => v.ci === ci && Math.abs(v.lag - pk.lag) <= 2.0);
        const iw = inl.reduce((acc, v) => acc + v.wt, 0);
        if (iw >= 2.5) {
          totalW += iw;
          matched.push({
            ci,
            t: clips[ci].ws + clips[ci].dur * 0.5,
            lag: weightedMedian(inl),
            hits: inl.length,
            w: iw,
            z: Math.min(6, iw * 0.5),
          });
        }
      }
      const score = matched.length * 12 + totalW + (s === 1.0 ? 1.5 : 0);
      if (matched.length && (!best || score > best.score)) {
        best = { scale: s, matched, totalW, score };
      }
    }

    // Unconstrained scale=1.0 fallback when no standard FPS preset matched >= 2 anchors
    if ((!best || best.matched.length < 2) && clips.length >= 3) {
      const uncAnc = [];
      for (let ci = 0; ci < clips.length; ci++) {
        const cv = collectClipVotes(clips[ci], ci, cleaned, idf, 1.0, maxLag);
        if (!cv.length) continue;
        const pk = bestHistLag(cv);
        const inl = cv.filter((v) => Math.abs(v.lag - pk.lag) <= 2.0);
        const iw = inl.reduce((acc, v) => acc + v.wt, 0);
        if (iw >= 2.5) {
          uncAnc.push({
            ci,
            t: clips[ci].ws + clips[ci].dur * 0.5,
            lag: weightedMedian(inl),
            hits: inl.length,
            w: iw,
            z: Math.min(6, iw * 0.5),
          });
        }
      }
      if (uncAnc.length >= 3) {
        const ufit = fitTheilSen(uncAnc);
        const inl = uncAnc.filter((a) => Math.abs(a.lag - ((ufit.scale - 1) * a.t + ufit.offset_s)) <= 1.5);
        if (inl.length >= 3 && (!best || inl.length > best.matched.length)) {
          const totalW = inl.reduce((acc, a) => acc + a.w, 0);
          return {
            ok: true,
            engine: 'tinyasr',
            offset_s: ufit.offset_s,
            scale: ufit.scale,
            drift_s_per_hr: (ufit.scale - 1) * 3600,
            confidence: Math.min(1, inl.length / Math.max(1, clips.length)),
            anchors: inl.map((a) => ({ t: a.t, lag: a.lag, hits: a.hits, z: a.z })),
          };
        }
      }
    }

    if (!best || !best.matched.length) throw new Error('no_word_matches');
    const baseScale = best.scale;
    let finalScale = baseScale;
    let offset_s = median(best.matched.map((a) => a.lag));
    if (best.matched.length >= 3) {
      const slopes = [];
      for (let i = 0; i < best.matched.length; i++) {
        for (let j = i + 1; j < best.matched.length; j++) {
          const dt = best.matched[j].t - best.matched[i].t;
          if (Math.abs(dt) > 60) slopes.push((best.matched[j].lag - best.matched[i].lag) / dt);
        }
      }
      if (slopes.length) {
        const ms = median(slopes);
        if (Math.abs(ms * 3600) > 1.8 && Math.abs(ms * 3600) < 300) {
          finalScale = snapScale(baseScale * (1 + ms));
        }
      }
      const ratio = finalScale / baseScale;
      offset_s = median(best.matched.map((a) => a.lag - (ratio - 1) * a.t));
    }
    const anchors = best.matched.map((a) => ({
      t: a.t,
      lag: a.t - (a.t - a.lag) / baseScale,
      hits: a.hits,
      z: a.z,
    }));
    return {
      ok: true,
      engine: 'tinyasr',
      offset_s,
      scale: finalScale,
      drift_s_per_hr: (finalScale - 1) * 3600,
      confidence: Math.min(1, best.matched.length / Math.max(1, Math.min(4, clips.length))),
      anchors,
    };
  }

  return { run };
})();
