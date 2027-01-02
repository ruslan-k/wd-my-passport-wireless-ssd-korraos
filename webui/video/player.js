/* KorraOS Videos Player (lazy-loaded module under webui/video/) */
'use strict';

(() => {
  const ctx = window.__korraVidCtx;
  if (!ctx) return;
  const { $, api, tr, toast, fmtBytes } = ctx;

  const vSDf = { sz: 22, pos: 6, col: '#ffffff', ow: 2, oc: '#000000', bo: 0, bc: '#000000', pad: 8, b: 1, f: 'sans' };
  const vFnt = {
    sans: "system-ui,-apple-system,'Segoe UI',Roboto,'Noto Sans',Arial,sans-serif",
    rubik: "'KorraRubik',sans-serif",
    golos: "'KorraGolos',sans-serif",
    opensans: "'KorraOpenSans',sans-serif",
    nunito: "'KorraNunito',sans-serif",
    cond: "'KorraCond',sans-serif",
    serif: "'KorraLiterata',Georgia,serif",
    mono: "'KorraMono',ui-monospace,monospace",
  };
  let vFL = 0;
  const vLFnt = () => {
    if (vFL) return;
    vFL = 1;
    const l = document.createElement('link');
    l.rel = 'stylesheet';
    l.href = '/fonts/sub.css';
    document.head.appendChild(l);
  };

  let vD = '', vI = [], vP = null, vM = '', vC = null, vO = 0, vDur = 0;
  let vSA = null, vSubA = null, vU = null, vSB = null, vQ = [], vQB = 0, vWkr = null;
  let vNR = 0, vEof = 0, vST = null, vLS = 0, vCues = [], vSO = 0, vSSc = 1, vSS = { ...vSDf };
  let vCA = null, vCS = 'off', vSD = 0, vSchT = null, vIn = 0, vFT = 0, vTok = null;
  let vRO = 0, vSvB = 0, vCT = null, vOT = null, vSST = null, vSOT = null;
  let vRbuf = 0, vRbufN = 0, vRbufT = 0, vNetB = 0, vNetT = 0, vNetR = 0, vSlowW = 0;
  let vWP = null, vWasmP = null, vSubToolsP = null, vWasmGen = 0;
  let vVol = 1, vMuted = false, vRate = 1;
  let vLast = null;
  let vSort = localStorage.getItem('korra_vid_sort') || 'name';
  let vView = localStorage.getItem('korra_vid_view') || 'grid';
  if (!['name', 'mtime', 'size'].includes(vSort)) vSort = 'name';
  if (!['grid', 'list'].includes(vView)) vView = 'grid';

  try { Object.assign(vSS, JSON.parse(localStorage.getItem('korra_vsub') || '{}')); } catch (_) {}

  const vHues = [212, 228, 250, 194, 174, 282, 342, 28];
  const vHueOf = (s) => {
    let h = 2166136261;
    const x = String(s || '');
    for (let i = 0; i < x.length; i++) { h ^= x.charCodeAt(i); h = Math.imul(h, 16777619); }
    return vHues[(h >>> 0) % vHues.length];
  };
  const vParseMeta = (rawName, isDir) => {
    const nm = String(rawName || '').trim();
    let stem = nm, ext = '';
    if (!isDir) {
      const mExt = nm.match(/\.([a-z0-9]{2,5})$/i);
      if (mExt && /^(mp4|m4v|mkv|webm|mov|m2ts|mts|ts|avi|mpeg|mpg|ogv|flv|3gp)$/i.test(mExt[1])) {
        ext = mExt[1].toUpperCase();
        stem = nm.slice(0, -mExt[0].length);
      }
    }
    const norm = stem.replace(/(\d)\.(\d{3})/g, '$1$2');
    const epM = stem.match(/(?:^|[\s._\-(])(S\d{1,2}E\d{1,3}|\d{1,2}x\d{2})(?=$|[\s._\-)])/i);
    const ep = epM ? epM[1].toUpperCase() : '';
    const yrM = stem.match(/(?:^|[\s._\-(])((?:19[2-9]\d|20[0-3]\d))(?=$|[\s._\-)])/);
    const year = yrM ? yrM[1] : '';
    const resM = stem.match(/(?:^|[\s._\-(])(2160p|4k|uhd|1080p|720p|576p|480p)(?=$|[\s._\-)])/i);
    let res = '';
    if (resM) {
      const r = resM[1].toUpperCase();
      res = (r === '2160P' || r === 'UHD') ? '4K' : r.toLowerCase();
    }
    const srcM = stem.match(/(?:^|[\s._\-(])(BDRemux|Remux|BluRay|Blu-Ray|BDRip|BRRip|WEB-DL|WEBRip|WEB|DVDRip|HDTV|HDRip)(?=$|[\s._\-)])/i);
    let source = '';
    if (srcM) {
      const s = srcM[1].toLowerCase();
      if (s === 'bdremux' || s === 'remux') source = 'Remux';
      else if (s === 'bluray' || s === 'blu-ray') source = 'BluRay';
      else if (s === 'bdrip' || s === 'brrip') source = 'BDRip';
      else if (s === 'web-dl') source = 'WEB-DL';
      else if (s === 'webrip') source = 'WEBRip';
      else if (s === 'web') source = 'WEB';
      else if (s === 'dvdrip') source = 'DVDRip';
      else if (s === 'hdtv') source = 'HDTV';
      else source = 'HDRip';
    }
    const codM = stem.match(/(?:^|[\s._\-(])(x265|h\.?265|hevc|x264|h\.?264|avc|av1|vc-?1|wmv3?|xvid|divx|mpeg2)(?=$|[\s._\-)])/i);
    let codec = '';
    if (codM) {
      const c = codM[1].toLowerCase().replace('.', '');
      if (c === 'x265' || c === 'h265' || c === 'hevc') codec = 'HEVC';
      else if (c === 'x264' || c === 'h264' || c === 'avc') codec = 'H.264';
      else if (c === 'av1') codec = 'AV1';
      else if (c === 'vc1' || c === 'vc-1') codec = 'VC-1';
      else if (c === 'wmv' || c === 'wmv3') codec = 'WMV';
      else if (c === 'xvid') codec = 'XviD';
      else if (c === 'divx') codec = 'DivX';
      else codec = 'MPEG-2';
    }
    const hdr = /(?:^|[\s._\-(])(HDR10\+?|HDR|DoVi|DV)(?=$|[\s._\-)])/i.test(stem) ? 'HDR' : '';
    const bit10 = /(?:^|[\s._\-(])(10-?bit|hi10p)(?=$|[\s._\-)])/i.test(stem) ? '10-bit' : '';
    const cutRe = /(?:^|[\s._\-(])((?:19[2-9]\d|20[0-3]\d)|S\d{1,2}E\d{1,3}|\d{1,2}x\d{2}|2160p|4k|uhd|1080p|720p|576p|480p|BDRemux|Remux|BluRay|Blu-Ray|BDRip|BRRip|WEB-DL|WEBRip|WEB|DVDRip|HDTV|HDRip|RM4k|x265|h\.?265|hevc|x264|h\.?264|av1|vc-?1|xvid|divx)(?=$|[\s._\-)])/i;
    const cm = stem.match(cutRe);
    let title = (cm && cm.index > 0 ? stem.slice(0, cm.index) : stem)
      .replace(/[._]+/g, ' ')
      .replace(/\s*\(\s*$/, '')
      .replace(/[\s\-]+$/, '')
      .replace(/\s+/g, ' ')
      .trim();
    if (!title) title = stem.replace(/[._]+/g, ' ').replace(/\s+/g, ' ').trim() || nm;
    const words = title.split(' ').filter(Boolean);
    const mono = words.length >= 2
      ? (words[0][0] + words[1][0]).toUpperCase()
      : title.slice(0, 2).toUpperCase();
    void norm;
    return { title, raw: nm, year, ep, res, source, codec, hdr, bit10, ext, mono, hue: vHueOf(title) };
  };
  const vSortArr = (arr) => {
    const out = (arr || []).slice();
    if (vSort === 'size') out.sort((a, b) => (b.size || 0) - (a.size || 0) || String(a.name || '').localeCompare(String(b.name || ''), undefined, { numeric: true }));
    else if (vSort === 'mtime') out.sort((a, b) => (b.mtime || 0) - (a.mtime || 0) || String(a.name || '').localeCompare(String(b.name || ''), undefined, { numeric: true }));
    return out;
  };
  const vTagEl = (text, cls) => vMk('span', 'vid-tag' + (cls ? ' ' + cls : ''), text);
  const vBadgesFor = (m, isBdmv) => {
    const b = [];
    if (m.ep) b.push([m.ep, 'ep']);
    if (m.res) b.push([m.res, m.res === '4K' ? 'uhd' : (m.res === '1080p' ? 'hd' : '')]);
    if (m.hdr) b.push([m.hdr, 'uhd']);
    if (m.source) b.push([m.source, '']);
    if (m.codec) b.push([m.codec, '']);
    if (m.bit10) b.push([m.bit10, '']);
    if (isBdmv) b.push(['BDMV', 'bd']);
    else if (m.ext) b.push([m.ext, '']);
    return b;
  };

  const G = (i) => $('vid-' + i);
  const vEl = () => G('el');
  const vCv = () => G('canvas');
  const vE = encodeURIComponent;
  const vH = (i, f) => { const n = G(i); if (n) n.classList.toggle('hidden', !!f); };
  const vTx = (i, s) => { const n = G(i); if (n) n.textContent = s; };
  const vMk = (t, c, x) => { const n = document.createElement(t); if (c) n.className = c; if (x != null) n.textContent = x; return n; };
  const vAb = (a) => { if (a) try { a.abort(); } catch (_) {} return null; };
  const vAC = (a) => !a ? '' : a.codec === 'flac' ? 'flac' : a.codec === 'mp3' ? 'mp3' : a.codec === 'aac' ? 'mp4a.40.2' : '';
  const vFTm = (s) => {
    s = Math.max(0, s | 0);
    const h = s / 3600 | 0, m = (s % 3600) / 60 | 0, x = s % 60;
    const p = (n) => (n < 10 ? '0' : '') + n;
    return h ? `${h}:${p(m)}:${p(x)}` : `${m}:${p(x)}`;
  };
  const vIsPaused = () => (vM === 'wasm' && vWP) ? vWP.isPaused() : (vRbuf ? false : (vEl() ? vEl().paused : true));
  const vET = () => {
    if (vM === 'wasm' && vWP) return vWP.currentTime();
    const e = vEl();
    return (vM === 'remux' ? vO : 0) + ((e && e.currentTime) || 0);
  };
  const vBA = (e) => {
    const t = e.currentTime || 0, b = e.buffered;
    for (let i = 0; i < b.length; i++) if (t >= b.start(i) - 0.2 && t <= b.end(i) + 0.1) return b.end(i) - t;
    return 0;
  };
  const vMS = () => window.MediaSource || window.ManagedMediaSource;
  const vPs = (p, b) => api('/api/video/' + p, b ? { method: 'POST', body: JSON.stringify(b) } : { method: 'POST' });

  const vResetBar = (d) => {
    vTx('time', `0:00 / ${vFTm(d || 0)}`);
    const sf = G('seek-fill'), sb = G('seek-buf');
    if (sf) sf.style.width = '0%';
    if (sb) sb.style.width = '0%';
  };

  const vSC = (k) => {
    clearTimeout(vCT);
    const s = G('stage');
    if (s) s.classList.remove('vid-idle');
    const ol = G('ol-modal');
    const olOpen = ol && !ol.classList.contains('hidden');
    if (!k && !vIsPaused() && !olOpen) {
      vCT = setTimeout(() => {
        const ol2 = G('ol-modal');
        if (!vIsPaused() && !G('ctrl').matches(':hover,:focus-within') &&
            G('sub-pop').classList.contains('hidden') &&
            !(ol2 && !ol2.classList.contains('hidden'))) {
          s && s.classList.add('vid-idle');
        }
      }, 5000);
    }
  };

  const vSv = (im, ka, fz) => {
    if (!vC || !vC.path || vSvB) return;
    const nw = Date.now();
    if (!im && nw - vLS < 5000) return;
    const c = fz ? 0 : vET();
    const e = vEl();
    const d = vDur || (vM !== 'wasm' && e && isFinite(e.duration) ? e.duration : 0);
    if (!fz && !im && c < 0.5) return;
    const o = {
      path: vC.path,
      pos: (!fz && d > 60 && c >= d * 0.97) ? 0 : Math.round(c * 100) / 100,
      dur: Math.round(d * 100) / 100,
      aud: vCA ? vCA.id : '',
      sub: vCS || 'off',
      sub_off: vSO,
    };
    vLS = nw;
    if (ka) {
      try {
        fetch('/api/video/state', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(o), keepalive: true,
        }).catch(() => {});
      } catch (_) {}
    } else {
      vSvB = 1;
      vPs('state', o).finally(() => { vSvB = 0; }).catch(() => {});
    }
  };

  const vWk = () => { if (vWkr) { const f = vWkr; vWkr = null; f(); } };

  const vCl = (ks) => {
    if (vST) { clearTimeout(vST); vST = null; }
    vSA = vAb(vSA);
    if (vWP) { vWP.destroy(); vWP = null; }
    if (!ks) {
      clearTimeout(vSOT);
      vSC(1);
      vH('sub-pop', 1);
      vH('osd', 1);
      const ol = G('ol-modal');
      if (ol) ol.classList.add('hidden');
      vSubA = vAb(vSubA);
      vTx('sub-box', '');
      vResetBar(0);
    }
    vQ = []; vQB = 0; vWk(); vSB = null; vNR = vEof = 0;
    vRbuf = vRbufN = vRbufT = vNetB = vNetT = vNetR = vSlowW = 0;
    const e = vEl();
    if (e) try { e.pause(); e.removeAttribute('src'); e.load(); } catch (_) {}
    if (vU) { try { URL.revokeObjectURL(vU); } catch (_) {} vU = null; }
    vH('canvas', 1);
    vH('el', 0);
    vH('spinner', 1);
  };

  const stop = (cl) => {
    const h = !!vC, D = document;
    if (h) vSv(1, 1, 0);
    vCl(0);
    if (h) vPs('stop').catch(() => {});
    if (cl || !G('modal').classList.contains('hidden')) {
      vH('modal', 1);
      vH('ext-menu', 1);
      if (D.fullscreenElement) D.exitFullscreen().catch(() => {});
      vC = vP = null;
      vM = '';
      if (cl) vLD(vD);
    }
  };

  const vWn = (m) => { vTx('warn-txt', m); vH('warn', 0); };

  const vCp = (p) => {
    const v = p && p.video;
    if (!v || !v.present) return { ok: 1, w: '' };
    if (v.wasm_legacy) return { ok: 1, w: '', wasm: 1 };
    const w = v.browser_warn;
    if (w === 'hi10p') return { ok: 0, w: tr('H.264 10-bit needs external player.', 'H.264 10-bit требует внешний плеер.') };
    if (w === 'dovi5') return { ok: 0, w: tr('Dolby Vision P5 unsupported in browser.', 'Dolby Vision P5 не поддерживается.') };
    if (w === 'unsupported_codec') return { ok: 0, w: tr('Codec unsupported. Open externally.', 'Кодек не поддерживается.') };
    const cs = v.codec_string, MS = vMS(), e = vEl();
    if (cs) {
      const t = `video/mp4; codecs="${cs}${p.audio && p.audio.length ? ', mp4a.40.2' : ''}"`;
      if (!(MS && MS.isTypeSupported && MS.isTypeSupported(t)) && !(e && e.canPlayType && e.canPlayType(t))) {
        return { ok: 0, w: tr(`No decoder for ${v.codec.toUpperCase()} (${cs}).`, `Нет декодера ${v.codec.toUpperCase()} (${cs}).`) };
      }
    }
    return { ok: 1, w: '' };
  };

  const vSU = (t, ac) => {
    const a = vCA;
    const q = [`path=${vE(vC.path)}`, `t=${t.toFixed(2)}`];
    if (a && a.external) q.push(`ext_a=${vE(a.external)}`);
    else if (a && a.rel_idx >= 0) q.push(`a=${a.rel_idx}`, `acopy=${ac ? 1 : 0}`);
    else q.push('a=-1');
    if (vP && vP.video && vP.video.codec === 'hevc') q.push('hevc=1');
    return '/api/video/stream?' + q.join('&');
  };

  const vHexA = (h, p) => {
    const x = (h || '#000000').replace('#', '');
    const n = parseInt(x.length === 3 ? x.split('').map((c) => c + c).join('') : x, 16) || 0;
    return `rgba(${(n >> 16) & 255},${(n >> 8) & 255},${n & 255},${(p / 100).toFixed(2)})`;
  };
  const vShd = (w, c) => {
    if (!w) return 'none';
    const a = [];
    for (const [x, y] of [[-w, -w], [0, -w], [w, -w], [-w, 0], [w, 0], [-w, w], [0, w], [w, w]]) a.push(`${x}px ${y}px 0 ${c}`);
    a.push(`0 ${w}px ${w * 2 + 2}px rgba(0,0,0,.7)`);
    return a.join(',');
  };
  const vOsd = (m) => { vTx('osd', m); vH('osd', 0); clearTimeout(vOT); vOT = setTimeout(() => vH('osd', 1), 1400); };

  const vSetSO = (val, osd, ns, scale) => {
    vSO = Math.round(Math.max(-300, Math.min(300, val)) * 10) / 10;
    if (scale != null && isFinite(scale) && scale >= 0.85 && scale <= 1.15) vSSc = scale;
    else if (val === 0 && scale === undefined && ns) vSSc = 1;
    const s = (vSO >= 0 ? '+' : '') + vSO.toFixed(1) + 's';
    const hasDr = Math.abs(vSSc - 1) > 0.0002;
    const drift = (vSSc - 1) * 3600;
    vTx('sc-ov', hasDr ? `${s} · ${drift > 0 ? '+' : ''}${drift.toFixed(0)}s/h` : s);
    const r = G('sc-or');
    if (r) r.value = String(Math.max(-10, Math.min(10, vSO)));
    vTx('sub-cfg', vSO ? 'Aa ' + s + (hasDr ? '*' : '') : (hasDr ? 'Aa *' : 'Aa'));
    vRS();
    if (osd) vOsd(`${tr('Sub sync', 'Сдвиг субт.')}: ${s}${hasDr ? ` (${drift > 0 ? '+' : ''}${drift.toFixed(0)}s/h)` : ''}`);
    if (!ns && vC) { clearTimeout(vSOT); vSOT = setTimeout(() => vSv(1, 0, 0), 600); }
  };

  const vSyncSP = () => {
    const fn = vFnt[vSS.f] ? vSS.f : 'sans';
    if (vSS.f !== fn) vSS.f = fn;
    G('sc-fn').value = fn;
    G('sc-sz').value = vSS.sz; vTx('sc-szv', vSS.sz + 'px');
    G('sc-pos').value = vSS.pos; vTx('sc-posv', vSS.pos + '%');
    G('sc-col').value = vSS.col;
    G('sc-ow').value = vSS.ow; vTx('sc-owv', vSS.ow + 'px');
    G('sc-oc').value = vSS.oc;
    G('sc-bo').value = vSS.bo; vTx('sc-bov', vSS.bo + '%');
    G('sc-bc').value = vSS.bc;
    G('sc-pad').value = vSS.pad; vTx('sc-padv', vSS.pad + 'px');
    G('sc-b').checked = !!vSS.b;
    document.querySelectorAll('[data-vsc]').forEach((b) => b.classList.toggle('act', b.dataset.vsc.toLowerCase() === vSS.col.toLowerCase()));
  };

  const vSaveSS = (nn) => {
    try { localStorage.setItem('korra_vsub', JSON.stringify(vSS)); } catch (_) {}
    vSyncSP(); vRS();
    if (!nn) { clearTimeout(vSST); vSST = setTimeout(() => vPs('sub-style', vSS).catch(() => {}), 600); }
  };

  const vPT = (s) => {
    const m = s.trim().match(/(?:(\d+):)?(\d{1,2}):(\d{1,2})[.,](\d{1,3})/);
    return m ? (+m[1] || 0) * 3600 + m[2] * 60 + (+m[3]) + m[4].padEnd(3, '0') / 1000 : -1;
  };
  const vPC = (tx, out) => {
    for (const b of tx.split(/\r?\n\r?\n/)) {
      const l = b.split(/\r?\n/), i = l.findIndex((x) => x.includes('-->'));
      if (i < 0) continue;
      const p = l[i].split('-->'), s = vPT(p[0]), e = vPT(p[1] || '');
      if (s < 0 || e <= s) continue;
      const t = l.slice(i + 1).join('\n').replace(/\{\\[^}]*\}/g, '').replace(/<[^>]+>/g, '').trim();
      if (t) out.push({ s, e, t });
    }
  };

  const vRS = () => {
    const st = G('stage'), b = G('sub-box'), D = document;
    if (st) st.style.setProperty('--vs-pos', vSS.pos + '%');
    const n = (vET() - vSO) / (vSSc || 1);
    const act = vCS !== 'off' ? vCues.filter((c) => n >= c.s && n <= c.e) : [];
    if (!act.length) { b.textContent = ''; return; }
    b.textContent = '';
    const sp = vMk('span', 'vid-sub-txt'), ss = sp.style;
    if (vSS.f && vSS.f !== 'sans') vLFnt();
    ss.fontFamily = vFnt[vSS.f] || vFnt.sans;
    ss.fontSize = vSS.sz + 'px';
    ss.color = vSS.col;
    ss.fontWeight = vSS.b ? '600' : '400';
    ss.textShadow = vShd(vSS.ow, vSS.oc);
    ss.background = vSS.bo > 0 ? vHexA(vSS.bc, vSS.bo) : 'transparent';
    ss.padding = vSS.bo > 0 ? `${Math.round(vSS.pad / 2)}px ${vSS.pad}px` : '0';
    ss.lineHeight = vSS.bo > 0 ? '1.6' : '1.35';
    act.forEach((c, i) => {
      if (i) sp.appendChild(D.createElement('br'));
      c.t.split('\n').forEach((ln, j) => {
        if (j) sp.appendChild(D.createElement('br'));
        sp.appendChild(D.createTextNode(ln));
      });
    });
    b.appendChild(sp);
  };

  const vLSb = async (val, st) => {
    vSubA = vAb(vSubA); vCues = []; vCS = val; vSD = 0; vRS();
    const s = val && val !== 'off' && vP && (vP.subtitles || []).find((x) => x.id === val);
    if (!s) return;
    const u = s.external
      ? `/api/video/subtitle?ext=${vE(s.external)}`
      : `/api/video/subtitle?path=${vE(vC.path)}&s=${s.stream_idx}&t=${(st != null ? st : vET()).toFixed(2)}`;
    const ac = new AbortController();
    vSubA = ac;
    try {
      const r = await fetch(u, { signal: ac.signal, cache: 'no-store' });
      if (!r.ok || !r.body) return;
      const rd = r.body.getReader(), dc = new TextDecoder();
      let buf = '';
      for (;;) {
        const { done, value } = await rd.read();
        if (done) { if (buf.trim()) vPC(buf, vCues); vSD = 1; vRS(); break; }
        buf += dc.decode(value, { stream: 1 });
        const k = buf.lastIndexOf('\n\n');
        if (k > 0) { vPC(buf.slice(0, k), vCues); buf = buf.slice(k + 2); vRS(); }
      }
    } catch (_) {}
  };

  const vPopulateSubs = (subList, pickId) => {
    const ss = G('sub-sel');
    const ao = (t, vl, ds) => { const o = vMk('option', '', t); o.value = vl; if (ds) o.disabled = 1; return o; };
    ss.textContent = '';
    ss.appendChild(ao(tr('Subs: Off', 'Субт: выкл'), 'off'));
    (subList || []).forEach((s) => ss.appendChild(ao([s.title || s.lang || s.codec.toUpperCase(), s.external ? tr('ext', 'внеш.') : '', !s.text_based ? '(img)' : ''].filter(Boolean).join(' · '), s.id, !s.text_based)));
    vCS = (pickId && pickId !== 'off' && (subList || []).some((s) => s.id === pickId && s.text_based)) ? pickId : 'off';
    ss.value = vCS;
  };

  const vLoadSubTools = () => {
    if (window.KorraSubTools) return Promise.resolve(window.KorraSubTools);
    if (vSubToolsP) return vSubToolsP;
    vSubToolsP = new Promise((ok, bad) => {
      const s = document.createElement('script');
      s.src = '/video/sub-tools.js';
      s.onload = () => ok(window.KorraSubTools);
      s.onerror = () => { vSubToolsP = null; bad(new Error('sub_tools_load')); };
      document.head.appendChild(s);
    });
    return vSubToolsP;
  };

  const vLoadWasmPlayer = () => {
    if (window.KorraWasmPlayer) return Promise.resolve(window.KorraWasmPlayer);
    if (vWasmP) return vWasmP;
    vWasmP = new Promise((ok, bad) => {
      const s = document.createElement('script');
      s.src = '/video/wasm-player.js';
      s.onload = () => ok(window.KorraWasmPlayer);
      s.onerror = () => { vWasmP = null; bad(new Error('wasm_player_load')); };
      document.head.appendChild(s);
    });
    return vWasmP;
  };

  const vStartWasm = async (st) => {
    const gen = ++vWasmGen;
    vCl(1);
    vM = 'wasm';
    vO = Math.max(0, st || 0);
    if (vCS !== 'off' && !vSD) vLSb(vCS, vO);
    vH('el', 1);
    vH('canvas', 0);
    vTx('m-mode', 'WASM');
    vH('spinner', 0);
    let mod;
    try { mod = await vLoadWasmPlayer(); }
    catch (_) { vWn(tr('WASM decoder failed to load.', 'Не удалось загрузить WASM-декодер.')); vH('spinner', 1); return; }
    if (gen !== vWasmGen || !vC || !vP) return;
    const v = vP.video || {};
    vWP = mod.create({
      canvas: vCv(),
      url: vSU(vO, false) + (v.codec === 'vc1' || v.codec === 'wmv3' ? '&dmoov=1' : ''),
      startOffset: vO,
      codecName: v.codec || 'mpeg4',
      width: v.width || 0,
      height: v.height || 0,
      hasAudio: !!vCA,
      volume: vVol,
      muted: vMuted,
      rate: vRate,
      onReadyOffset: (xs) => { vO = xs; },
      onSpin: (on) => vH('spinner', !on),
      onPlay: () => { vTx('play', '⏸'); vSC(); },
      onPause: () => { vTx('play', '▶'); vSC(1); vSv(1, 0, 0); },
      onEnd: () => { vTx('play', '▶'); vSv(1, 0, 1); },
      onError: (msg) => { vH('spinner', 1); vWn(tr(`WASM playback error (${msg}).`, `Ошибка WASM-плеерa (${msg}).`)); },
      onTime: (c) => {
        const d = vDur || 0;
        vTx('time', `${vFTm(c)} / ${vFTm(d)}`);
        if (d > 0) {
          G('seek-fill').style.width = Math.min(100, (c / d) * 100) + '%';
          if (vWP) G('seek-buf').style.width = Math.min(100, (vWP.bufferedEnd() / d) * 100) + '%';
        }
        vRS();
        if (!vIsPaused()) vSv(0, 0, 0);
      },
    });
  };

  const vPp = () => {
    if (!vSB || vSB.updating || !vQ.length) return;
    let n = 0, sz = 0;
    while (n < vQ.length && (!n || sz + vQ[n].byteLength <= 2097152)) { sz += vQ[n].byteLength; n++; }
    let c;
    if (n === 1) c = vQ.shift();
    else {
      c = new Uint8Array(sz);
      let o = 0;
      for (let i = 0; i < n; i++) { const x = vQ.shift(); c.set(x, o); o += x.byteLength; }
    }
    vQB = Math.max(0, vQB - c.byteLength);
    try { vSB.appendBuffer(c); }
    catch (er) {
      if (er && er.name === 'QuotaExceededError') {
        vQ.unshift(c); vQB += c.byteLength;
        const e = vEl();
        if (!vSB.updating && e && e.currentTime > 18) try { vSB.remove(0, e.currentTime - 15); } catch (_) {}
        if (!vSB.updating) setTimeout(vPp, 500);
      }
    }
  };

  const vRx = async (st) => {
    vCl(1); vM = 'remux'; vO = Math.max(0, st || 0);
    if (vCS !== 'off' && !vSD) vLSb(vCS, vO);
    vTx('m-mode', tr('Remux', 'Ремукс')); vH('spinner', 0);
    const e = vEl(), MS = vMS();
    const cs = (vP && vP.video && vP.video.codec_string) || 'avc1.640028';
    const acS = vAC(vCA);
    const cMt = vCA && vCA.can_copy && acS && !vCA.external ? `video/mp4; codecs="${cs}, ${acS}"` : '';
    const useAc = !!(cMt && MS && MS.isTypeSupported && MS.isTypeSupported(cMt));
    const mt = useAc ? cMt : `video/mp4; codecs="${cs}${vCA ? ', mp4a.40.2' : ''}"`;
    const u = vSU(vO, useAc);
    if (!(MS && (!MS.isTypeSupported || MS.isTypeSupported(mt)))) { e.src = u; e.play().catch(() => {}); return; }
    const ms = new MS(), ac = new AbortController();
    vU = URL.createObjectURL(ms);
    if (!window.MediaSource && window.ManagedMediaSource) e.disableRemotePlayback = true;
    e.src = vU; vSA = ac;
    ms.addEventListener('sourceopen', async () => {
      let sb, pl = 0;
      try { sb = ms.addSourceBuffer(mt); }
      catch (_) { vCl(1); e.src = u; e.play().catch(() => {}); return; }
      vSB = sb; sb.mode = 'segments';
      sb.addEventListener('updateend', () => {
        if (!sb.updating && e.currentTime > 30 && e.buffered.length && e.buffered.start(0) < e.currentTime - 25) {
          try { sb.remove(0, e.currentTime - 15); return; } catch (_) {}
        }
        if (vQ.length) vPp();
        else if (vEof && ms.readyState === 'open' && !sb.updating) try { ms.endOfStream(); } catch (_) {}
        if (vQB < 4194304) vWk();
        if (!pl) {
          if (e.buffered.length && e.currentTime < e.buffered.start(0)) e.currentTime = e.buffered.start(0);
          if (vBA(e) >= 4 || vEof) { pl = 1; e.play().catch(() => {}); }
        } else if (vRbuf && (vBA(e) >= 8 || vEof)) {
          vRbuf = 0; vH('spinner', 1); e.play().catch(() => {});
        }
      });
      try {
        const r = await fetch(u, { signal: ac.signal, cache: 'no-store' });
        if (!r.ok || !r.body) { vEof = 1; vH('spinner', 1); return; }
        const xs = parseFloat(r.headers.get('X-Video-Start'));
        if (isFinite(xs) && xs >= 0) vO = xs;
        const rd = r.body.getReader();
        vNetB = 0; vNetT = performance.now(); vNetR = 0;
        for (; !ac.signal.aborted;) {
          if (vBA(e) > 60) { await new Promise((x) => setTimeout(x, 200)); continue; }
          if (vQB > 8388608) { await new Promise((x) => { vWkr = x; }); continue; }
          const { done, value } = await rd.read();
          if (done) {
            vEof = 1; if (e.paused && !vRbuf) vNR = 1;
            if (!pl || vRbuf) { pl = 1; vRbuf = 0; vH('spinner', 1); e.play().catch(() => {}); }
            if (!sb.updating && !vQ.length && ms.readyState === 'open') try { ms.endOfStream(); } catch (_) {}
            break;
          }
          if (value && value.byteLength) {
            vNetB += value.byteLength;
            const nw = performance.now(), dt = nw - vNetT;
            if (dt >= 2000) {
              vNetR = (vNetB * 8) / (dt * 1000);
              if (dt >= 8000) { vNetB = 0; vNetT = nw; }
            }
            vQ.push(value); vQB += value.byteLength; vPp();
          }
        }
      } catch (_) {}
      vH('spinner', 1);
    }, { once: 1 });
  };

  const vPS = (st) => {
    vH('warn', 1);
    const e = vEl();
    if (vP.video && vP.video.wasm_legacy) {
      if (vP.ffmpeg_available) vStartWasm(st || 0);
      else { vM = 'ext'; vTx('m-mode', tr('External', 'Внешний')); vWn(tr('FFmpeg unavailable.', 'FFmpeg недоступен.')); }
      return;
    }
    const da = (vP.audio || []).find((a) => a.default) || (vP.audio || [])[0];
    const sm = !vCA || (da && vCA.id === da.id && !vCA.external);
    if (vP.direct_play_possible && sm) {
      vCl(1); vM = 'direct'; vO = 0; vTx('m-mode', tr('Direct Play', 'Прямая'));
      e.src = `/api/video/direct?path=${vE(vC.path)}`;
      if (st > 3) e.addEventListener('loadedmetadata', () => { try { e.currentTime = st; } catch (_) {} }, { once: 1 });
      e.play().catch(() => {});
    } else if (vP.ffmpeg_available) vRx(st || 0);
    else { vM = 'ext'; vTx('m-mode', tr('External', 'Внешний')); vWn(tr('FFmpeg unavailable.', 'FFmpeg недоступен.')); }
    if (vM !== 'remux' && vCS !== 'off' && !vSD) vLSb(vCS, st || 0);
  };

  const vSk = (tg) => {
    const e = vEl();
    const d = vDur || (vM !== 'wasm' && e && isFinite(e.duration) ? e.duration : 0);
    const t = Math.max(0, d > 1 ? Math.min(tg, d - 1) : tg);
    if (vM === 'direct') { try { e.currentTime = t; } catch (_) {} vSv(1, 0, 0); }
    else if (vM === 'remux') {
      vTx('time', `${vFTm(t)} / ${vFTm(d)}`);
      if (d > 0) G('seek-fill').style.width = Math.min(100, (t / d) * 100) + '%';
      vH('spinner', 0);
      clearTimeout(vST); vST = setTimeout(() => { vRx(t); vSv(1, 0, 0); }, 180);
    } else if (vM === 'wasm') {
      vTx('time', `${vFTm(t)} / ${vFTm(d)}`);
      if (d > 0) G('seek-fill').style.width = Math.min(100, (t / d) * 100) + '%';
      vH('spinner', 0);
      clearTimeout(vST); vST = setTimeout(() => { vStartWasm(t); vSv(1, 0, 0); }, 180);
    }
  };

  const vRP = (pos) => {
    const p = G('resume-pill'), b = vMk('button', 'btn sm ghost', tr('↺ Start', '↺ Сначала'));
    p.textContent = ''; b.type = 'button';
    b.onclick = () => { vH('resume-pill', 1); vSv(1, 0, 1); vSk(0); };
    p.append(vMk('span', '', `${tr('From', 'С')} ${vFTm(pos)}`), b);
    vH('resume-pill', 0);
    setTimeout(() => vH('resume-pill', 1), 8000);
  };

  const vEx = async (k) => {
    vH('ext-menu', 1);
    if (!vC) return;
    if (!vTok || vTok.p !== vC.path) {
      const r = await vPs('token', { path: vC.path });
      if (!r || !r.ok) return toast(tr('Token error', 'Ошибка токена'), 'err');
      vTok = { p: vC.path, u: location.origin + r.url, m: location.origin + r.m3u_url };
    }
    const u = vTok.u;
    if (k === 'm3u') location.href = vTok.m;
    else if (k === 'vlc') location.href = 'vlc://' + u;
    else if (k === 'iina') location.href = 'iina://weblink?url=' + vE(u);
    else if (k === 'infuse') location.href = 'infuse://x-callback-url/play?url=' + vE(u);
    else try { await navigator.clipboard.writeText(u); toast(tr('Copied', 'Скопировано')); } catch (_) { prompt('URL', u); }
  };

  const vRefreshProbeSubs = async (selectSubId, resetOff) => {
    if (!vC) return null;
    const p = await api(`/api/video/probe?path=${vE(vC.path)}`);
    if (!p || !p.ok) return null;
    vP = p;
    vPopulateSubs(p.subtitles, selectSubId || vCS);
    if (resetOff) vSetSO(0, 0, 1, 1);
    if (selectSubId && selectSubId !== 'off') await vLSb(selectSubId, vET());
    vSv(1, 0, 0);
    return p;
  };

  const vOp = async (it) => {
    vCl(0); vC = it; vP = vTok = null; vFT = vRO = vSD = 0; vCS = 'off'; vCues = []; vDur = +it.dur || 0;
    vResetBar(vDur);
    vSetSO(0, 0, 1, 1);
    vTx('m-title', it.name || it.path);
    vTx('m-meta', fmtBytes(it.size || 0));
    vTx('m-mode', '…');
    vH('warn', 1); vH('resume-pill', 1); vH('modal', 0); vH('spinner', 0);
    const ix = vI.findIndex((x) => x.path === it.path);
    G('prev').disabled = ix <= 0;
    G('next').disabled = ix < 0 || ix >= vI.length - 1;
    const p = await api(`/api/video/probe?path=${vE(it.path)}`);
    if (!vC || vC.path !== it.path) return;
    vH('spinner', 1);
    if (!p || !p.ok) return vWn(tr('Probe failed.', 'Ошибка анализа.'));
    vP = p;
    vDur = +p.duration || +it.dur || 0;
    vResetBar(vDur);
    if (p.sub_style && typeof p.sub_style === 'object') { Object.assign(vSS, vSDf, p.sub_style); vSaveSS(1); }
    const v = p.video || {}, as = G('aud-sel');
    const ao = (t, vl, ds) => { const o = vMk('option', '', t); o.value = vl; if (ds) o.disabled = 1; return o; };
    vTx('m-meta', [v.height ? v.height + 'p' : '', v.codec ? v.codec.toUpperCase() : '', v.bit_depth >= 10 ? '10-bit' : '', fmtBytes(p.size || 0)].filter(Boolean).join(' · '));
    as.textContent = '';
    (p.audio || []).forEach((a) => as.appendChild(ao([a.title || a.lang || a.codec.toUpperCase(), a.channels ? a.channels + 'ch' : '', a.external ? tr('ext', 'внеш.') : ''].filter(Boolean).join(' · ') || a.id, a.id)));
    const rA = p.resume && p.resume.aud;
    vCA = (rA && (p.audio || []).find((a) => a.id === rA)) || (p.audio || []).find((a) => a.default) || (p.audio || [])[0] || null;
    if (vCA) as.value = vCA.id;
    vH('aud-sel', !(p.audio && p.audio.length));
    vPopulateSubs(p.subtitles, p.resume && p.resume.sub);
    vSetSO((p.resume && isFinite(+p.resume.sub_off)) ? +p.resume.sub_off : 0, 0, 1, 1);
    const cs = G('chap-sel'), cw = G('seek-chaps'), chs = p.chapters || [];
    cs.textContent = cw.textContent = '';
    vH('chap-sel', !chs.length);
    if (chs.length) {
      cs.appendChild(ao(tr('Chapters', 'Главы'), ''));
      chs.forEach((c) => {
        cs.appendChild(ao(`${vFTm(c.start)} ${c.title || ''}`, '' + c.start));
        if (vDur > 0) { const m = vMk('div'); m.style.left = Math.min(100, (c.start / vDur) * 100) + '%'; cw.appendChild(m); }
      });
    }
    const rp = (p.resume && +p.resume.pos > 3 && (!vDur || +p.resume.pos < vDur * 0.97)) ? +p.resume.pos : 0;
    const cp = vCp(p);
    const go = () => { vPS(rp); if (rp > 3 && !vRO) { vRO = 1; vRP(rp); } };
    if (!cp.ok && !vFT) {
      vTx('m-mode', tr('External', 'Внешний'));
      vWn(cp.w);
      G('try-anyway').onclick = () => { vFT = 1; go(); };
      return;
    }
    go();
  };

  const vCr = (d, q, statText) => {
    const el = G('crumbs'); el.textContent = '';
    const parts = (d || '').split('/').filter(Boolean);
    if (!q && !parts.length && !statText) { el.classList.add('hidden'); return; }
    el.classList.remove('hidden');
    if (q) {
      const b = vMk('button', 'books-crumb-btn', tr('✕ Clear', '✕ Сброс'));
      b.type = 'button'; b.onclick = () => { G('search').value = ''; vLD(vD); };
      el.append(vMk('span', 'muted', tr('Search', 'Поиск')), b);
      if (statText) el.appendChild(vMk('span', 'vid-stat-pill', statText));
      return;
    }
    if (parts.length) {
      const up = vMk('button', 'btn ghost sm', '← ' + tr('Back', 'Назад'));
      up.type = 'button'; up.onclick = () => vLD(parts.slice(0, -1).join('/'));
      el.appendChild(up);
      let ac = '';
      parts.forEach((s, i) => {
        ac = ac ? ac + '/' + s : s;
        if (i) el.appendChild(vMk('span', 'muted', '/'));
        const p = ac, b = vMk('button', 'books-crumb-btn', s);
        b.type = 'button'; b.onclick = () => vLD(p);
        el.appendChild(b);
      });
    } else {
      el.appendChild(vMk('span', 'muted', tr('Library', 'Библиотека')));
    }
    if (statText) el.appendChild(vMk('span', 'vid-stat-pill', statText));
  };

  const vDel = async (it, isDir) => {
    if (!it || !it.path) return;
    const m = vParseMeta(it.name, isDir);
    const extra = isDir
      ? `${it.video_count || 0} ${tr('videos', 'видео')}, ${fmtBytes(it.size || 0)}`
      : fmtBytes(it.size || 0);
    const msg = isDir
      ? tr(
          `Move folder "${m.title}" (${it.path}, ${extra}) to Trash?`,
          `Переместить папку "${m.title}" (${it.path}, ${extra}) в корзину?`
        )
      : tr(
          `Move video "${it.name}" (${extra}) to Trash?`,
          `Переместить видео "${it.name}" (${extra}) в корзину?`
        );
    if (!confirm(msg)) return;
    const r = await vPs('delete', { path: it.path, kind: isDir ? 'folder' : 'file' });
    if (!r || !r.ok) {
      toast(tr('Delete failed: ', 'Ошибка удаления: ') + ((r && r.error) || 'error'), 'err');
      return;
    }
    if (vC && vC.path && (vC.path === it.path || (isDir && vC.path.startsWith(it.path + '/')))) {
      stop(0);
    }
    if (ctx.refreshTrash) ctx.refreshTrash();
    toast(tr('Moved to Trash', 'Перемещено в корзину'), 'ok');
    vLD(vD);
  };

  const vRender = (r) => {
    if (!r || !r.ok) return;
    const q = (G('search').value || '').trim();
    vH('remux-badge', !r.remux_active);
    const folders = vSortArr(r.folders || []);
    const items = vSortArr(r.items || []);
    vI = items;
    const totBytes = folders.reduce((s, f) => s + (f.size || 0), 0) + items.reduce((s, x) => s + (x.size || 0), 0);
    const statsParts = [];
    if (folders.length) statsParts.push(`${folders.length} ${tr('folders', 'папок')}`);
    if (items.length) statsParts.push(`${items.length} ${tr('videos', 'видео')}`);
    if (totBytes > 0) statsParts.push(fmtBytes(totBytes));
    vCr(vD, q, statsParts.join(' · '));

    const cr = G('cont-row'), cw = r.continue_watching && r.continue_watching.length && !q;
    cr.textContent = ''; vH('cont-wrap', !cw);
    if (cw) r.continue_watching.forEach((it) => {
      const m = vParseMeta(it.name, false);
      const pct = it.dur > 0 ? Math.min(100, Math.round((it.pos / it.dur) * 100)) : 10;
      const fld = it.path && it.path.includes('/') ? it.path.slice(0, it.path.lastIndexOf('/')) : '';
      const c = vMk('div', 'vid-card');
      c.style.setProperty('--vh', String(m.hue));
      c.onclick = () => vOp(it);
      const x = vMk('button', 'vid-card-x', '×');
      x.type = 'button';
      x.title = tr('Remove from Continue Watching', 'Убрать из «Продолжить»');
      x.onclick = (ev) => { ev.stopPropagation(); vPs('state', { path: it.path, pos: 0, dur: it.dur || 0 }).then(() => vLD(vD)); };
      const ttl = vMk('div', 'vid-card-t', m.title + (m.year ? ` (${m.year})` : ''));
      ttl.title = it.name;
      const br = vMk('div', 'vid-prog'), bf = vMk('div');
      bf.style.width = pct + '%';
      br.appendChild(bf);
      const ft = vMk('div', 'vid-card-foot');
      ft.append(vMk('span', '', vFTm(it.pos) + (it.dur > 0 ? ' / ' + vFTm(it.dur) : '')), vMk('span', '', it.dur > 0 ? pct + '%' : ''));
      c.append(ttl, x);
      if (fld || m.ep) c.appendChild(vMk('div', 'vid-card-sub', [m.ep, fld].filter(Boolean).join(' · ')));
      c.append(br, ft);
      cr.appendChild(c);
    });

    const fh = G('f-hdr');
    if (fh) {
      fh.textContent = '';
      fh.classList.toggle('hidden', !folders.length);
      if (folders.length) {
        const fb = folders.reduce((s, f) => s + (f.size || 0), 0);
        fh.append(vMk('span', '', `${tr('Folders', 'Папки')} · ${folders.length}`), vMk('span', 'vid-sec-s', fb > 0 ? fmtBytes(fb) : ''));
      }
    }
    const fd = G('folders'); fd.textContent = '';
    folders.forEach((f) => {
      const m = vParseMeta(f.name, true);
      const c = vMk('div', 'vid-fcard');
      c.onclick = () => vLD(f.path);
      const po = vMk('div', 'vid-fposter' + (f.poster ? ' has-img' : ''));
      po.style.setProperty('--vh', String(m.hue));
      if (f.poster) {
        po.appendChild(Object.assign(vMk('img'), { loading: 'lazy', alt: m.title, src: `/api/video/poster?path=${vE(f.poster)}` }));
      } else {
        const art = vMk('div', 'vid-art');
        art.append(vMk('div', 'vid-art-mono', m.mono), vMk('div', 'vid-art-sub', m.res || m.source || m.title));
        po.appendChild(art);
      }
      po.appendChild(vMk('span', 'vid-fbadge', `${f.video_count} ${tr('vid.', 'видео')}`));
      if (m.year) po.appendChild(vMk('span', 'vid-fyr', m.year));

      const fm = vMk('div', 'vid-fmeta');
      const fn = vMk('div', 'vid-fname', m.title); fn.title = f.name;
      fm.appendChild(fn);
      if (m.title.toLowerCase() !== f.name.toLowerCase()) {
        const rw = vMk('div', 'vid-raw', f.name); rw.title = f.name;
        fm.appendChild(rw);
      }
      const ft = vMk('div', 'vid-foot');
      ft.appendChild(vMk('span', '', f.size > 0 ? fmtBytes(f.size) : `${f.video_count} ${tr('vid.', 'видео')}`));
      const del = vMk('button', 'vid-del', '×');
      del.type = 'button'; del.title = tr('Delete folder', 'Удалить папку');
      del.onclick = (ev) => { ev.stopPropagation(); vDel(f, true); };
      ft.appendChild(del);
      fm.appendChild(ft);
      c.append(po, fm); fd.appendChild(c);
    });

    const ih = G('i-hdr');
    if (ih) {
      ih.textContent = '';
      ih.classList.toggle('hidden', !items.length);
      if (items.length) {
        const ib = items.reduce((s, x) => s + (x.size || 0), 0);
        ih.append(vMk('span', '', `${tr('Videos', 'Видео')} · ${items.length}`), vMk('span', 'vid-sec-s', ib > 0 ? fmtBytes(ib) : ''));
      }
    }
    const ls = G('list'); ls.textContent = '';
    ls.classList.toggle('vid-grid', vView === 'grid');
    if (G('v-grid')) G('v-grid').classList.toggle('active', vView === 'grid');
    if (G('v-list')) G('v-list').classList.toggle('active', vView === 'list');

    items.forEach((it) => {
      const m = vParseMeta(it.name, false);
      const badges = vBadgesFor(m, it.bdmv);
      const pct = it.pos > 3 && it.dur > 0 ? Math.min(100, Math.round((it.pos / it.dur) * 100)) : 0;
      const canDel = !it.bdmv;
      if (vView === 'grid') {
        const c = vMk('div', 'vid-gcard');
        c.onclick = () => vOp(it);
        const th = vMk('div', 'vid-gthumb');
        th.style.setProperty('--vh', String(m.hue));
        const art = vMk('div', 'vid-art');
        art.append(vMk('div', 'vid-art-mono', m.ep || m.year || m.mono), vMk('div', 'vid-art-sub', m.title));
        const bars = vMk('div', 'vid-gbars');
        badges.slice(0, 4).forEach(([tx, cl]) => bars.appendChild(vTagEl(tx, cl)));
        th.append(art, bars, vMk('div', 'vid-gplay', '▶'));
        if (pct > 0) {
          const gp = vMk('div', 'vid-gprog'), gf = vMk('div');
          gf.style.width = pct + '%'; gp.appendChild(gf); th.appendChild(gp);
        }
        const bd = vMk('div', 'vid-gbody');
        const nm = vMk('div', 'vid-fname', m.title + (m.year ? ` (${m.year})` : ''));
        nm.title = it.name;
        bd.appendChild(nm);
        if (m.title.toLowerCase() !== it.name.toLowerCase()) {
          const rw = vMk('div', 'vid-raw', it.name); rw.title = it.name;
          bd.appendChild(rw);
        }
        const ft = vMk('div', 'vid-foot');
        ft.appendChild(vMk('span', '', fmtBytes(it.size || 0) + (it.pos > 3 ? ` · ${vFTm(it.pos)}` : '')));
        if (canDel) {
          const del = vMk('button', 'vid-del', '×');
          del.type = 'button'; del.title = tr('Delete video', 'Удалить видео');
          del.onclick = (ev) => { ev.stopPropagation(); vDel(it, false); };
          ft.appendChild(del);
        }
        bd.appendChild(ft);
        c.append(th, bd); ls.appendChild(c);
      } else {
        const rw = vMk('div', 'vid-row'), mn = vMk('div', 'vid-row-main');
        rw.onclick = () => vOp(it);
        const top = vMk('div', 'vid-row-top');
        const nm = vMk('span', 'vid-row-name', m.title + (m.year ? ` (${m.year})` : ''));
        nm.title = it.name;
        top.appendChild(nm);
        badges.slice(0, 5).forEach(([tx, cl]) => top.appendChild(vTagEl(tx, cl)));
        mn.appendChild(top);
        if (m.title.toLowerCase() !== it.name.toLowerCase()) {
          const sub = vMk('div', 'vid-raw', it.name + (it.pos > 3 ? ` · ${vFTm(it.pos)}` : ''));
          sub.title = it.name;
          mn.appendChild(sub);
        } else if (it.pos > 3) {
          mn.appendChild(vMk('div', 'vid-raw', vFTm(it.pos) + (it.dur > 0 ? ' / ' + vFTm(it.dur) : '')));
        }
        if (pct > 0) {
          const br = vMk('div', 'vid-prog'), bf = vMk('div');
          br.style.maxWidth = '200px'; bf.style.width = pct + '%';
          br.appendChild(bf); mn.appendChild(br);
        }
        const meta = vMk('div', 'vid-row-meta');
        meta.appendChild(vMk('span', 'vid-row-sz', fmtBytes(it.size || 0)));
        if (canDel) {
          const del = vMk('button', 'vid-del', '×');
          del.type = 'button'; del.title = tr('Delete video', 'Удалить видео');
          del.onclick = (ev) => { ev.stopPropagation(); vDel(it, false); };
          meta.appendChild(del);
        }
        rw.append(vMk('div', 'vid-play-ico', it.bdmv ? '💿' : '▶'), mn, meta);
        ls.appendChild(rw);
      }
    });
    vH('empty', folders.length || items.length);
  };

  const vLD = async (dir) => {
    const q = (G('search').value || '').trim();
    if (!q) vD = dir || '';
    const r = await api(`/api/video/list?dir=${vE(vD)}&q=${vE(q)}`);
    if (!r || !r.ok) return;
    vLast = r;
    vRender(r);
  };

  const getBridge = () => ({
    $, api, tr, toast, fmtBytes, vMk, vE, vFTm,
    getVideo: () => vC,
    getProbe: () => vP,
    getAudio: () => vCA,
    getSubId: () => vCS,
    getSubObj: () => (vP && vCS && vCS !== 'off') ? (vP.subtitles || []).find((x) => x.id === vCS) : null,
    getCues: () => vCues,
    getDur: () => vDur,
    getSubOff: () => vSO,
    setSubOff: (v, osd, scale) => vSetSO(v, osd, 0, scale),
    refreshSubs: vRefreshProbeSubs,
    keepCtrl: () => vSC(1),
    releaseCtrl: () => vSC(),
    stage: () => G('stage'),
    subPop: () => G('sub-pop'),
  });

  const init = () => {
    if (!vIn) {
      vIn = 1;
      const e = vEl(), cv = vCv(), sw = G('seek-wrap'), tp = G('seek-tip');
      const on = (i, ev, f) => G(i).addEventListener(ev, f);
      const D = document;
      const fOf = (ev) => { const r = sw.getBoundingClientRect(); return Math.max(0, Math.min(1, (ev.clientX - r.left) / r.width)); };
      const bl = (ev) => { ev.target.blur(); vSC(); };
      const togglePlay = () => {
        if (vM === 'wasm' && vWP) { vWP.isPaused() ? vWP.play() : vWP.pause(); return; }
        if (vM === 'remux' && vRbuf) { vRbuf = 0; vH('spinner', 1); vTx('play', '▶'); vSC(1); return; }
        vNR ? vRx(vET()) : (e.paused ? e.play().catch(() => {}) : e.pause());
      };
      const clickStage = () => {
        const ol = G('ol-modal');
        if (ol && !ol.classList.contains('hidden')) { ol.classList.add('hidden'); vSC(); return; }
        if (!G('sub-pop').classList.contains('hidden')) { vH('sub-pop', 1); vRS(); vSC(); return; }
        togglePlay(); vSC();
      };
      vSyncSP(); vSetSO(0, 0, 1);
      $('btn-vid-refresh').onclick = () => vLD(vD);
      G('search').oninput = () => { clearTimeout(vSchT); vSchT = setTimeout(() => vLD(vD), 250); };
      if (G('sort')) {
        G('sort').value = vSort;
        G('sort').options[0].textContent = tr('Name', 'Имя');
        G('sort').options[1].textContent = tr('Newest', 'Новые');
        G('sort').options[2].textContent = tr('Size', 'Размер');
        G('sort').onchange = (ev) => {
          vSort = ev.target.value;
          try { localStorage.setItem('korra_vid_sort', vSort); } catch (_) {}
          if (vLast) vRender(vLast);
        };
      }
      if (G('v-grid')) G('v-grid').onclick = () => {
        vView = 'grid';
        try { localStorage.setItem('korra_vid_view', vView); } catch (_) {}
        if (vLast) vRender(vLast);
      };
      if (G('v-list')) G('v-list').onclick = () => {
        vView = 'list';
        try { localStorage.setItem('korra_vid_view', vView); } catch (_) {}
        if (vLast) vRender(vLast);
      };
      G('close').onclick = () => stop(1);
      G('prev').onclick = () => { const i = vI.findIndex((x) => vC && x.path === vC.path); if (i > 0) vOp(vI[i - 1]); };
      G('next').onclick = () => { const i = vI.findIndex((x) => vC && x.path === vC.path); if (i >= 0 && i < vI.length - 1) vOp(vI[i + 1]); };
      G('ext-btn').onclick = () => G('ext-menu').classList.toggle('hidden');
      D.querySelectorAll('[data-ve]').forEach((b) => { b.onclick = () => vEx(b.dataset.ve); });
      G('play').onclick = togglePlay;
      e.onclick = clickStage; e.ondblclick = () => G('fs').click();
      cv.onclick = clickStage; cv.ondblclick = () => G('fs').click();
      G('rw').onclick = () => vSk(vET() - 10);
      G('ff').onclick = () => vSk(vET() + 10);
      G('mute').onclick = () => {
        vMuted = !vMuted; e.muted = vMuted;
        if (vWP) vWP.setMuted(vMuted);
        vTx('mute', vMuted ? '🔇' : '🔊');
      };
      G('vol').oninput = (ev) => {
        vVol = +ev.target.value; vMuted = !vVol;
        e.volume = vVol; e.muted = vMuted;
        if (vWP) { vWP.setVolume(vVol); vWP.setMuted(vMuted); }
        vTx('mute', vMuted ? '🔇' : '🔊');
      };
      G('spd').onchange = (ev) => {
        vRate = +ev.target.value || 1; e.playbackRate = vRate;
        if (vWP) vWP.setRate(vRate);
        bl(ev);
      };
      G('aud-sel').onchange = (ev) => {
        const a = (vP && vP.audio || []).find((x) => x.id === ev.target.value);
        if (a) { vCA = a; vPS(vET()); vSv(1, 0, 0); }
        bl(ev);
      };
      G('sub-sel').onchange = (ev) => { if (vSSc !== 1) vSetSO(vSO, 0, 1, 1); vLSb(ev.target.value); vSv(1, 0, 0); bl(ev); };
      G('sub-ol').onclick = () => {
        vLoadSubTools().then((m) => m && m.openOnline(getBridge())).catch(() => toast(tr('Online subs load failed', 'Ошибка загрузки модуля субтитров'), 'err'));
      };
      G('sub-cfg').onclick = () => {
        vLFnt();
        G('sub-pop').classList.toggle('hidden');
        vSyncSP(); vRS(); vSC();
        if (!G('sub-pop').classList.contains('hidden')) {
          vLoadSubTools().then((m) => m && m.attachSyncUI(getBridge())).catch(() => {});
        }
      };
      G('sc-x').onclick = () => { vH('sub-pop', 1); vRS(); vSC(); };
      G('sc-rst').onclick = () => { Object.assign(vSS, vSDf); vSaveSS(); vSetSO(0, 0, 0, 1); };
      D.querySelectorAll('[data-vso]').forEach((b) => { b.onclick = () => { const v = +b.dataset.vso; vSetSO(v === 0 ? 0 : vSO + v, 1, 0, v === 0 ? 1 : undefined); }; });
      G('sc-or').oninput = (ev) => vSetSO(+ev.target.value, 0);
      G('sc-sz').oninput = (ev) => { vSS.sz = +ev.target.value; vSaveSS(); };
      G('sc-fn').onchange = (ev) => { vSS.f = vFnt[ev.target.value] ? ev.target.value : 'sans'; if (vSS.f !== 'sans') vLFnt(); vSaveSS(); bl(ev); };
      G('sc-pos').oninput = (ev) => { vSS.pos = +ev.target.value; vSaveSS(); };
      G('sc-col').oninput = (ev) => { vSS.col = ev.target.value; vSaveSS(); };
      D.querySelectorAll('[data-vsc]').forEach((b) => { b.onclick = () => { vSS.col = b.dataset.vsc; vSaveSS(); }; });
      G('sc-ow').oninput = (ev) => { vSS.ow = +ev.target.value; vSaveSS(); };
      G('sc-oc').oninput = (ev) => { vSS.oc = ev.target.value; vSaveSS(); };
      G('sc-bo').oninput = (ev) => { vSS.bo = +ev.target.value; vSaveSS(); };
      G('sc-bc').oninput = (ev) => { vSS.bc = ev.target.value; if (!vSS.bo) vSS.bo = 65; vSaveSS(); };
      G('sc-pad').oninput = (ev) => { vSS.pad = +ev.target.value; vSaveSS(); };
      G('sc-b').oninput = (ev) => { vSS.b = ev.target.checked ? 1 : 0; vSaveSS(); };
      G('chap-sel').onchange = (ev) => { if (ev.target.value !== '') { vSk(+ev.target.value); ev.target.value = ''; } bl(ev); };
      G('fs').onclick = () => { const st = G('stage'); D.fullscreenElement ? D.exitFullscreen().catch(() => {}) : st.requestFullscreen && st.requestFullscreen().catch(() => {}); };
      ['mousemove', 'pointerdown', 'touchstart'].forEach((ev) => on('stage', ev, () => vSC()));
      on('ctrl', 'mouseleave', () => vSC());
      sw.onmousemove = (ev) => { if (vDur > 0) { const f = fOf(ev); tp.textContent = vFTm(f * vDur); tp.style.left = f * 100 + '%'; vH('seek-tip', 0); } };
      sw.onmouseleave = () => vH('seek-tip', 1);
      sw.onclick = (ev) => { if (vDur > 0) vSk(fOf(ev) * vDur); };
      on('el', 'play', () => { vTx('play', '⏸'); vSC(); });
      on('el', 'pause', () => { if (vRbuf) return; vTx('play', '▶'); vSC(1); vSv(1, 0, 0); });
      on('el', 'waiting', () => {
        if (vM === 'remux') {
          const b = e.buffered, t = e.currentTime;
          for (let i = 0; i < b.length; i++) if (b.start(i) > t + 0.005 && b.start(i) <= t + 0.8) { e.currentTime = b.start(i) + 0.01; return; }
          if (!vEof && !e.paused && vBA(e) < 0.8) {
            vRbuf = 1; e.pause(); vH('spinner', 0);
            const nw = Date.now();
            if (nw - vRbufT > 45000) { vRbufT = nw; vRbufN = 1; } else vRbufN++;
            if (vRbufN >= 2 && !vSlowW && vNetR > 0.1 && vC && vC.size > 0 && vDur > 10) {
              const vidMbps = (vC.size * 8) / (vDur * 1e6);
              if (vNetR < vidMbps * 0.92) {
                vSlowW = 1;
                const isTun = /\.(ts\.net|trycloudflare\.com)$/i.test(location.hostname);
                toast(tr(
                  `Slow link (${vNetR.toFixed(1)} < ${vidMbps.toFixed(1)} Mbps)${isTun ? ' via remote tunnel — open https://korraos.local on home Wi-Fi or use Tailscale IP' : ''}`,
                  `Медленный канал (${vNetR.toFixed(1)} < ${vidMbps.toFixed(1)} Мбит/с)${isTun ? ' через внешний туннель — дома откройте https://korraos.local или Tailscale IP' : ''}`
                ), 'err');
              }
            }
            return;
          }
        }
        vH('spinner', 0);
      });
      on('el', 'playing', () => { vRbuf = 0; vH('spinner', 1); vSC(); });
      on('el', 'canplay', () => vH('spinner', 1));
      on('el', 'ended', () => vSv(1, 0, 1));
      on('el', 'error', () => { if (vC && vM !== 'wasm') { vH('spinner', 1); vWn(tr('Playback error.', 'Ошибка воспроизведения.')); } });
      on('el', 'timeupdate', () => {
        if (vM === 'wasm') return;
        if (!e.paused && e.readyState >= 3) vH('spinner', 1);
        const c = vET(), d = vDur || (isFinite(e.duration) ? e.duration : 0);
        if (d > vDur && vM === 'direct') vDur = d;
        vTx('time', `${vFTm(c)} / ${vFTm(d)}`);
        if (d > 0) {
          G('seek-fill').style.width = Math.min(100, (c / d) * 100) + '%';
          if (e.buffered.length) G('seek-buf').style.width = Math.min(100, (((vM === 'remux' ? vO : 0) + e.buffered.end(e.buffered.length - 1)) / d) * 100) + '%';
        }
        vRS();
        if (!e.paused) vSv(0, 0, 0);
      });
      D.addEventListener('keydown', (ev) => {
        if (G('modal').classList.contains('hidden')) return;
        const k = ev.key;
        if (k === 'Escape') {
          const ol = G('ol-modal');
          if (ol && !ol.classList.contains('hidden')) { ol.classList.add('hidden'); vSC(); return; }
          if (!G('sub-pop').classList.contains('hidden')) { vH('sub-pop', 1); vRS(); vSC(); }
          else stop(1);
          return;
        }
        if (ev.target && /^(INPUT|TEXTAREA|SELECT)$/.test(ev.target.tagName)) return;
        vSC();
        if (k === ' ' || k === 'k') { ev.preventDefault(); togglePlay(); }
        else if (k === 'ArrowLeft') vSk(vET() - 10);
        else if (k === 'ArrowRight') vSk(vET() + 10);
        else if (k === 'f') G('fs').click();
        else if (k === 'm') G('mute').click();
        else if (k === 'g' || k === 'G' || k === '[') vSetSO(vSO - (ev.shiftKey ? 0.5 : 0.1), 1);
        else if (k === 'h' || k === 'H' || k === ']') vSetSO(vSO + (ev.shiftKey ? 0.5 : 0.1), 1);
      });
      window.addEventListener('beforeunload', () => {
        if (vC) { vSv(1, 1, 0); try { navigator.sendBeacon && navigator.sendBeacon('/api/video/stop'); } catch (_) {} }
      });
    }
    vLD(vD);
  };

  window.__korraVideo = { init, stop, parseMeta: vParseMeta };
})();
