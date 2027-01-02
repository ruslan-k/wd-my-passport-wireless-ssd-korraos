/* Online Subtitles modal (OpenSubtitles.com REST API v1 + Stremio v3 fallback)
 * and Multi-Point Auto-Sync UI (Native C VAD on WD + optional browser TinyASR WASM). */
'use strict';

window.KorraSubTools = (() => {
  const ASR_PACKS = [
    ['en-ru-uk', 'EN / RU / UK'],
    ['fr-de', 'FR / DE'],
    ['en-es-it-pt', 'EN / ES / IT / PT'],
    ['pl-cs-sk', 'PL / CS / SK'],
    ['ja', 'Japanese'],
    ['ko', 'Korean'],
    ['zh', 'Chinese'],
    ['tr-az', 'TR / AZ'],
    ['ka-hy', 'KA / HY'],
  ];

  const PACK_LANGS = {
    'en-ru-uk': ['ru', 'en', 'uk'],
    'en-es-it-pt': ['es', 'it', 'pt', 'en'],
    'fr-de': ['fr', 'de'],
    'pl-cs-sk': ['pl', 'cs', 'sk'],
    'ja': ['ja'], 'ko': ['ko'], 'zh': ['zh-Hans', 'zh-Hant'],
    'tr-az': ['tr', 'az'], 'ka-hy': ['ka', 'hy'],
  };

  const LANG_MAP = {
    rus: 'ru', ru: 'ru', eng: 'en', en: 'en', ukr: 'uk', uk: 'uk',
    spa: 'es', es: 'es', ita: 'it', it: 'it', por: 'pt', pt: 'pt',
    fra: 'fr', fre: 'fr', fr: 'fr', deu: 'de', ger: 'de', de: 'de',
    pol: 'pl', pl: 'pl', ces: 'cs', cze: 'cs', cs: 'cs', slk: 'sk', slo: 'sk', sk: 'sk',
    jpn: 'ja', ja: 'ja', kor: 'ko', ko: 'ko', zho: 'zh-Hans', chi: 'zh-Hans', zh: 'zh-Hans',
    tur: 'tr', tr: 'tr', aze: 'az', az: 'az', kat: 'ka', geo: 'ka', ka: 'ka', hye: 'hy', arm: 'hy', hy: 'hy',
  };

  function mapLangCode(raw, allowed) {
    const t = String(raw || '').toLowerCase();
    const toks = t.split(/[^a-z]+/).filter(Boolean);
    for (const tk of toks) {
      const m = LANG_MAP[tk];
      if (m && allowed.includes(m)) return m;
    }
    return '';
  }

  function guessSpokenLang(pack, aud, sub, cues) {
    const allowed = PACK_LANGS[pack] || ['en'];
    const fromAud = aud && mapLangCode((aud.lang || '') + ' ' + (aud.title || ''), allowed);
    if (fromAud) return fromAud;
    const fromSub = sub && mapLangCode((sub.lang || '') + ' ' + (sub.external || ''), allowed);
    if (fromSub) return fromSub;
    const sample = (cues || []).slice(0, 20).map((c) => c.t || '').join(' ');
    if (/[їєіґЇЄІҐ]/.test(sample) && allowed.includes('uk')) return 'uk';
    if (/[а-яёА-ЯЁ]/.test(sample) && allowed.includes('ru')) return 'ru';
    if (/[\u3040-\u30ff]/.test(sample) && allowed.includes('ja')) return 'ja';
    if (/[\uac00-\ud7af]/.test(sample) && allowed.includes('ko')) return 'ko';
    if (/[\u4e00-\u9fff]/.test(sample) && allowed.includes('zh-Hans')) return 'zh-Hans';
    if (/[\u10a0-\u10ff]/.test(sample) && allowed.includes('ka')) return 'ka';
    return allowed[0];
  }

  let olModal = null;
  let syncBox = null;
  let asrPollT = null;
  let lastSyncRes = null;
  let lastSyncKey = '';

  function guessPackFromSub(sub) {
    const t = ((sub && (sub.lang || sub.title || sub.external)) || '').toLowerCase();
    if (/(^|[^a-z])(ja|jpn|jap)([^a-z]|$)/.test(t)) return 'ja';
    if (/(^|[^a-z])(ko|kor)([^a-z]|$)/.test(t)) return 'ko';
    if (/(^|[^a-z])(zh|chi|zho)([^a-z]|$)/.test(t)) return 'zh';
    if (/(^|[^a-z])(fr|fre|fra|de|ger|deu)([^a-z]|$)/.test(t)) return 'fr-de';
    if (/(^|[^a-z])(es|spa|it|ita|pt|por)([^a-z]|$)/.test(t)) return 'en-es-it-pt';
    if (/(^|[^a-z])(pl|pol|cs|cze|ces|sk|slo)([^a-z]|$)/.test(t)) return 'pl-cs-sk';
    if (/(^|[^a-z])(tr|tur|az|aze)([^a-z]|$)/.test(t)) return 'tr-az';
    if (/(^|[^a-z])(ka|kat|geo|hy|arm)([^a-z]|$)/.test(t)) return 'ka-hy';
    return 'en-ru-uk';
  }

  function cleanTitleGuess(name) {
    let s = (name || '').replace(/\.[^.]+$/, '').replace(/[._]+/g, ' ');
    s = s.replace(/\[[^\]]*\]|\([^)]*\)/g, ' ');
    s = s.replace(/\b(S\d{1,2}E\d{1,3}|\d{1,2}x\d{2}|2160p|1080p|720p|480p|576p|BDRip|BRRip|DVDRip|WEBRip|WEB-DL|x264|x265|HEVC|XviD|DivX|AC3|DTS|FLAC|AAC|10bit|HDR|REMUX).*$/i, '');
    return s.replace(/\s+/g, ' ').trim();
  }

  function detectSE(name) {
    const m = (name || '').match(/\bS(\d{1,2})E(\d{1,3})\b|\b(\d{1,2})x(\d{2})\b/i);
    if (!m) return { s: '', e: '' };
    return { s: m[1] || m[3] || '', e: m[2] || m[4] || '' };
  }

  function loadTinyAsrScript() {
    if (window.KorraTinyAsrSync) return Promise.resolve(window.KorraTinyAsrSync);
    return new Promise((ok, bad) => {
      const s = document.createElement('script');
      s.src = '/video/tinyasr-sync.js';
      s.onload = () => ok(window.KorraTinyAsrSync);
      s.onerror = () => bad(new Error('tinyasr_script_load'));
      document.head.appendChild(s);
    });
  }

  async function selectDownloadedSub(br, subPath, resetOff) {
    const p = await br.refreshSubs(null, !!resetOff);
    if (!p || !p.subtitles) return;
    const hit = p.subtitles.find((x) => x.external === subPath);
    if (hit) await br.refreshSubs(hit.id, !!resetOff);
  }

  /* ---- Online Subtitles Modal ---- */

  function ensureOnlineModal(br) {
    if (olModal) return olModal;
    const { tr, vMk, api, toast } = br;
    const m = vMk('div', 'vid-ol-modal hidden');
    m.id = 'vid-ol-modal';

    const h = vMk('div', 'vid-ol-h');
    const ht = vMk('span', '', '🌐 ' + tr('Online Subtitles', 'Онлайн-субтитры'));
    const hBtns = vMk('div', 'vid-ctrl-grp');
    const cfgToggle = vMk('button', 'btn sm ghost', '⚙');
    cfgToggle.type = 'button'; cfgToggle.title = tr('Provider settings', 'Настройки провайдера');
    const closeB = vMk('button', 'btn sm ghost', '✕');
    closeB.type = 'button';
    hBtns.append(cfgToggle, closeB);
    h.append(ht, hBtns);

    // Config panel
    const cfg = vMk('div', 'vid-ol-cfg hidden');
    const cRow1 = vMk('div', 'vid-ol-row');
    const cProv = document.createElement('select');
    [['auto', 'Auto (OS.com → Stremio)'], ['opensubtitles', 'OpenSubtitles.com API'], ['stremio', 'Stremio OpenSubtitles v3']].forEach(([v, l]) => {
      const o = vMk('option', '', l); o.value = v; cProv.appendChild(o);
    });
    const cLangs = document.createElement('input');
    cLangs.type = 'text'; cLangs.placeholder = 'ru,en'; cLangs.style.maxWidth = '110px';
    cRow1.append(cProv, cLangs);

    const cKey = document.createElement('input');
    cKey.type = 'password'; cKey.placeholder = tr('OpenSubtitles.com API Key', 'API-ключ OpenSubtitles.com');
    const cRow2 = vMk('div', 'vid-ol-row');
    const cUsr = document.createElement('input');
    cUsr.type = 'text'; cUsr.placeholder = tr('Username (opt, 20/day)', 'Логин (опц., 20/день)');
    const cPwd = document.createElement('input');
    cPwd.type = 'password'; cPwd.placeholder = tr('Password (opt)', 'Пароль (опц.)');
    cRow2.append(cUsr, cPwd);

    const cSave = vMk('button', 'btn sm primary', tr('Save settings', 'Сохранить настройки'));
    cSave.type = 'button';
    const cNote = vMk('span', 'muted', '');
    cNote.style.fontSize = '11px';
    const cRow3 = vMk('div', 'vid-ol-row');
    cRow3.append(cSave, cNote);
    cfg.append(cRow1, cKey, cRow2, cRow3);

    // Search form
    const sRow1 = vMk('div', 'vid-ol-row');
    const qIn = document.createElement('input');
    qIn.type = 'text'; qIn.placeholder = tr('Movie / series title…', 'Название фильма / сериала…');
    const sIn = document.createElement('input');
    sIn.type = 'number'; sIn.min = '0'; sIn.placeholder = 'S';
    const eIn = document.createElement('input');
    eIn.type = 'number'; eIn.min = '0'; eIn.placeholder = 'E';
    const goB = vMk('button', 'btn sm primary', tr('Search', 'Поиск'));
    goB.type = 'button';
    sRow1.append(qIn, sIn, eIn, goB);

    const sRow2 = vMk('div', 'vid-ol-row');
    const imIn = document.createElement('input');
    imIn.type = 'text'; imIn.placeholder = 'IMDb ID (tt...)'; imIn.style.maxWidth = '140px';
    const lIn = document.createElement('input');
    lIn.type = 'text'; lIn.placeholder = 'ru,en'; lIn.style.maxWidth = '100px';
    const stMsg = vMk('span', 'muted', '');
    stMsg.style.fontSize = '11.5px';
    sRow2.append(imIn, lIn, stMsg);

    const matchBar = vMk('div', 'vid-ol-matches hidden');
    const list = vMk('div', 'vid-ol-list');
    m.append(h, cfg, sRow1, sRow2, matchBar, list);
    br.stage().appendChild(m);

    const loadCfg = async () => {
      try {
        const d = await api('/api/video/subs-cfg');
        if (!d || !d.ok) return;
        cProv.value = d.provider || 'auto';
        cLangs.value = d.langs || 'ru,en';
        lIn.value = d.langs || 'ru,en';
        cUsr.value = d.username || '';
        cKey.value = '';
        cKey.placeholder = d.has_api_key ? tr('(API key saved)', '(API-ключ сохранён)') : tr('OpenSubtitles.com API Key', 'API-ключ OpenSubtitles.com');
        cPwd.value = '';
        cPwd.placeholder = d.has_password ? tr('(password saved)', '(пароль сохранён)') : tr('Password (opt)', 'Пароль (опц.)');
        cNote.textContent = d.remaining >= 0 ? `${tr('Quota left', 'Осталось')}: ${d.remaining}` : '';
      } catch (_) {}
    };

    const doSearch = async () => {
      const v = br.getVideo();
      if (!v) return;
      goB.disabled = true;
      stMsg.textContent = tr('Searching…', 'Поиск…');
      matchBar.textContent = '';
      matchBar.classList.add('hidden');
      list.textContent = '';
      try {
        const d = await api('/api/video/subs-search', {
          method: 'POST',
          body: JSON.stringify({
            path: v.path,
            query: qIn.value.trim(),
            imdb_id: imIn.value.trim(),
            langs: lIn.value.trim(),
            season: sIn.value ? +sIn.value : -1,
            episode: eIn.value ? +eIn.value : -1,
          }),
        });
        const matches = (d && d.matches) || [];
        if (matches.length > 1) {
          matches.forEach((mt) => {
            const lbl = mt.name + (mt.year ? ` (${String(mt.year).slice(0, 4)})` : '');
            const pb = vMk('button', 'vid-ol-pill' + (mt.imdb_id === d.imdb_id ? ' act' : ''), lbl);
            pb.type = 'button';
            pb.onclick = () => { imIn.value = mt.imdb_id; doSearch(); };
            matchBar.appendChild(pb);
          });
          matchBar.classList.remove('hidden');
        }
        const items = (d && d.items) || [];
        stMsg.textContent = d && d.ok
          ? `${d.provider} · ${items.length} ${tr('found', 'найдено')}${d.hash ? ' · #' + d.hash.slice(0, 8) : ''}`
          : `${tr('Error', 'Ошибка')}: ${(d && d.error) || 'failed'}`;
        if (!items.length) {
          list.appendChild(vMk('div', 'muted', tr('No subtitles found.', 'Субтитры не найдены.')));
          return;
        }
        items.forEach((it) => {
          const row = vMk('div', 'vid-ol-item');
          const mn = vMk('div', 'vid-ol-item-m');
          mn.appendChild(vMk('div', 'vid-ol-item-t', it.release || it.file_name || 'subtitle.srt'));
          const sub = vMk('div', 'vid-ol-item-s');
          if (it.downloaded && it.sub_path) sub.appendChild(vMk('span', 'vid-ol-badge match', '✓'));
          if (it.hash_match) sub.appendChild(vMk('span', 'vid-ol-badge match', '★ Hash'));
          sub.appendChild(vMk('span', 'vid-ol-badge', (it.lang || '?').toUpperCase()));
          if (it.fps > 0) sub.appendChild(vMk('span', '', `${it.fps.toFixed(2)} fps`));
          if (it.downloads > 0) sub.appendChild(vMk('span', '', `↓ ${it.downloads}`));
          if (it.hearing_impaired) sub.appendChild(vMk('span', '', 'HI'));
          mn.appendChild(sub);

          const isDl = !!(it.downloaded && it.sub_path);
          const dl = vMk('button', isDl ? 'btn sm' : 'btn sm primary', isDl ? `✓ ${tr('Use', 'Выбрать')}` : tr('Download', 'Скачать'));
          dl.type = 'button';
          dl.onclick = async () => {
            if (isDl) {
              dl.disabled = true;
              try {
                await selectDownloadedSub(br, it.sub_path, false);
                toast(tr('Subtitle enabled', 'Субтитры включены'));
              } finally { dl.disabled = false; }
              return;
            }
            dl.disabled = true;
            dl.textContent = '…';
            try {
              const r = await api('/api/video/subs-download', {
                method: 'POST',
                body: JSON.stringify({
                  path: v.path,
                  provider: it.provider,
                  file_id: it.file_id || 0,
                  url: it.url || '',
                  lang: it.lang || 'en',
                }),
              });
              if (r && r.ok) {
                await selectDownloadedSub(br, r.sub_path, !r.duplicate);
                dl.textContent = '✓';
                toast(r.duplicate
                  ? tr('Already downloaded — enabled existing track', 'Уже скачано — включена существующая дорожка')
                  : tr('Subtitle downloaded & enabled', 'Субтитры скачаны и включены'));
                if (r.remaining >= 0) cNote.textContent = `${tr('Quota left', 'Осталось')}: ${r.remaining}`;
              } else {
                dl.disabled = false;
                dl.textContent = tr('Retry', 'Повтор');
                toast((r && r.error) || 'download_failed', 'err');
              }
            } catch (_) {
              dl.disabled = false;
              dl.textContent = tr('Retry', 'Повтор');
            }
          };
          row.append(mn, dl);
          list.appendChild(row);
        });
      } catch (_) {
        stMsg.textContent = tr('Network error', 'Ошибка сети');
      } finally {
        goB.disabled = false;
      }
    };

    cfgToggle.onclick = () => cfg.classList.toggle('hidden');
    closeB.onclick = () => { m.classList.add('hidden'); br.releaseCtrl(); };
    cSave.onclick = async () => {
      const payload = { provider: cProv.value, langs: cLangs.value.trim(), username: cUsr.value.trim() };
      if (cKey.value.trim()) payload.api_key = cKey.value.trim();
      if (cPwd.value.trim()) payload.password = cPwd.value.trim();
      const r = await api('/api/video/subs-cfg', { method: 'POST', body: JSON.stringify(payload) });
      if (r && r.ok) {
        toast(tr('Saved', 'Сохранено'));
        await loadCfg();
      } else toast((r && r.error) || 'save_failed', 'err');
    };
    goB.onclick = doSearch;
    qIn.addEventListener('input', () => { imIn.value = ''; });
    [qIn, imIn, lIn].forEach((inp) => { inp.onkeydown = (ev) => { if (ev.key === 'Enter') doSearch(); }; });

    olModal = { el: m, qIn, sIn, eIn, imIn, lIn, matchBar, loadCfg, doSearch, list, stMsg };
    return olModal;
  }

  async function openOnline(br) {
    const v = br.getVideo();
    if (!v) return;
    const mod = ensureOnlineModal(br);
    const wasHidden = mod.el.classList.contains('hidden');
    mod.el.classList.toggle('hidden', !wasHidden);
    if (!wasHidden) { br.releaseCtrl(); return; }
    br.keepCtrl();
    br.subPop().classList.add('hidden');
    const se = detectSE(v.name || v.path);
    mod.qIn.value = cleanTitleGuess(v.name || v.path);
    mod.imIn.value = '';
    mod.sIn.value = se.s;
    mod.eIn.value = se.e;
    mod.matchBar.textContent = '';
    mod.matchBar.classList.add('hidden');
    mod.list.textContent = '';
    mod.stMsg.textContent = '';
    await mod.loadCfg();
    mod.doSearch();
  }

  /* ---- Auto-Sync UI inside Aa popover ---- */

  function populateLangSel(lSel, pack, br) {
    const allowed = PACK_LANGS[pack] || ['en'];
    lSel.textContent = '';
    allowed.forEach((code) => {
      const o = document.createElement('option');
      o.value = code; o.textContent = code.toUpperCase();
      lSel.appendChild(o);
    });
    lSel.value = guessSpokenLang(pack, br.getAudio(), br.getSubObj(), br.getCues());
  }

  function attachSyncUI(br) {
    const pop = br.subPop();
    if (!pop) return;
    const vCur = br.getVideo();
    const curKey = ((vCur && vCur.path) || '') + '|' + (br.getSubId() || '');
    if (syncBox) {
      if (curKey !== lastSyncKey) {
        lastSyncKey = curKey;
        lastSyncRes = null;
        syncBox.stLbl.textContent = '';
        syncBox.resBox.classList.add('hidden');
      }
      populateLangSel(syncBox.lSel, syncBox.pSel.value, br);
      refreshAsrStatus(br);
      return;
    }
    lastSyncKey = curKey;
    const { tr, vMk, api, toast } = br;

    const box = vMk('div', 'vid-sync-box');
    const hdr = vMk('div', 'vid-sp-r');
    hdr.appendChild(vMk('span', '', tr('Auto-Sync', 'Авто-подгон')));
    const stLbl = vMk('span', 'vid-sp-v', '');
    hdr.appendChild(stLbl);

    const btns = vMk('div', 'vid-sync-btns');
    const vadB = vMk('button', 'btn sm primary', '⚡ ' + tr('Auto (VAD)', 'Авто (VAD)'));
    vadB.type = 'button';
    const asrB = vMk('button', 'btn sm', '🧠 TinyASR');
    asrB.type = 'button';
    btns.append(vadB, asrB);

    const asrRow = vMk('div', 'vid-asr-row');
    const pSel = document.createElement('select');
    pSel.className = 'vid-sel';
    ASR_PACKS.forEach(([id, lbl]) => { const o = vMk('option', '', lbl); o.value = id; pSel.appendChild(o); });
    const lSel = document.createElement('select');
    lSel.className = 'vid-sel';
    lSel.style.maxWidth = '74px';
    const dlAsrB = vMk('button', 'btn sm ghost', tr('Get pack', 'Скачать'));
    dlAsrB.type = 'button';
    asrRow.append(pSel, lSel, dlAsrB);

    const resBox = vMk('div', 'vid-sync-res hidden');
    const resTxt = vMk('div', '', '');
    const ancTxt = vMk('div', 'vid-sync-anc', '');
    const actRow = vMk('div', 'vid-sync-btns');
    const applyOffB = vMk('button', 'btn sm', tr('Apply offset', 'Применить сдвиг'));
    applyOffB.type = 'button';
    const saveSrtB = vMk('button', 'btn sm primary', tr('Save .srt', 'Сохранить .srt'));
    saveSrtB.type = 'button';
    actRow.append(applyOffB, saveSrtB);
    resBox.append(resTxt, ancTxt, actRow);

    box.append(hdr, btns, asrRow, resBox);
    pop.appendChild(box);

    const showResult = (r) => {
      lastSyncRes = r;
      const off = (r.offset_s >= 0 ? '+' : '') + r.offset_s.toFixed(2) + 's';
      const drift = r.drift_s_per_hr ? ` · ${r.drift_s_per_hr > 0 ? '+' : ''}${r.drift_s_per_hr.toFixed(1)}s/h` : '';
      resTxt.textContent = `${r.engine.toUpperCase()}: ${off}${drift} (${Math.round((r.confidence || 0) * 100)}%)`;
      ancTxt.textContent = (r.anchors || []).map((a) => `@${Math.round(a.t)}s:${a.lag >= 0 ? '+' : ''}${a.lag.toFixed(1)}s`).join('  ');
      resBox.classList.remove('hidden');
      stLbl.textContent = off;
    };

    vadB.onclick = async () => {
      const v = br.getVideo(), sub = br.getSubObj(), aud = br.getAudio();
      if (!v || !sub) return toast(tr('Select a subtitle first', 'Сначала выберите субтитры'), 'err');
      vadB.disabled = asrB.disabled = true;
      stLbl.textContent = tr('Analyzing…', 'Анализ…');
      resBox.classList.add('hidden');
      try {
        const r = await api('/api/video/sub-autosync', {
          method: 'POST',
          body: JSON.stringify({
            path: v.path,
            ext_sub: sub.external || '',
            stream_idx: sub.stream_idx != null ? sub.stream_idx : -1,
            audio_idx: aud && aud.rel_idx >= 0 ? aud.rel_idx : 0,
            audio_ch: aud && aud.channels ? aud.channels : 0,
            duration: br.getDur() || 0,
          }),
        });
        if (r && r.ok) showResult(r);
        else { stLbl.textContent = ''; toast((r && r.error) || 'sync_failed', 'err'); }
      } catch (_) {
        stLbl.textContent = '';
        toast(tr('Auto-sync error', 'Ошибка авто-подгона'), 'err');
      } finally {
        vadB.disabled = asrB.disabled = false;
      }
    };

    asrB.onclick = async () => {
      const v = br.getVideo(), sub = br.getSubObj(), aud = br.getAudio();
      if (!v || !sub) return toast(tr('Select a subtitle first', 'Сначала выберите субтитры'), 'err');
      const cues = br.getCues();
      if (!cues || cues.length < 3) return toast(tr('Wait for subtitles to load', 'Дождитесь загрузки субтитров'), 'err');
      const pack = pSel.value;
      const st = await api('/api/video/asr-status').catch(() => null);
      const installed = st && st.has_wasm && st.has_vad && (st.packs || []).some((x) => x.id === pack && x.installed);
      if (!installed) {
        toast(tr('Download the language pack first', 'Сначала скачайте языковой пакет'), 'err');
        return;
      }
      vadB.disabled = asrB.disabled = true;
      resBox.classList.add('hidden');
      try {
        const mod = await loadTinyAsrScript();
        const r = await mod.run({
          path: v.path,
          audioIdx: aud && aud.rel_idx >= 0 ? aud.rel_idx : 0,
          dur: br.getDur() || 0,
          cues,
          pack,
          lang: lSel.value || (PACK_LANGS[pack] && PACK_LANGS[pack][0]) || 'en',
          onProgress: (msg) => { stLbl.textContent = msg; },
        });
        showResult(r);
      } catch (err) {
        stLbl.textContent = '';
        toast(String(err && err.message || err), 'err');
      } finally {
        vadB.disabled = asrB.disabled = false;
      }
    };

    dlAsrB.onclick = async () => {
      const pack = pSel.value;
      dlAsrB.disabled = true;
      const r = await api('/api/video/asr-download', { method: 'POST', body: JSON.stringify({ pack }) });
      if (r && r.ok) {
        stLbl.textContent = tr('Downloading…', 'Загрузка…');
        refreshAsrStatus(br);
      } else {
        dlAsrB.disabled = false;
        toast((r && r.error) || 'dl_failed', 'err');
      }
    };

    pSel.onchange = () => { populateLangSel(lSel, pSel.value, br); refreshAsrStatus(br); };

    applyOffB.onclick = () => {
      if (!lastSyncRes) return;
      br.setSubOff(lastSyncRes.offset_s, true, lastSyncRes.scale || 1);
    };

    saveSrtB.onclick = async () => {
      const v = br.getVideo(), sub = br.getSubObj();
      if (!v || !sub || !lastSyncRes) return;
      saveSrtB.disabled = true;
      try {
        const r = await api('/api/video/sub-apply-sync', {
          method: 'POST',
          body: JSON.stringify({
            path: v.path,
            ext_sub: sub.external || '',
            stream_idx: sub.stream_idx != null ? sub.stream_idx : -1,
            offset_s: lastSyncRes.offset_s,
            scale: lastSyncRes.scale || 1,
          }),
        });
        if (r && r.ok) {
          await selectDownloadedSub(br, r.sub_path, true);
          resBox.classList.add('hidden');
          toast(tr('Synced .srt saved', 'Синхронизированный .srt сохранён'));
        } else toast((r && r.error) || 'save_failed', 'err');
      } finally {
        saveSrtB.disabled = false;
      }
    };

    syncBox = { box, stLbl, resBox, pSel, lSel, dlAsrB, asrB };
    const sub = br.getSubObj();
    if (sub) pSel.value = guessPackFromSub(sub);
    populateLangSel(lSel, pSel.value, br);
    refreshAsrStatus(br);
  }

  async function refreshAsrStatus(br) {
    if (!syncBox) return;
    clearTimeout(asrPollT);
    try {
      const d = await br.api('/api/video/asr-status');
      if (!d || !d.ok) return;
      const pack = syncBox.pSel.value;
      const inst = d.has_wasm && d.has_vad && (d.packs || []).some((x) => x.id === pack && x.installed);
      const dl = d.download || {};
      if (dl.running) {
        syncBox.dlAsrB.disabled = true;
        syncBox.dlAsrB.textContent = dl.step || '…';
        syncBox.stLbl.textContent = `DL: ${dl.step || '…'}`;
        asrPollT = setTimeout(() => refreshAsrStatus(br), 1800);
      } else {
        syncBox.dlAsrB.disabled = inst;
        syncBox.dlAsrB.textContent = inst ? '✓' : br.tr('Get pack', 'Скачать');
        if (dl.error) syncBox.stLbl.textContent = dl.error;
        else if (dl.step === 'done' && inst) syncBox.stLbl.textContent = 'AI ready';
      }
    } catch (_) {}
  }

  return { openOnline, attachSyncUI };
})();
