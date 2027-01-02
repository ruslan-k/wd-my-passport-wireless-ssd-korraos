(function () {
  const trackCache = new Map();
  let pending = null;

  function getCtx() {
    return window.__korraMusicTagPreviewCtx || {
      $: (id) => (typeof document !== 'undefined' ? document.getElementById(id) : null),
      api: async () => null,
      tr: (en) => en,
      fmtDur: (s) => {
        s = Math.max(0, Math.round(Number(s) || 0));
        return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
      },
      getTarget: () => null,
      refreshTargetTracks: async () => [],
      applyAlbumFields: () => {},
      applySingleTrack: () => {},
      setTagMsg: () => {},
    };
  }

  function el(tag, cls, text) {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text != null) n.textContent = text;
    return n;
  }

  function basename(p) {
    if (!p) return '';
    const s = String(p);
    const i = Math.max(s.lastIndexOf('/'), s.lastIndexOf('\\'));
    return i >= 0 ? s.slice(i + 1) : s;
  }

  function normText(s) {
    if (!s) return '';
    let x = String(s);
    try { x = x.normalize('NFKD').replace(/[\u0300-\u036f]/g, ''); } catch (_) {}
    x = x.toLowerCase();
    x = x.replace(/\.(mp3|flac|m4a|ogg|opus|wav|aac|wma)$/i, '');
    x = x.replace(/^\s*\d{1,3}(?:\s*[-._)]\s*|\s+)/, '');
    try { x = x.replace(/[^\p{L}\p{N}]+/gu, ' '); }
    catch (_) { x = x.replace(/[^a-z0-9\u0400-\u04ff]+/g, ' '); }
    return x.replace(/\s+/g, ' ').trim();
  }

  function tokenDice(a, b) {
    if (!a || !b) return 0;
    if (a === b) return 1;
    const sa = new Set(a.split(' ').filter(Boolean));
    const sb = new Set(b.split(' ').filter(Boolean));
    if (!sa.size || !sb.size) return 0;
    let inter = 0;
    sa.forEach((t) => { if (sb.has(t)) inter++; });
    let sc = (2 * inter) / (sa.size + sb.size);
    const shorter = a.length <= b.length ? a : b;
    const longer = a.length <= b.length ? b : a;
    if (shorter.length >= 4 && longer.includes(shorter) && sc < 0.82) sc = 0.82;
    return sc;
  }

  function sortLocal(list) {
    return (list || []).slice().sort((a, b) => {
      const da = a.disc_no > 0 ? a.disc_no : 1;
      const db = b.disc_no > 0 ? b.disc_no : 1;
      if (da !== db) return da - db;
      const ta = a.track_no > 0 ? a.track_no : 9999;
      const tb = b.track_no > 0 ? b.track_no : 9999;
      if (ta !== tb) return ta - tb;
      const na = basename(a.rel_path || a.title || '');
      const nb = basename(b.rel_path || b.title || '');
      return na.localeCompare(nb, undefined, { numeric: true, sensitivity: 'base' });
    });
  }

  function sortOnline(list) {
    return (list || []).map((t, i) => ({
      track_no: t.track_no > 0 ? t.track_no : (i + 1),
      disc_no: t.disc_no > 0 ? t.disc_no : 1,
      duration: Number(t.duration) || 0,
      title: String(t.title || ''),
      artist: String(t.artist || ''),
    })).sort((a, b) => {
      if (a.disc_no !== b.disc_no) return a.disc_no - b.disc_no;
      return a.track_no - b.track_no;
    });
  }

  function pairScore(loc, onl, li, oi, lLen, oLen) {
    const ntO = normText(onl.title);
    const simTitle = Math.max(
      tokenDice(normText(loc.title), ntO),
      tokenDice(normText(basename(loc.rel_path)), ntO)
    );
    let score = simTitle === 1 ? 65 : Math.round(simTitle * 60);
    const ld = Number(loc.duration) || 0;
    const od = Number(onl.duration) || 0;
    let durDiff = null;
    if (ld > 0 && od > 0) {
      durDiff = Math.abs(ld - od);
      if (durDiff <= 3) score += 30;
      else if (durDiff <= 8) score += 20;
      else if (durDiff <= 15) score += 10;
      else if (durDiff > 45) score -= 15;
    }
    if (loc.track_no > 0) {
      const ldsk = loc.disc_no > 0 ? loc.disc_no : 1;
      const odsk = onl.disc_no > 0 ? onl.disc_no : 1;
      if (ldsk === odsk && loc.track_no === onl.track_no) score += 15;
      else if (loc.track_no === onl.track_no) score += 10;
    }
    if (Math.abs((li / Math.max(1, lLen)) - (oi / Math.max(1, oLen))) < 0.15) score += 3;
    return { score, simTitle, durDiff };
  }

  function buildOrder(locs, onls) {
    const assign = locs.map(() => -1);
    const infos = locs.map(() => ({ score: -99, simTitle: 0, durDiff: null, lowConf: false }));
    let totalScore = 0;
    const n = Math.min(locs.length, onls.length);
    for (let i = 0; i < n; i++) {
      const inf = pairScore(locs[i], onls[i], i, i, locs.length, onls.length);
      assign[i] = i;
      infos[i] = { ...inf, lowConf: false };
      totalScore += inf.score;
    }
    return { assign, infos, totalScore };
  }

  function buildSmart(locs, onls) {
    const assign = locs.map(() => -1);
    const infos = locs.map(() => ({ score: -99, simTitle: 0, durDiff: null, lowConf: false }));
    const pairs = [];
    for (let li = 0; li < locs.length; li++) {
      for (let oi = 0; oi < onls.length; oi++) {
        pairs.push({ li, oi, inf: pairScore(locs[li], onls[oi], li, oi, locs.length, onls.length) });
      }
    }
    pairs.sort((a, b) => b.inf.score - a.inf.score || Math.abs(a.li - a.oi) - Math.abs(b.li - b.oi));
    const usedL = new Set();
    const usedO = new Set();
    let totalScore = 0;
    for (const p of pairs) {
      if (usedL.has(p.li) || usedO.has(p.oi)) continue;
      if (p.inf.score < 22) break;
      usedL.add(p.li);
      usedO.add(p.oi);
      assign[p.li] = p.oi;
      infos[p.li] = { ...p.inf, lowConf: false };
      totalScore += p.inf.score;
    }
    if (locs.length === onls.length && usedL.size < locs.length) {
      const remL = [];
      const remO = [];
      for (let i = 0; i < locs.length; i++) if (!usedL.has(i)) remL.push(i);
      for (let i = 0; i < onls.length; i++) if (!usedO.has(i)) remO.push(i);
      for (let k = 0; k < remL.length && k < remO.length; k++) {
        const li = remL[k], oi = remO[k];
        const inf = pairScore(locs[li], onls[oi], li, oi, locs.length, onls.length);
        assign[li] = oi;
        infos[li] = { ...inf, lowConf: true };
        totalScore += inf.score;
      }
    }
    return { assign, infos, totalScore };
  }

  function finalizePlan(usedMode, locs, onls, assign, infos) {
    const usedO = new Set();
    const countMatch = locs.length === onls.length;
    let matchedCount = 0;
    let confidentCount = 0;
    const rows = locs.map((loc, li) => {
      const oi = assign[li];
      const inf = infos[li] || { score: -99, simTitle: 0, durDiff: null, lowConf: false };
      const onl = oi >= 0 ? onls[oi] : null;
      if (oi >= 0) {
        usedO.add(oi);
        matchedCount++;
      }
      const readonly = !!(loc.fmt && loc.fmt !== 'mp3' && loc.fmt !== 'flac');
      const durOk = inf.durDiff == null || inf.durDiff <= 15;
      let status = 'miss';
      if (onl) {
        if (!inf.lowConf && ((inf.score >= 45 && durOk) || (countMatch && inf.score >= 25 && durOk))) {
          status = 'ok';
        } else {
          status = 'warn';
        }
      }
      const isConf = onl && !inf.lowConf && inf.score >= 28;
      if (isConf) confidentCount++;
      const checked = !readonly && !!onl && !inf.lowConf && ((countMatch && usedMode === 'order') || inf.score >= 28);
      return {
        localIdx: li,
        local: loc,
        onlineIdx: oi,
        online: onl,
        score: inf.score,
        simTitle: inf.simTitle,
        durDiff: inf.durDiff,
        lowConf: !!inf.lowConf,
        status,
        readonly,
        checked,
      };
    });
    const unmatchedOnline = [];
    const artistSet = new Set();
    onls.forEach((o, oi) => {
      if (!usedO.has(oi)) unmatchedOnline.push(oi);
      const na = normText(o.artist);
      if (na) artistSet.add(na);
    });
    return {
      mode: usedMode,
      locals: locs,
      onlines: onls,
      rows,
      unmatchedOnline,
      isCompilation: artistSet.size >= 2,
      countMatch,
      matchedCount,
      confidentCount,
    };
  }

  function matchTracks(localTracks, onlineTracks, mode) {
    const locs = sortLocal(localTracks);
    const onls = sortOnline(onlineTracks);
    const reqMode = mode || 'auto';
    if (reqMode === 'order') {
      const r = buildOrder(locs, onls);
      return finalizePlan('order', locs, onls, r.assign, r.infos);
    }
    if (reqMode === 'smart') {
      const r = buildSmart(locs, onls);
      return finalizePlan('smart', locs, onls, r.assign, r.infos);
    }
    const ord = buildOrder(locs, onls);
    const smt = buildSmart(locs, onls);
    if (locs.length === onls.length) {
      if (smt.totalScore >= ord.totalScore + 25) {
        return finalizePlan('smart', locs, onls, smt.assign, smt.infos);
      }
      return finalizePlan('order', locs, onls, ord.assign, ord.infos);
    }
    const hasConf = smt.infos.some((x) => !x.lowConf && x.score >= 28);
    if (hasConf) return finalizePlan('smart', locs, onls, smt.assign, smt.infos);
    return finalizePlan('order', locs, onls, ord.assign, ord.infos);
  }

  function fmtPos(t) {
    const d = t.disc_no > 1 ? `${t.disc_no}-` : '';
    const n = t.track_no > 0 ? String(t.track_no).padStart(2, '0') : '—';
    return d + n;
  }

  function errText(code) {
    const { tr } = getCtx();
    if (code === 'discogs_token_required') return tr('Discogs token required in Music → Settings.', 'Требуется токен Discogs в «Музыка → Настройки».');
    if (code === 'discogs_invalid_token') return tr('Discogs rejected the token (HTTP 401).', 'Discogs отклонил токен (HTTP 401).');
    if (code === 'invalid_ref_id') return tr('Provider tracklist ID unavailable.', 'ID треклиста недоступен.');
    return `${tr('Error', 'Ошибка')}: ${code || 'lookup_failed'}`;
  }

  async function fetchTracklist(source, refId) {
    const key = `${source}:${refId}`;
    if (trackCache.has(key)) return { ok: true, tracks: trackCache.get(key) };
    const r = await getCtx().api('/api/music/lookup/tracks', {
      method: 'POST',
      body: JSON.stringify({ source, ref_id: refId }),
    });
    if (r && r.ok && Array.isArray(r.tracks)) {
      trackCache.set(key, r.tracks);
      return { ok: true, tracks: r.tracks };
    }
    return { ok: false, error: (r && r.error) || 'lookup_failed' };
  }

  async function ensureLocalTracks(target) {
    if (!target || target.type !== 'folder') return [];
    if (Array.isArray(target.tracks) && target.tracks.length) return target.tracks;
    const list = await getCtx().refreshTargetTracks(target.folder.folder_id);
    if (Array.isArray(list)) target.tracks = list;
    return target.tracks || [];
  }

  function updateCountPill(pillEl, count, target) {
    const { tr } = getCtx();
    if (!pillEl) return;
    const isFld = target && target.type === 'folder';
    const localCnt = isFld ? (target.folder.track_count || (target.tracks ? target.tracks.length : 0)) : 0;
    if (!count || count <= 0) {
      pillEl.textContent = '';
      pillEl.className = 'pill hidden';
      return;
    }
    if (isFld && localCnt > 0) {
      if (count === localCnt) {
        pillEl.className = 'pill ok';
        pillEl.textContent = `${count} / ${localCnt} ${tr('tracks', 'треков')} ✓`;
      } else {
        pillEl.className = 'pill warn';
        pillEl.textContent = `${count} ${tr('online', 'онлайн')} · ${tr('local', 'локально')}: ${localCnt}`;
      }
    } else {
      pillEl.className = 'pill';
      pillEl.textContent = `${count} ${tr('tracks', 'треков')}`;
    }
  }

  function recomputeRowStatus(row, plan) {
    if (row.onlineIdx < 0 || row.onlineIdx >= plan.onlines.length) {
      row.online = null;
      row.durDiff = null;
      row.status = 'miss';
      row.lowConf = false;
      return;
    }
    const onl = plan.onlines[row.onlineIdx];
    row.online = onl;
    const inf = pairScore(row.local, onl, row.localIdx, row.onlineIdx, plan.locals.length, plan.onlines.length);
    row.score = inf.score;
    row.simTitle = inf.simTitle;
    row.durDiff = inf.durDiff;
    row.lowConf = false;
    const durOk = inf.durDiff == null || inf.durDiff <= 15;
    row.status = ((inf.score >= 45 && durOk) || (plan.countMatch && inf.score >= 25 && durOk)) ? 'ok' : 'warn';
  }

  function renderUnmatched(plan) {
    const { tr, fmtDur } = getCtx();
    const used = new Set();
    plan.rows.forEach((r) => { if (r.onlineIdx >= 0) used.add(r.onlineIdx); });
    const extras = [];
    plan.onlines.forEach((o, i) => { if (!used.has(i)) extras.push(o); });
    if (!extras.length) return null;
    const box = el('div', 'mt-unmatched');
    box.appendChild(el('strong', '', `${tr('Not matched locally', 'Нет пары в папке')} (${extras.length}):`));
    const ul = el('ul');
    extras.forEach((o) => {
      const li = el('li');
      const d = o.duration > 0 ? ` · ${fmtDur(o.duration)}` : '';
      const ar = plan.isCompilation && o.artist ? ` — ${o.artist}` : '';
      li.textContent = `${fmtPos(o)}. ${o.title}${ar}${d}`;
      ul.appendChild(li);
    });
    box.appendChild(ul);
    return box;
  }

  function buildComparisonPanel(opts) {
    const { tr, fmtDur } = getCtx();
    const { match, plan, interactive, applyMaster, applyArtist, onModeChange, onStateChange, onFillBoth, onFillAlbum, onClear } = opts;
    const wrap = el('div', interactive ? 'mt-fill-box' : '');
    const multiDisc = plan.onlines.some((o) => o.disc_no > 1);

    const hdr = el('div', 'mt-prev-hdr');
    const titleBox = el('div', 'mt-prev-title');
    titleBox.appendChild(el('span', '', interactive
      ? `${tr('Track Fill Preview', 'Предпросмотр заполнения треков')}: ${[match.artist, match.album || match.title].filter(Boolean).join(' — ')}`
      : `${tr('Tracklist Comparison', 'Сравнение треклиста')} (${String(match.source || '').toUpperCase()})`));
    const badge = el('span', plan.countMatch ? 'pill ok' : 'pill warn');
    badge.textContent = plan.countMatch
      ? `${plan.locals.length} / ${plan.onlines.length} ${tr('match', 'совпадает')} ✓`
      : `${plan.locals.length} ${tr('local', 'локально')} · ${plan.onlines.length} ${tr('online', 'онлайн')}`;
    titleBox.appendChild(badge);
    if (multiDisc) titleBox.appendChild(el('span', 'pill', tr('Multi-disc', 'Несколько дисков')));
    hdr.appendChild(titleBox);

    const ctrls = el('div', 'mt-prev-ctrls');
    const seg = el('div', 'mt-seg');
    const bSmart = el('button', plan.mode === 'smart' ? 'active' : '', tr('Smart', 'Умный'));
    const bOrder = el('button', plan.mode === 'order' ? 'active' : '', tr('By Order', 'По порядку'));
    bSmart.type = 'button'; bOrder.type = 'button';
    bSmart.onclick = () => onModeChange('smart');
    bOrder.onclick = () => onModeChange('order');
    seg.append(bSmart, bOrder);
    ctrls.appendChild(seg);
    if (interactive && onClear) {
      const bClr = el('button', 'btn sm ghost', tr('Clear', 'Сбросить'));
      bClr.type = 'button';
      bClr.onclick = onClear;
      ctrls.appendChild(bClr);
    }
    hdr.appendChild(ctrls);
    wrap.appendChild(hdr);

    if (!plan.countMatch && plan.confidentCount === 0) {
      wrap.appendChild(el('div', 'mt-warn-note', tr(
        'Track counts differ and no confident title/duration matches were found — review manually before applying.',
        'Количество треков не совпадает и нет уверенных совпадений — проверьте вручную перед сохранением.'
      )));
    }

    const selCount = () => plan.rows.filter((r) => r.checked && !r.readonly && r.online).length;
    const writableCount = plan.rows.filter((r) => !r.readonly && r.online).length;

    let masterLabel = null;
    if (interactive) {
      const bar = el('div', 'mt-prev-bar');
      const lm = el('label');
      const cm = document.createElement('input');
      cm.type = 'checkbox';
      cm.checked = !!applyMaster;
      masterLabel = el('span', '', `${tr('Apply track titles & track #', 'Применить названия и № треков')} (${selCount()}/${writableCount})`);
      cm.onchange = () => { opts.onMasterToggle(cm.checked); };
      lm.append(cm, masterLabel);
      bar.appendChild(lm);

      if (plan.isCompilation) {
        const la = el('label');
        const ca = document.createElement('input');
        ca.type = 'checkbox';
        ca.checked = !!applyArtist;
        ca.onchange = () => { opts.onArtistToggle(ca.checked); };
        la.append(ca, el('span', '', tr('Update per-track Artist (compilation)', 'Обновлять исполнителя треков (сборник)')));
        bar.appendChild(la);
      }
      wrap.appendChild(bar);
    }

    const tblWrap = el('div', 'mt-prev-wrap');
    const tbl = el('table', 'mt-prev-tbl');
    const thead = document.createElement('thead');
    const hr = document.createElement('tr');
    if (interactive) hr.appendChild(el('th', 'mt-chk', ''));
    hr.appendChild(el('th', '', tr('Local File', 'Локальный файл')));
    hr.appendChild(el('th', 'mt-st', tr('Match', 'Статус')));
    hr.appendChild(el('th', '', tr('Online Track', 'Онлайн-трек')));
    thead.appendChild(hr);
    tbl.appendChild(thead);

    const tbody = document.createElement('tbody');
    const extraWrap = el('div');
    const refreshExtras = () => {
      extraWrap.textContent = '';
      const ex = renderUnmatched(plan);
      if (ex) extraWrap.appendChild(ex);
      if (masterLabel) {
        masterLabel.textContent = `${tr('Apply track titles & track #', 'Применить названия и № треков')} (${selCount()}/${writableCount})`;
      }
      if (onStateChange) onStateChange();
    };

    plan.rows.forEach((row) => {
      const trEl = document.createElement('tr');
      const applyRowCls = () => {
        const off = interactive && (!applyMaster || !row.checked || row.readonly || !row.online);
        trEl.classList.toggle('mt-row-off', !!off);
      };

      if (interactive) {
        const tdC = el('td', 'mt-chk');
        const cb = document.createElement('input');
        cb.type = 'checkbox';
        cb.checked = !!row.checked && !row.readonly && !!row.online;
        cb.disabled = row.readonly || !row.online || !applyMaster;
        cb.onchange = () => { row.checked = cb.checked; applyRowCls(); refreshExtras(); };
        tdC.appendChild(cb);
        trEl.appendChild(tdC);
      }

      const tdL = el('td');
      const lMain = el('div', 'mt-loc-main');
      const lpos = row.local.track_no > 0 ? `${fmtPos(row.local)}. ` : '';
      lMain.textContent = lpos + (row.local.title || basename(row.local.rel_path));
      if (row.readonly) lMain.appendChild(el('span', 'mt-ro-badge', `${String(row.local.fmt || '').toUpperCase()} · ${tr('read-only', 'только чтение')}`));
      const lSub = el('div', 'mt-loc-sub');
      lSub.textContent = [basename(row.local.rel_path), row.local.duration > 0 ? fmtDur(row.local.duration) : ''].filter(Boolean).join(' · ');
      tdL.append(lMain, lSub);

      const tdS = el('td', 'mt-st');
      const renderStatus = () => {
        tdS.textContent = '';
        if (row.status === 'ok') tdS.appendChild(el('span', 'mt-st-ok', '✓'));
        else if (row.status === 'warn') tdS.appendChild(el('span', 'mt-st-warn', '~'));
        else tdS.appendChild(el('span', 'mt-st-miss', '⚠'));
        if (row.durDiff != null && row.durDiff > 15) {
          tdS.appendChild(el('span', 'mt-dur-diff', `Δ${fmtDur(row.durDiff)}`));
        }
      };
      renderStatus();

      const tdO = el('td');
      if (interactive) {
        const sel = document.createElement('select');
        sel.className = 'mt-onl-sel';
        sel.disabled = row.readonly;
        const optNone = document.createElement('option');
        optNone.value = '-1';
        optNone.textContent = tr('(keep current)', '(оставить текущий)');
        sel.appendChild(optNone);
        plan.onlines.forEach((o, oi) => {
          const opt = document.createElement('option');
          opt.value = String(oi);
          const d = o.duration > 0 ? ` (${fmtDur(o.duration)})` : '';
          const ar = plan.isCompilation && o.artist ? ` — ${o.artist}` : '';
          opt.textContent = `${fmtPos(o)}. ${o.title}${ar}${d}`;
          sel.appendChild(opt);
        });
        sel.value = String(row.onlineIdx >= 0 ? row.onlineIdx : -1);
        sel.onchange = () => {
          row.onlineIdx = parseInt(sel.value, 10);
          recomputeRowStatus(row, plan);
          if (row.onlineIdx >= 0 && !row.readonly) row.checked = true;
          else row.checked = false;
          const cb = trEl.querySelector('input[type="checkbox"]');
          if (cb) { cb.checked = row.checked; cb.disabled = row.readonly || !row.online || !applyMaster; }
          renderStatus();
          applyRowCls();
          refreshExtras();
        };
        tdO.appendChild(sel);
      } else if (row.online) {
        const oMain = el('div', 'mt-loc-main');
        oMain.textContent = `${fmtPos(row.online)}. ${row.online.title}`;
        const oSub = el('div', 'mt-loc-sub');
        oSub.textContent = [
          plan.isCompilation && row.online.artist ? row.online.artist : '',
          row.online.duration > 0 ? fmtDur(row.online.duration) : '',
        ].filter(Boolean).join(' · ');
        tdO.append(oMain, oSub);
      } else {
        tdO.appendChild(el('span', 'mt-loc-sub', tr('— no matching online track —', '— нет пары онлайн —')));
      }

      applyRowCls();
      trEl.append(tdL, tdS, tdO);
      tbody.appendChild(trEl);
    });

    tbl.appendChild(tbody);
    tblWrap.appendChild(tbl);
    wrap.appendChild(tblWrap);
    refreshExtras();
    wrap.appendChild(extraWrap);

    if (!interactive && (onFillBoth || onFillAlbum)) {
      const foot = el('div', 'mt-prev-foot');
      if (onFillBoth) {
        const b1 = el('button', 'btn sm primary', tr('Fill Album + Tracks', 'Заполнить альбом и треки'));
        b1.type = 'button';
        b1.onclick = onFillBoth;
        foot.appendChild(b1);
      }
      if (onFillAlbum) {
        const b2 = el('button', 'btn sm', tr('Fill Album Only', 'Только альбом'));
        b2.type = 'button';
        b2.onclick = onFillAlbum;
        foot.appendChild(b2);
      }
      wrap.appendChild(foot);
    }

    return wrap;
  }

  function renderPendingBox() {
    const { $, tr } = getCtx();
    const box = $('music-track-fill-box');
    if (!box) return;
    box.textContent = '';
    if (!pending) {
      box.classList.add('hidden');
      return;
    }
    box.classList.remove('hidden');
    const panel = buildComparisonPanel({
      match: pending.match,
      plan: pending.plan,
      interactive: true,
      applyMaster: pending.applyMaster,
      applyArtist: pending.applyArtist,
      onModeChange: (m) => {
        pending.mode = m;
        pending.plan = matchTracks(pending.localTracks, pending.onlineTracks, m);
        pending.applyMaster = pending.plan.countMatch || pending.plan.confidentCount > 0;
        renderPendingBox();
      },
      onMasterToggle: (v) => { pending.applyMaster = v; renderPendingBox(); },
      onArtistToggle: (v) => { pending.applyArtist = v; },
      onClear: () => {
        clearPending();
        getCtx().setTagMsg(tr('Track fill cleared — album-level fields kept.', 'Заполнение треков сброшено — поля альбома сохранены.'));
      },
    });
    box.appendChild(panel);
  }

  function setPending(match, onlineTracks, localTracks, prePlan) {
    const plan = prePlan || matchTracks(localTracks, onlineTracks, 'auto');
    pending = {
      match,
      source: match.source,
      ref_id: match.ref_id,
      onlineTracks,
      localTracks,
      mode: plan.mode,
      plan,
      applyMaster: plan.countMatch || plan.confidentCount > 0,
      applyArtist: false,
    };
    renderPendingBox();
    const { tr, setTagMsg } = getCtx();
    if (pending.applyMaster) {
      const sel = plan.rows.filter((r) => r.checked && !r.readonly && r.online).length;
      setTagMsg(tr(
        `Fields & ${sel} track(s) queued — review below and click Save Tags to write.`,
        `Поля и ${sel} трек(ов) готовы — проверьте ниже и нажмите «Сохранить теги».`
      ));
    } else {
      setTagMsg(tr(
        'Album fields filled — track count mismatch, review Track Fill Preview before applying.',
        'Поля альбома заполнены — количество треков отличается, проверьте таблицу ниже.'
      ));
    }
  }

  function renderSingleTrackDrawer(match, onlineTracks, target) {
    const { tr, fmtDur, applyAlbumFields, applySingleTrack, setTagMsg } = getCtx();
    const curTitle = (target && target.track && target.track.title) || '';
    const curDur = (target && target.track && target.track.duration) || 0;
    const onls = sortOnline(onlineTracks);
    let bestIdx = -1, bestSc = -1;
    onls.forEach((o, i) => {
      const sim = tokenDice(normText(curTitle), normText(o.title));
      let sc = Math.round(sim * 60);
      if (curDur > 0 && o.duration > 0) {
        const d = Math.abs(curDur - o.duration);
        if (d <= 3) sc += 30;
        else if (d <= 10) sc += 15;
      }
      if (sc > bestSc && sc >= 25) { bestSc = sc; bestIdx = i; }
    });
    const wrap = el('div');
    const hdr = el('div', 'mt-prev-hdr');
    hdr.appendChild(el('div', 'mt-prev-title', `${onls.length} ${tr('tracks in release', 'треков в релизе')}`));
    wrap.appendChild(hdr);
    const tblWrap = el('div', 'mt-prev-wrap');
    const tbl = el('table', 'mt-prev-tbl');
    const tbody = document.createElement('tbody');
    onls.forEach((o, i) => {
      const trEl = document.createElement('tr');
      if (i === bestIdx) trEl.className = 'mt-row-best';
      trEl.appendChild(el('td', 'muted mono', fmtPos(o)));
      const tdT = el('td', '', o.title);
      if (o.artist && o.artist !== match.artist) tdT.appendChild(el('div', 'mt-loc-sub', o.artist));
      trEl.appendChild(tdT);
      trEl.appendChild(el('td', 'muted mono', o.duration > 0 ? fmtDur(o.duration) : '—'));
      const tdB = el('td');
      const bp = el('button', 'btn sm primary', tr('Pick', 'Выбрать'));
      bp.type = 'button';
      bp.onclick = () => {
        applyAlbumFields(match);
        applySingleTrack(o);
        setTagMsg(tr('Track filled — click Save Tags to write into file.', 'Трек подставлен — нажмите «Сохранить теги».'));
      };
      tdB.appendChild(bp);
      trEl.appendChild(tdB);
      tbody.appendChild(trEl);
    });
    tbl.appendChild(tbody);
    tblWrap.appendChild(tbl);
    wrap.appendChild(tblWrap);
    return wrap;
  }

  function renderMatches(matches, container) {
    const { tr, getTarget, applyAlbumFields, setTagMsg } = getCtx();
    if (!container) return;
    container.textContent = '';
    const target = getTarget();
    const isFolder = !!(target && target.type === 'folder');

    (matches || []).forEach((m) => {
      const card = el('div', 'ml-match-card');
      const head = el('div', 'ml-match-head');

      const covBox = el('div', 'music-lookup-cov');
      if (m.cover_url) {
        const img = document.createElement('img');
        img.loading = 'lazy';
        img.decoding = 'async';
        img.alt = '';
        img.src = `/api/music/cover-proxy?url=${encodeURIComponent(m.cover_url)}`;
        img.onerror = () => { img.remove(); covBox.textContent = '💿'; };
        covBox.appendChild(img);
      } else {
        covBox.textContent = '💿';
      }

      const txt = el('div', 'ml-match-info');
      const l1 = el('div', '', [m.artist, m.title || m.album].filter(Boolean).join(' — '));
      l1.style.fontWeight = '600';
      const l2 = el('div', 'ml-match-meta');
      const sub = el('span', 't-sub', [
        m.album, m.year, m.genre, m.track_no > 0 ? `#${m.track_no}` : '', String(m.source || '').toUpperCase(),
      ].filter(Boolean).join(' · '));
      const cntPill = el('span', 'pill hidden');
      updateCountPill(cntPill, m.track_count || 0, target);
      l2.append(sub, cntPill);
      txt.append(l1, l2);

      const btns = el('div', 'ml-match-btns');
      const drawer = el('div', 'ml-prev-drawer hidden');
      let loadedTracks = null;
      let drawerMode = 'auto';

      const renderDrawer = async () => {
        if (!loadedTracks) return;
        drawer.textContent = '';
        if (isFolder) {
          const locals = await ensureLocalTracks(target);
          const plan = matchTracks(locals, loadedTracks, drawerMode);
          drawer.appendChild(buildComparisonPanel({
            match: m,
            plan,
            interactive: false,
            onModeChange: (nm) => { drawerMode = nm; renderDrawer(); },
            onFillBoth: () => {
              applyAlbumFields(m);
              setPending(m, loadedTracks, locals, plan);
            },
            onFillAlbum: () => {
              applyAlbumFields(m);
              clearPending();
              setTagMsg(tr('Album fields filled (track titles kept unchanged).', 'Поля альбома заполнены (названия треков не изменены).'));
            },
          }));
        } else {
          drawer.appendChild(renderSingleTrackDrawer(m, loadedTracks, target));
        }
      };

      if (m.ref_id) {
        const bPrev = el('button', 'btn sm ghost', tr('Preview', 'Треклист'));
        bPrev.type = 'button';
        bPrev.onclick = async () => {
          if (!drawer.classList.contains('hidden')) {
            drawer.classList.add('hidden');
            bPrev.textContent = tr('Preview', 'Треклист');
            return;
          }
          drawer.classList.remove('hidden');
          bPrev.textContent = tr('Hide', 'Скрыть');
          if (!loadedTracks) {
            drawer.textContent = tr('Loading tracklist…', 'Загрузка треклиста…');
            const res = await fetchTracklist(m.source, m.ref_id);
            if (!res.ok) {
              drawer.textContent = errText(res.error);
              return;
            }
            loadedTracks = res.tracks;
            if (!m.track_count && loadedTracks.length) {
              m.track_count = loadedTracks.length;
              updateCountPill(cntPill, m.track_count, target);
            }
          }
          await renderDrawer();
        };
        btns.appendChild(bPrev);
      }

      const bFill = el('button', 'btn sm primary', tr('Fill', 'Подставить'));
      bFill.type = 'button';
      bFill.onclick = async () => {
        applyAlbumFields(m);
        if (isFolder && m.ref_id) {
          setTagMsg(tr('Album fields filled — loading track preview…', 'Поля альбома заполнены — загрузка треклиста…'));
          let tracks = loadedTracks;
          if (!tracks) {
            const res = await fetchTracklist(m.source, m.ref_id);
            if (!res.ok) {
              setTagMsg(`${tr('Album fields filled (tracklist unavailable', 'Поля альбома заполнены (треклист недоступен')}: ${res.error})`);
              return;
            }
            tracks = res.tracks;
            loadedTracks = tracks;
            if (!m.track_count && tracks.length) {
              m.track_count = tracks.length;
              updateCountPill(cntPill, m.track_count, target);
            }
          }
          const locals = await ensureLocalTracks(target);
          setPending(m, tracks, locals, null);
        } else {
          setTagMsg(tr('Fields filled — click Save Tags to write into file.', 'Поля заполнены — нажмите «Сохранить теги» для записи в файл.'));
        }
      };
      btns.appendChild(bFill);

      head.append(covBox, txt, btns);
      card.append(head, drawer);
      container.appendChild(card);
    });
  }

  function getPendingTrackEdits() {
    if (!pending || !pending.applyMaster || !pending.plan) return null;
    const out = [];
    pending.plan.rows.forEach((r) => {
      if (!r.checked || r.readonly || !r.online || !r.local || !r.local.id) return;
      const item = {
        id: r.local.id,
        title: r.online.title,
        track_no: r.online.track_no > 0 ? r.online.track_no : 0,
        disc_no: r.online.disc_no > 0 ? r.online.disc_no : 1,
      };
      if (pending.applyArtist && r.online.artist) item.artist = r.online.artist;
      out.push(item);
    });
    return out.length ? out : null;
  }

  function clearPending() {
    pending = null;
    const { $ } = getCtx();
    const box = $('music-track-fill-box');
    if (box) {
      box.textContent = '';
      box.classList.add('hidden');
    }
  }

  function onSaved() {
    clearPending();
  }

  window.__korraMusicTagPreview = {
    renderMatches,
    getPendingTrackEdits,
    clearPending,
    onSaved,
    matchTracks,
    normText,
  };
})();
