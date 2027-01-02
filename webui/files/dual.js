(() => {
  'use strict';

  const ST_KEY = 'korra_fm_dual_state';
  const PAGE_SZ = 200;
  const DND_MIME = 'application/x-korra-fm';
  const IMG_RE = /\.(jpe?g|png|gif|webp|avif|bmp)$/i;

  const ctx = () => window.__korraFmCtx;
  const tr = (en, ru) => ctx().tr(en, ru);
  const mk = (tag, cls, txt) => {
    const el = document.createElement(tag);
    if (cls) el.className = cls;
    if (txt !== undefined && txt !== null) el.textContent = txt;
    return el;
  };
  const baseName = (p) => (String(p || '/').replace(/\/+$/, '').split('/').filter(Boolean).pop() || '/');
  const parentDir = (p) => {
    const clean = String(p || '/').replace(/\/+$/, '');
    if (!clean || clean === '/') return '/';
    const idx = clean.lastIndexOf('/');
    return idx <= 0 ? '/' : clean.slice(0, idx);
  };
  const joinPath = (dir, name) => (dir === '/' ? `/${name}` : `${dir}/${name}`);

  let rootEl = null;
  let activeIdx = 0;
  let inited = false;
  let barRefs = null;
  let panes = [];
  let saved = loadSaved();

  function loadSaved() {
    try {
      const s = JSON.parse(localStorage.getItem(ST_KEY) || '{}');
      if (s && Array.isArray(s.panes) && s.panes.length === 2) return s;
    } catch (_) {}
    return {
      active: 0,
      panes: [
        { path: '/', view: 'list', sort: 'name', dir: 'asc' },
        { path: '/', view: 'list', sort: 'name', dir: 'asc' },
      ],
    };
  }

  function persist() {
    if (panes.length !== 2) return;
    const data = {
      active: activeIdx,
      panes: panes.map((p) => ({ path: p.path, view: p.view, sort: p.sort, dir: p.dir })),
    };
    try { localStorage.setItem(ST_KEY, JSON.stringify(data)); } catch (_) {}
  }

  function makePane(idx, init) {
    const p = {
      idx,
      path: init.path || '/',
      root: init.root === 'sd' ? 'sd' : 'ssd',
      view: init.view === 'grid' ? 'grid' : 'list',
      sort: ['name', 'size', 'mtime'].includes(init.sort) ? init.sort : 'name',
      dir: init.dir === 'desc' ? 'desc' : 'asc',
      offset: 0,
      total: 0,
      entries: [],
      rendered: [],
      selected: new Set(),
      lastIdx: -1,
      inSearch: false,
      searchOpen: false,
      searchQ: '',
      searchTimer: null,
      searchTrunc: false,
      searchTotal: 0,
      seq: 0,
      ac: null,
      dragDepth: 0,
      busy: false,
      el: {},
    };
    buildPaneDom(p);
    return p;
  }

  function buildPaneDom(p) {
    const sec = mk('section', 'fmd-pane');
    sec.dataset.pane = String(p.idx);
    sec.addEventListener('pointerdown', () => setActive(p.idx));

    const head = mk('div', 'fmd-head');
    const top = mk('div', 'fmd-head-top');

    const upB = mk('button', 'btn sm ghost', '↑');
    upB.type = 'button';
    upB.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); goUp(p); };

    const tw = mk('div', 'fmd-title-wrap');
    const trow = mk('div', 'fmd-title-row');
    const title = mk('span', 'fmd-title', '/');
    const ro = mk('span', 'fmd-ro hidden', tr('RO', 'Чтение'));
    trow.append(title, ro);
    const sub = mk('span', 'fmd-sub', '—');
    tw.append(trow, sub);

    const rootSw = mk('div', 'fmd-root-sw hidden');
    const rSsd = mk('button', '', 'SSD');
    rSsd.type = 'button';
    rSsd.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); switchRoot(p, 'ssd'); };
    const rSd = mk('button', '', 'SD');
    rSd.type = 'button';
    rSd.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); switchRoot(p, 'sd'); };
    rootSw.append(rSsd, rSd);

    const hacts = mk('div', 'fmd-hacts');
    const sBtn = mk('button', 'btn sm ghost', '🔍');
    sBtn.type = 'button';
    sBtn.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); toggleSearch(p); };

    const vBtn = mk('button', 'btn sm ghost', p.view === 'grid' ? '☰' : '⊞');
    vBtn.type = 'button';
    vBtn.onclick = (ev) => {
      ev.stopPropagation();
      setActive(p.idx);
      p.view = p.view === 'grid' ? 'list' : 'grid';
      persist();
      renderPane(p);
    };

    const mkB = mk('button', 'btn sm ghost', '+');
    mkB.type = 'button';
    mkB.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); mkdirPane(p); };

    const upFileIn = mk('input');
    upFileIn.type = 'file';
    upFileIn.multiple = true;
    upFileIn.hidden = true;
    upFileIn.onchange = () => uploadToPane(p, upFileIn.files, upFileIn);

    const uplL = mk('label', 'btn sm ghost', '⬆');
    uplL.style.cursor = 'pointer';
    uplL.appendChild(upFileIn);
    uplL.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); };

    const refB = mk('button', 'btn sm ghost', '↻');
    refB.type = 'button';
    refB.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); reloadPane(p); };

    hacts.append(sBtn, vBtn, mkB, uplL, refB);
    top.append(upB, tw, rootSw, hacts);

    const sRow = mk('div', 'fmd-search-row hidden');
    const sIn = mk('input', 'fmd-search-in');
    sIn.type = 'search';
    sIn.autocomplete = 'off';
    sIn.spellcheck = false;
    sIn.oninput = () => {
      clearTimeout(p.searchTimer);
      p.searchTimer = setTimeout(() => runSearch(p), 220);
    };
    sIn.onkeydown = (ev) => {
      if (ev.key === 'Escape') { ev.stopPropagation(); closeSearch(p, true); }
    };
    const sClr = mk('button', 'btn sm ghost', '×');
    sClr.type = 'button';
    sClr.onclick = () => closeSearch(p, true);
    sRow.append(sIn, sClr);

    const crumbs = mk('div', 'fmd-crumbs');

    const subh = mk('div', 'fmd-subhead');
    const selAll = mk('input');
    selAll.type = 'checkbox';
    selAll.onchange = () => {
      setActive(p.idx);
      if (selAll.checked) p.rendered.forEach((e) => p.selected.add(e.path));
      else p.selected.clear();
      syncSelection(p);
    };
    const sorts = mk('div', 'fmd-sorts');
    const sortBtns = {};
    ['name', 'size', 'mtime'].forEach((k) => {
      const b = mk('button', 'fmd-sort', '');
      b.type = 'button';
      b.onclick = () => {
        setActive(p.idx);
        if (p.sort === k) p.dir = p.dir === 'asc' ? 'desc' : 'asc';
        else { p.sort = k; p.dir = 'asc'; }
        persist();
        if (p.inSearch) renderPane(p); else loadPane(p, p.path, 0);
      };
      sortBtns[k] = b;
      sorts.appendChild(b);
    });
    subh.append(selAll, sorts);

    head.append(top, sRow, crumbs, subh);

    const progLbl = mk('div', 'fmd-prog-lbl hidden', '');
    const prog = mk('div', 'fmd-prog hidden');
    const progFill = mk('div');
    prog.appendChild(progFill);

    const body = mk('div', 'fmd-body');
    const dropOv = mk('div', 'fmd-drop-ov hidden', '');

    const fab = mk('div', 'fmd-fab hidden');
    const fabClr = mk('button', 'btn sm ghost', '×');
    fabClr.type = 'button';
    fabClr.onclick = () => { p.selected.clear(); syncSelection(p); };
    const fabInfo = mk('div', 'fmd-fab-info');
    const fabCnt = mk('span', 'fmd-fab-cnt', '0');
    const fabSz = mk('span', 'fmd-fab-sz', '');
    fabInfo.append(fabCnt, fabSz);
    const other = 1 - p.idx;
    const copyB = mk('button', 'btn sm primary', '');
    copyB.type = 'button';
    copyB.onclick = () => transferSelected(p.idx, other, 'copy');
    const moveB = mk('button', 'btn sm', '');
    moveB.type = 'button';
    moveB.onclick = () => transferSelected(p.idx, other, 'move');
    const renB = mk('button', 'btn sm ghost', '✎');
    renB.type = 'button';
    renB.onclick = () => renameSelected(p);
    const infoB = mk('button', 'btn sm ghost', 'ℹ');
    infoB.type = 'button';
    infoB.onclick = () => infoSelected(p);
    const dlB = mk('button', 'btn sm ghost', '↓');
    dlB.type = 'button';
    dlB.onclick = () => downloadSelected(p);
    const delB = mk('button', 'btn sm danger', '🗑');
    delB.type = 'button';
    delB.onclick = () => deleteSelected(p);
    fab.append(fabClr, fabInfo, copyB, moveB, renB, infoB, dlB, delB);

    bindPaneDrop(sec, p);
    sec.append(head, progLbl, prog, body, dropOv, fab);

    p.el = {
      sec, upB, title, ro, sub, rootSw, rSsd, rSd, sBtn, vBtn, mkB, uplL, refB,
      sRow, sIn, sClr, crumbs, selAll, sortBtns, progLbl, prog, progFill,
      body, dropOv, fab, fabClr, fabCnt, fabSz, copyB, moveB, renB, infoB, dlB, delB,
    };
  }

  function hasInternalDrag(ev) {
    return !!(ev.dataTransfer && Array.from(ev.dataTransfer.types || []).includes(DND_MIME));
  }

  function hasExternalFiles(ev) {
    return !!(ev.dataTransfer && Array.from(ev.dataTransfer.types || []).includes('Files') && !hasInternalDrag(ev));
  }

  function readDragPayload(ev) {
    try {
      const raw = ev.dataTransfer.getData(DND_MIME);
      if (!raw) return null;
      const d = JSON.parse(raw);
      return d && Array.isArray(d.items) && d.items.length ? d : null;
    } catch (_) {
      return null;
    }
  }

  function bindPaneDrop(sec, p) {
    sec.addEventListener('dragenter', (ev) => {
      if (!hasInternalDrag(ev) && !hasExternalFiles(ev)) return;
      if (hasExternalFiles(ev) && p.root === 'sd') return;
      ev.preventDefault();
      p.dragDepth++;
      sec.classList.add('drag-over');
      updateDropOverlay(p, ev);
    });
    sec.addEventListener('dragover', (ev) => {
      if (!hasInternalDrag(ev) && !hasExternalFiles(ev)) return;
      if (hasExternalFiles(ev) && p.root === 'sd') return;
      ev.preventDefault();
      if (ev.dataTransfer) {
        ev.dataTransfer.dropEffect = hasExternalFiles(ev) || ev.ctrlKey || ev.altKey ? 'copy' : 'move';
      }
      updateDropOverlay(p, ev);
    });
    sec.addEventListener('dragleave', () => {
      p.dragDepth = Math.max(0, p.dragDepth - 1);
      if (p.dragDepth === 0) {
        sec.classList.remove('drag-over');
        p.el.dropOv.classList.add('hidden');
      }
    });
    sec.addEventListener('drop', (ev) => {
      p.dragDepth = 0;
      sec.classList.remove('drag-over');
      p.el.dropOv.classList.add('hidden');
      if (hasInternalDrag(ev)) {
        ev.preventDefault();
        const d = readDragPayload(ev);
        if (!d) return;
        const mode = (ev.ctrlKey || ev.altKey) ? 'copy' : 'move';
        transferItems(d.srcIdx, p.idx, mode, d.items, p.path);
        return;
      }
      if (hasExternalFiles(ev) && p.root !== 'sd') {
        ev.preventDefault();
        if (ev.dataTransfer.files && ev.dataTransfer.files.length) uploadToPane(p, ev.dataTransfer.files);
      }
    });
  }

  function updateDropOverlay(p, ev) {
    if (hasExternalFiles(ev)) {
      p.el.dropOv.textContent = tr(`Drop to upload into ${p.path}`, `Перетащите для загрузки в ${p.path}`);
      p.el.dropOv.classList.remove('hidden');
      return;
    }
    if (p.root === 'sd') {
      p.el.dropOv.textContent = tr('SD card is read-only', 'SD-карта только для чтения');
      p.el.dropOv.classList.remove('hidden');
      return;
    }
    const mode = (ev.ctrlKey || ev.altKey) ? tr('Copy', 'Копировать') : tr('Move', 'Переместить');
    p.el.dropOv.textContent = `${mode} → ${p.path} (${tr('Ctrl/Alt = Copy', 'Ctrl/Alt = Копировать')})`;
    p.el.dropOv.classList.remove('hidden');
  }

  function bindDirDrop(node, p, dirPath) {
    node.addEventListener('dragover', (ev) => {
      if (!hasInternalDrag(ev) || p.root === 'sd') return;
      ev.preventDefault();
      ev.stopPropagation();
      node.classList.add('drop-hi');
      p.el.dropOv.classList.add('hidden');
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = (ev.ctrlKey || ev.altKey) ? 'copy' : 'move';
    });
    node.addEventListener('dragleave', () => node.classList.remove('drop-hi'));
    node.addEventListener('drop', (ev) => {
      if (!hasInternalDrag(ev)) return;
      ev.preventDefault();
      ev.stopPropagation();
      node.classList.remove('drop-hi');
      p.dragDepth = 0;
      p.el.sec.classList.remove('drag-over');
      p.el.dropOv.classList.add('hidden');
      const d = readDragPayload(ev);
      if (!d) return;
      transferItems(d.srcIdx, p.idx, (ev.ctrlKey || ev.altKey) ? 'copy' : 'move', d.items, dirPath);
    });
  }

  function bindDragStart(node, p, entry) {
    if (p.root === 'sd') return;
    node.draggable = true;
    node.addEventListener('dragstart', (ev) => {
      if (!ev.dataTransfer) return;
      const items = p.selected.has(entry.path)
        ? p.rendered.filter((e) => p.selected.has(e.path)).map((e) => ({ path: e.path, name: e.name, type: e.type }))
        : [{ path: entry.path, name: entry.name, type: entry.type }];
      ev.dataTransfer.setData(DND_MIME, JSON.stringify({ srcIdx: p.idx, items }));
      ev.dataTransfer.effectAllowed = 'copyMove';
    });
  }

  function buildBar() {
    const bar = mk('div', 'fmd-bar');
    const left = mk('div', 'fmd-bar-l');
    const exitB = mk('button', 'btn sm', '');
    exitB.type = 'button';
    exitB.onclick = () => ctx().exitDual();
    const swapB = mk('button', 'btn sm ghost', '');
    swapB.type = 'button';
    swapB.onclick = swapPanes;
    const sameB = mk('button', 'btn sm ghost', '');
    sameB.type = 'button';
    sameB.onclick = syncSameFolder;
    left.append(exitB, swapB, sameB);

    const mob = mk('div', 'fmd-mob-tabs');
    const mTabs = [0, 1].map((i) => {
      const b = mk('button', 'btn sm ghost fmd-mob-tab', '');
      b.type = 'button';
      b.onclick = () => setActive(i);
      mob.appendChild(b);
      return b;
    });

    const right = mk('div', 'fmd-bar-r');
    const hidL = mk('label', 'row muted');
    hidL.style.cssText = 'font-size:12px;cursor:pointer;white-space:nowrap';
    const hidC = mk('input');
    hidC.type = 'checkbox';
    hidC.checked = ctx().getShowHidden();
    hidC.onchange = () => { ctx().setShowHidden(hidC.checked); refreshBoth(); };
    const hidT = mk('span', '', '');
    hidL.append(hidC, hidT);

    const trashB = mk('button', 'btn sm ghost', '🗑');
    trashB.type = 'button';
    trashB.onclick = () => ctx().openTrash();

    right.append(hidL, trashB);
    bar.append(left, mob, right);
    barRefs = { bar, exitB, swapB, sameB, mTabs, hidC, hidT, trashB };
    return bar;
  }

  function relabel() {
    if (!barRefs) return;
    barRefs.exitB.textContent = tr('← Single panel', '← Одна панель');
    barRefs.exitB.title = tr('Exit dual panel (Alt+2)', 'Выйти из двух панелей (Alt+2)');
    barRefs.swapB.textContent = tr('⇄ Swap', '⇄ Поменять');
    barRefs.sameB.textContent = tr('= Same folder', '= Та же папка');
    barRefs.hidT.textContent = tr('Hidden', 'Скрытые');
    barRefs.hidC.checked = ctx().getShowHidden();
    const tc = ctx().getTrashCount();
    barRefs.trashB.textContent = tc ? `🗑 ${tc}` : '🗑';
    barRefs.trashB.title = tr('Trash', 'Корзина');

    panes.forEach((p) => {
      p.el.upB.title = tr('Up (Backspace)', 'Вверх (Backspace)');
      p.el.sBtn.title = tr('Search (/)', 'Поиск (/)');
      p.el.mkB.title = tr('New folder', 'Новая папка');
      p.el.uplL.title = tr('Upload files', 'Загрузить файлы');
      p.el.refB.title = tr('Refresh', 'Обновить');
      p.el.sIn.placeholder = tr('Search in folder…', 'Поиск в папке…');
      p.el.sClr.title = tr('Clear search', 'Сбросить поиск');
      p.el.selAll.title = tr('Select all', 'Выбрать все');
      p.el.ro.textContent = tr('RO', 'Чтение');
      p.el.fabClr.title = tr('Clear selection', 'Снять выделение');
      p.el.renB.title = tr('Rename', 'Переименовать');
      p.el.infoB.title = tr('Info / Folder size', 'Инфо / Размер папки');
      p.el.dlB.title = tr('Download', 'Скачать');
      p.el.delB.title = tr('Delete (Trash)', 'Удалить (в корзину)');
      p.el.copyB.textContent = p.idx === 0 ? tr('Copy →', 'Копир. →') : tr('← Copy', '← Копир.');
      p.el.moveB.textContent = p.idx === 0 ? tr('Move →', 'Перен. →') : tr('← Move', '← Перен.');
      renderPane(p);
    });
    updateMobTabs();
  }

  function updateMobTabs() {
    if (!barRefs || panes.length !== 2) return;
    panes.forEach((p, i) => {
      const b = barRefs.mTabs[i];
      b.classList.toggle('active-toggle', i === activeIdx);
      b.textContent = '';
      const nm = p.path === '/' ? (p.root === 'sd' ? 'SD' : '/') : baseName(p.path);
      const cnt = p.selected.size ? ` (${p.selected.size})` : '';
      b.appendChild(mk('span', '', `${i === 0 ? 'L' : 'R'}: ${nm}${cnt}`));
    });
  }

  function setActive(idx) {
    if (idx !== 0 && idx !== 1) return;
    activeIdx = idx;
    panes.forEach((p, i) => p.el.sec.classList.toggle('active', i === activeIdx));
    updateMobTabs();
    persist();
  }

  function updateSdUi() {
    const sd = ctx().getSdState() || {};
    const showSw = !!(sd.present || sd.mounted);
    panes.forEach((p) => {
      p.el.rootSw.classList.toggle('hidden', !showSw && p.root !== 'sd');
      p.el.rSsd.classList.toggle('act', p.root === 'ssd');
      p.el.rSd.classList.toggle('act', p.root === 'sd');
      p.el.rSd.disabled = !sd.present && !sd.mounted;
      p.el.ro.classList.toggle('hidden', p.root !== 'sd');
      p.el.mkB.classList.toggle('hidden', p.root === 'sd');
      p.el.uplL.classList.toggle('hidden', p.root === 'sd');
      if (!sd.mounted && p.root === 'sd') {
        p.root = 'ssd';
        p.path = '/';
        p.selected.clear();
        loadPane(p, '/', 0);
      }
    });
  }

  async function switchRoot(p, nextRoot) {
    if (nextRoot === p.root) return;
    if (nextRoot === 'sd' && !(ctx().getSdState() || {}).mounted) {
      const ok = await ctx().mountSdCard();
      if (!ok) return;
    }
    p.root = nextRoot;
    p.path = '/';
    p.offset = 0;
    p.selected.clear();
    closeSearch(p, false);
    updateSdUi();
    loadPane(p, '/', 0);
  }

  function setProgress(p, label, pct) {
    if (label === null) {
      p.el.progLbl.classList.add('hidden');
      p.el.prog.classList.add('hidden');
      p.el.progFill.style.width = '0%';
      return;
    }
    p.el.progLbl.textContent = label;
    p.el.progLbl.classList.remove('hidden');
    p.el.prog.classList.remove('hidden');
    p.el.progFill.style.width = `${Math.max(0, Math.min(100, Math.round(pct)))}%`;
  }

  function renderCrumbs(p) {
    const box = p.el.crumbs;
    box.textContent = '';
    const r = mk('button', 'fmd-crumb' + (p.path === '/' ? ' cur' : ''), p.root === 'sd' ? '💾 SD' : '🏠');
    r.type = 'button';
    r.onclick = () => { closeSearch(p, false); loadPane(p, '/', 0); };
    box.appendChild(r);
    const segs = p.path.split('/').filter(Boolean);
    let acc = '';
    segs.forEach((seg, i) => {
      acc += `/${seg}`;
      const dst = acc;
      box.appendChild(mk('span', 'fmd-csep', '›'));
      const b = mk('button', 'fmd-crumb' + (i === segs.length - 1 ? ' cur' : ''), seg);
      b.type = 'button';
      b.onclick = () => { closeSearch(p, false); loadPane(p, dst, 0); };
      box.appendChild(b);
    });
  }

  function syncSelection(p) {
    p.el.body.querySelectorAll('[data-fmd-path]').forEach((node) => {
      const sel = p.selected.has(node.dataset.fmdPath);
      node.classList.toggle('sel', sel);
      const chk = node.querySelector('input[type="checkbox"]');
      if (chk) chk.checked = sel;
    });
    const selItems = p.rendered.filter((e) => p.selected.has(e.path));
    const n = selItems.length;
    p.el.selAll.checked = p.rendered.length > 0 && n === p.rendered.length;
    if (n === 0) {
      p.el.fab.classList.add('hidden');
      updateMobTabs();
      return;
    }
    const bytes = selItems.reduce((s, e) => s + (e.type === 'dir' ? 0 : Number(e.size || 0)), 0);
    const hasDir = selItems.some((e) => e.type === 'dir');
    p.el.fabCnt.textContent = `${n} ${tr('selected', 'выбрано')}`;
    p.el.fabSz.textContent = bytes > 0 ? ctx().fmtBytes(bytes) + (hasDir ? '+' : '') : (hasDir ? tr('Folder(s)', 'Папка(и)') : '');
    const ro = p.root === 'sd';
    const otherRo = panes[1 - p.idx].root === 'sd';
    p.el.copyB.classList.toggle('hidden', otherRo || ro);
    p.el.moveB.classList.toggle('hidden', otherRo || ro);
    p.el.renB.classList.toggle('hidden', ro || n !== 1);
    p.el.infoB.classList.toggle('hidden', n !== 1);
    p.el.dlB.classList.toggle('hidden', !(n === 1 && selItems[0].type !== 'dir'));
    p.el.delB.classList.toggle('hidden', ro);
    p.el.fab.classList.remove('hidden');
    updateMobTabs();
  }

  function toggleSelect(p, idx, checked, shiftKey) {
    if (shiftKey && p.lastIdx >= 0 && p.lastIdx < p.rendered.length) {
      const a = Math.min(p.lastIdx, idx), b = Math.max(p.lastIdx, idx);
      for (let i = a; i <= b; i++) {
        if (checked) p.selected.add(p.rendered[i].path);
        else p.selected.delete(p.rendered[i].path);
      }
    } else if (p.rendered[idx]) {
      if (checked) p.selected.add(p.rendered[idx].path);
      else p.selected.delete(p.rendered[idx].path);
    }
    p.lastIdx = idx;
    syncSelection(p);
  }

  function renderPane(p) {
    const rqs = p.root === 'sd' ? '&root=sd' : '';
    p.el.title.textContent = p.path === '/' ? (p.root === 'sd' ? tr('SD Card', 'SD-карта') : tr('Internal SSD', 'SSD')) : baseName(p.path);
    p.el.upB.disabled = p.path === '/' && !p.inSearch;
    p.el.vBtn.textContent = p.view === 'grid' ? '☰' : '⊞';
    p.el.vBtn.title = p.view === 'grid' ? tr('List view', 'Список') : tr('Grid view', 'Сетка');

    const labels = {
      name: tr('Name', 'Имя'),
      size: tr('Size', 'Размер'),
      mtime: tr('Modified', 'Изменён'),
    };
    ['name', 'size', 'mtime'].forEach((k) => {
      const arr = p.sort === k ? (p.dir === 'asc' ? ' ▲' : ' ▼') : '';
      p.el.sortBtns[k].textContent = labels[k] + arr;
      p.el.sortBtns[k].classList.toggle('act', p.sort === k);
    });

    const entries = p.inSearch
      ? p.entries.filter((e) => ctx().getShowHidden() || !e.name.startsWith('.'))
      : p.entries.slice();
    if (p.inSearch) {
      const mul = p.dir === 'asc' ? 1 : -1;
      entries.sort((a, b) => {
        if (a.type !== b.type) return a.type === 'dir' ? -1 : 1;
        if (p.sort === 'size') return ((a.size || 0) - (b.size || 0)) * mul;
        if (p.sort === 'mtime') return ((a.mtime || 0) - (b.mtime || 0)) * mul;
        return a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' }) * mul;
      });
    }
    p.rendered = entries;

    if (p.inSearch) {
      p.el.sub.textContent = `${p.searchTotal}${p.searchTrunc ? '+' : ''} ${tr('results', 'найд.')}`;
    } else {
      const dirs = entries.filter((e) => e.type === 'dir').length;
      const files = entries.length - dirs;
      const pageHint = p.total > PAGE_SZ ? ` · ${p.total} ${tr('total', 'всего')}` : '';
      p.el.sub.textContent = `${dirs} ${tr('folders', 'пап.')}, ${files} ${tr('files', 'ф.')}${pageHint}`;
    }

    renderCrumbs(p);
    const body = p.el.body;
    body.textContent = '';

    if (!entries.length) {
      body.appendChild(mk('div', 'fmd-empty', p.inSearch ? tr('No matches', 'Ничего не найдено') : tr('Empty folder', 'Папка пуста')));
      syncSelection(p);
      return;
    }

    const frag = document.createDocumentFragment();
    if (p.view === 'list') {
      const list = mk('div', 'fmd-list');
      entries.forEach((e, idx) => {
        const isDir = e.type === 'dir';
        const row = mk('div', 'fmd-row' + (isDir ? ' is-dir' : '') + (p.selected.has(e.path) ? ' sel' : ''));
        row.dataset.fmdPath = e.path;

        const chk = mk('input');
        chk.type = 'checkbox';
        chk.checked = p.selected.has(e.path);
        chk.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); toggleSelect(p, idx, chk.checked, ev.shiftKey); };

        const tile = mk('div', 'fmd-tile');
        if (!isDir && IMG_RE.test(e.name)) {
          const img = mk('img');
          img.loading = 'lazy';
          img.decoding = 'async';
          img.alt = '';
          img.src = `/api/files/thumb?path=${encodeURIComponent(e.path)}${rqs}`;
          img.onerror = () => { img.remove(); tile.textContent = ctx().fmIcon(e); };
          tile.appendChild(img);
        } else {
          tile.textContent = ctx().fmIcon(e);
        }

        const rm = mk('div', 'fmd-rmain');
        const nm = mk('div', 'fmd-rname', e.name);
        nm.title = e.path;
        const metaTxt = p.inSearch && e.dir
          ? `${e.dir} · ${isDir ? tr('Folder', 'Папка') : ctx().fmtBytes(e.size)}`
          : (isDir ? tr('Folder', 'Папка') : ctx().fmtBytes(e.size));
        rm.append(nm, mk('div', 'fmd-rmeta', metaTxt));

        const dt = mk('div', 'fmd-rdate', ctx().fmFmtDate(e.mtime));
        const ib = mk('button', 'btn sm ghost fmd-rinfo', 'ℹ');
        ib.type = 'button';
        ib.title = tr('Info / Folder size', 'Инфо / Размер папки');
        ib.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); ctx().showInfo({ path: e.path, name: e.name, type: e.type }, { root: p.root }); };

        row.onclick = () => {
          setActive(p.idx);
          if (isDir) { closeSearch(p, false); loadPane(p, e.path, 0); }
          else ctx().openPreview(e, { root: p.root, entries: p.rendered });
        };

        bindDragStart(row, p, e);
        if (isDir) bindDirDrop(row, p, e.path);

        row.append(chk, tile, rm, dt, ib);
        list.appendChild(row);
      });
      frag.appendChild(list);
    } else {
      const grid = mk('div', 'fmd-grid');
      entries.forEach((e, idx) => {
        const isDir = e.type === 'dir';
        const card = mk('div', 'fmd-card' + (isDir ? ' is-dir' : '') + (p.selected.has(e.path) ? ' sel' : ''));
        card.dataset.fmdPath = e.path;

        const chk = mk('input', 'fmd-card-chk');
        chk.type = 'checkbox';
        chk.checked = p.selected.has(e.path);
        chk.onclick = (ev) => { ev.stopPropagation(); setActive(p.idx); toggleSelect(p, idx, chk.checked, ev.shiftKey); };

        const th = mk('div', 'fmd-card-th');
        if (!isDir && IMG_RE.test(e.name)) {
          const img = mk('img');
          img.loading = 'lazy';
          img.decoding = 'async';
          img.alt = '';
          img.src = `/api/files/thumb?path=${encodeURIComponent(e.path)}${rqs}`;
          img.onerror = () => { img.remove(); th.textContent = ctx().fmIcon(e); };
          th.appendChild(img);
        } else {
          th.textContent = ctx().fmIcon(e);
        }

        const nm = mk('div', 'fmd-card-nm', e.name);
        nm.title = e.path;
        const mt = mk('div', 'fmd-card-mt', isDir ? tr('Folder', 'Папка') : ctx().fmtBytes(e.size));

        card.onclick = () => {
          setActive(p.idx);
          if (isDir) { closeSearch(p, false); loadPane(p, e.path, 0); }
          else ctx().openPreview(e, { root: p.root, entries: p.rendered });
        };

        bindDragStart(card, p, e);
        if (isDir) bindDirDrop(card, p, e.path);

        card.append(chk, th, nm, mt);
        grid.appendChild(card);
      });
      frag.appendChild(grid);
    }

    if (!p.inSearch && p.total > PAGE_SZ) {
      const pg = mk('div', 'fmd-pager');
      const pages = Math.max(1, Math.ceil(p.total / PAGE_SZ));
      const cur = Math.floor(p.offset / PAGE_SZ) + 1;
      const addB = (lbl, target, act) => {
        const b = mk('button', act ? 'btn sm primary' : 'btn sm ghost', lbl);
        b.type = 'button';
        b.style.minWidth = '30px';
        if (!act) b.onclick = () => { loadPane(p, p.path, (target - 1) * PAGE_SZ); p.el.body.scrollTop = 0; };
        pg.appendChild(b);
      };
      if (cur > 1) addB('‹', cur - 1, false);
      const st = Math.max(1, cur - 2), en = Math.min(pages, st + 4);
      for (let i = st; i <= en; i++) addB(String(i), i, i === cur);
      if (cur < pages) addB('›', cur + 1, false);
      frag.appendChild(pg);
    }

    body.appendChild(frag);
    syncSelection(p);
  }

  async function loadPane(p, nextPath, offset) {
    const target = nextPath || '/';
    const off = typeof offset === 'number' ? Math.max(0, offset) : (target === p.path ? p.offset : 0);
    const mySeq = ++p.seq;
    if (p.ac) { try { p.ac.abort(); } catch (_) {} }
    p.ac = new AbortController();
    const rqs = p.root === 'sd' ? '&root=sd' : '';
    const hid = ctx().getShowHidden() ? 1 : 0;
    const req = (o) => ctx().api(
      `/api/files/list?path=${encodeURIComponent(target)}&offset=${o}&limit=${PAGE_SZ}&sort=${encodeURIComponent(p.sort)}&dir=${encodeURIComponent(p.dir)}&hidden=${hid}${rqs}`,
      { signal: p.ac.signal }
    );
    let d;
    try { d = await req(off); } catch (e) { if (e && e.name === 'AbortError') return; return; }
    if (mySeq !== p.seq) return;
    if (!d || !d.ok) {
      if (d && d.error === 'sd_not_mounted' && p.root === 'sd') ctx().refreshSdStatus();
      else if (target !== '/') loadPane(p, '/', 0);
      return;
    }
    let tot = d.total || 0;
    let useOff = off;
    if (off > 0 && off >= tot) {
      useOff = Math.max(0, Math.floor((Math.max(1, tot) - 1) / PAGE_SZ) * PAGE_SZ);
      try { d = await req(useOff); } catch (e) { if (e && e.name === 'AbortError') return; return; }
      if (mySeq !== p.seq || !d || !d.ok) return;
      tot = d.total || 0;
    }
    p.path = target;
    p.offset = useOff;
    p.total = tot;
    p.inSearch = false;
    p.selected.clear();
    p.lastIdx = -1;
    p.entries = ((d && d.entries) || []).map((e) => ({ ...e, path: joinPath(target, e.name) }));
    persist();
    renderPane(p);
    updateMobTabs();
  }

  function reloadPane(p) {
    if (p.inSearch) runSearch(p);
    else loadPane(p, p.path, p.offset);
  }

  function refreshBoth() {
    panes.forEach((p) => reloadPane(p));
    ctx().refreshFmTrash(false).then(() => {
      if (!barRefs) return;
      const tc = ctx().getTrashCount();
      barRefs.trashB.textContent = tc ? `🗑 ${tc}` : '🗑';
    }).catch(() => {});
  }

  function goUp(p) {
    if (p.inSearch) { closeSearch(p, true); return; }
    if (p.path === '/') return;
    loadPane(p, parentDir(p.path), 0);
  }

  function toggleSearch(p) {
    p.searchOpen = !p.searchOpen;
    p.el.sRow.classList.toggle('hidden', !p.searchOpen);
    p.el.sBtn.classList.toggle('active-toggle', p.searchOpen);
    if (p.searchOpen) p.el.sIn.focus();
    else closeSearch(p, true);
  }

  function closeSearch(p, reload) {
    clearTimeout(p.searchTimer);
    const was = p.inSearch;
    p.inSearch = false;
    p.searchOpen = false;
    p.searchQ = '';
    p.el.sIn.value = '';
    p.el.sRow.classList.add('hidden');
    p.el.sBtn.classList.remove('active-toggle');
    if (reload && was) loadPane(p, p.path, p.offset);
  }

  async function runSearch(p) {
    const q = (p.el.sIn.value || '').trim();
    p.searchQ = q;
    if (!q) {
      if (p.inSearch) { p.inSearch = false; loadPane(p, p.path, p.offset); }
      return;
    }
    const mySeq = ++p.seq;
    if (p.ac) { try { p.ac.abort(); } catch (_) {} }
    p.ac = new AbortController();
    p.inSearch = true;
    p.selected.clear();
    p.el.sub.textContent = tr('Searching…', 'Поиск…');
    const rqs = p.root === 'sd' ? '&root=sd' : '';
    const hid = ctx().getShowHidden() ? 1 : 0;
    let d;
    try {
      d = await ctx().api(
        `/api/files/search?path=${encodeURIComponent(p.path)}&q=${encodeURIComponent(q)}&type=all&hidden=${hid}&recursive=1&limit=200${rqs}`,
        { signal: p.ac.signal }
      );
    } catch (e) { if (e && e.name === 'AbortError') return; return; }
    if (mySeq !== p.seq || !d || !d.ok) return;
    p.entries = d.entries || [];
    p.searchTotal = d.total || 0;
    p.searchTrunc = !!d.truncated;
    renderPane(p);
  }

  async function mkdirPane(p) {
    if (p.root === 'sd') return;
    const name = (prompt(tr('Folder name:', 'Имя папки:')) || '').trim();
    if (!name || name.includes('/') || name === '.' || name === '..') return;
    const parentPath = p.path;
    const dst = joinPath(parentPath, name);
    const r = await ctx().api('/api/files/mkdir', { method: 'POST', body: JSON.stringify({ path: dst }) });
    if (r && r.ok) {
      if (p.inSearch || p.searchOpen) closeSearch(p, false);
      loadPane(p, dst, 0);
      const other = panes[1 - p.idx];
      if (other && other.root === 'ssd' && (other.path === parentPath || other.inSearch)) reloadPane(other);
    } else {
      ctx().toast(`${tr('Error', 'Ошибка')}: ${(r && r.error) || 'mkdir_failed'}`, 'err');
    }
  }

  async function uploadToPane(p, fileList, inp) {
    const files = Array.from(fileList || []);
    if (!files.length || p.root === 'sd' || p.busy) return;
    p.busy = true;
    try {
      for (let i = 0; i < files.length; i++) {
        const f = files[i];
        const dst = joinPath(p.path, f.name);
        setProgress(p, `${tr('Uploading', 'Загрузка')} (${i + 1}/${files.length}): ${f.name}`, 0);
        await new Promise((resolve) => {
          const xhr = new XMLHttpRequest();
          xhr.upload.onprogress = (ev) => {
            if (ev.lengthComputable) setProgress(p, `${tr('Uploading', 'Загрузка')} (${i + 1}/${files.length}): ${f.name}`, (ev.loaded / ev.total) * 100);
          };
          xhr.onload = resolve;
          xhr.onerror = resolve;
          xhr.open('POST', `/api/files/upload?path=${encodeURIComponent(dst)}`);
          xhr.send(f);
        });
      }
      ctx().toast(tr(`Uploaded ${files.length} file(s) → ${p.path}`, `Загружено (${files.length}) → ${p.path}`));
    } finally {
      p.busy = false;
      setProgress(p, null, 0);
      if (inp) inp.value = '';
      refreshBoth();
    }
  }

  function transferSelected(srcIdx, dstIdx, mode) {
    const sp = panes[srcIdx];
    const items = sp.rendered.filter((e) => sp.selected.has(e.path)).map((e) => ({ path: e.path, name: e.name, type: e.type }));
    if (!items.length) return;
    transferItems(srcIdx, dstIdx, mode, items, panes[dstIdx].path);
  }

  async function transferItems(srcIdx, dstIdx, mode, items, dstDir) {
    const sp = panes[srcIdx], dp = panes[dstIdx];
    if (!sp || !dp || !items.length || sp.busy || dp.busy) return;
    if (sp.root === 'sd' || dp.root === 'sd') {
      ctx().toast(tr('SD card is read-only', 'SD-карта только для чтения'), 'err');
      return;
    }
    const isCopy = mode === 'copy';
    const valid = items.filter((it) => {
      if (it.type === 'dir' && (dstDir === it.path || dstDir.startsWith(it.path + '/'))) return false;
      if (!isCopy && joinPath(dstDir, it.name) === it.path) return false;
      return true;
    });
    if (!valid.length) {
      ctx().toast(isCopy ? tr('Cannot copy a folder into itself', 'Нельзя скопировать папку саму в себя') : tr('Already in this folder', 'Уже в этой папке'), 'err');
      return;
    }

    const endpoint = isCopy ? '/api/files/copy' : '/api/files/move';
    const verb = isCopy ? tr('Copying', 'Копирование') : tr('Moving', 'Перемещение');
    const errs = [];
    let okCnt = 0;
    sp.busy = true;
    try {
      for (let i = 0; i < valid.length; i++) {
        const it = valid[i];
        setProgress(dp, `${verb} (${i + 1}/${valid.length}): ${it.name}`, (i / valid.length) * 100);
        const r = await ctx().api(endpoint, { method: 'POST', body: JSON.stringify({ from: it.path, to: joinPath(dstDir, it.name) }) });
        if (r && r.ok) okCnt++;
        else errs.push(`${it.name}: ${(r && r.error) === 'target_exists' ? tr('already exists', 'уже существует') : ((r && r.error) || 'error')}`);
      }
      setProgress(dp, `${verb} ${valid.length}/${valid.length}`, 100);
    } finally {
      sp.busy = false;
      setProgress(dp, null, 0);
    }

    if (okCnt > 0) {
      const doneVerb = isCopy ? tr('Copied', 'Скопировано') : tr('Moved', 'Перемещено');
      ctx().toast(`${doneVerb} ${okCnt} → ${dstDir}`);
    }
    if (errs.length) alert(`${tr('Some items failed', 'Ошибки при операции')}:\n${errs.join('\n')}`);
    sp.selected.clear();
    refreshBoth();
  }

  async function renameSelected(p) {
    const sel = p.rendered.filter((e) => p.selected.has(e.path));
    if (sel.length !== 1 || p.root === 'sd') return;
    const it = sel[0];
    const nn = prompt(tr('New name:', 'Новое имя:'), it.name);
    if (!nn || nn === it.name || nn.includes('/')) return;
    const to = joinPath(parentDir(it.path), nn);
    const r = await ctx().api('/api/files/move', { method: 'POST', body: JSON.stringify({ from: it.path, to }) });
    if (!r || !r.ok) {
      alert((r && r.error) === 'target_exists' ? tr('Target already exists.', 'Такое имя уже существует.') : `${tr('Rename failed', 'Ошибка')}: ${(r && r.error) || 'error'}`);
      return;
    }
    p.selected.clear();
    refreshBoth();
  }

  function infoSelected(p) {
    const sel = p.rendered.filter((e) => p.selected.has(e.path));
    if (sel.length === 1) ctx().showInfo({ path: sel[0].path, name: sel[0].name, type: sel[0].type }, { root: p.root });
  }

  function downloadSelected(p) {
    const sel = p.rendered.filter((e) => p.selected.has(e.path));
    if (sel.length === 1 && sel[0].type !== 'dir') {
      const rqs = p.root === 'sd' ? '&root=sd' : '';
      window.location = `/api/files/download?path=${encodeURIComponent(sel[0].path)}${rqs}`;
    }
  }

  async function deleteSelected(p) {
    if (p.root === 'sd') return;
    const items = p.rendered.filter((e) => p.selected.has(e.path));
    if (!items.length) return;
    const summary = items.length === 1 ? `"${items[0].name}"` : `${items.length} ${tr('items', 'объект(ов)')}`;
    const warn = items.some((x) => x.type === 'dir') ? tr(' (including folder contents)', ' (включая содержимое папок)') : '';
    if (!confirm(`${tr('Move to Trash', 'Переместить в корзину')}: ${summary}${warn}?`)) return;
    for (const it of items) {
      await ctx().api('/api/files/delete', { method: 'POST', body: JSON.stringify({ path: it.path, recursive: it.type === 'dir' ? 1 : 0 }) });
      p.selected.delete(it.path);
    }
    refreshBoth();
  }

  function swapPanes() {
    if (panes.length !== 2) return;
    const keys = ['path', 'root', 'view', 'sort', 'dir', 'offset', 'inSearch', 'searchOpen', 'searchQ'];
    keys.forEach((k) => { const t = panes[0][k]; panes[0][k] = panes[1][k]; panes[1][k] = t; });
    panes.forEach((p) => {
      p.el.sIn.value = p.searchQ || '';
      p.el.sRow.classList.toggle('hidden', !p.searchOpen);
      p.el.sBtn.classList.toggle('active-toggle', p.searchOpen);
      p.selected.clear();
    });
    updateSdUi();
    persist();
    refreshBoth();
  }

  function syncSameFolder() {
    const src = panes[activeIdx], dst = panes[1 - activeIdx];
    dst.root = src.root;
    dst.path = src.path;
    dst.offset = 0;
    closeSearch(dst, false);
    updateSdUi();
    loadPane(dst, src.path, 0);
  }

  function initDom(syncFromSingle) {
    rootEl = ctx().$('fm-dual-root');
    if (!rootEl) return;
    rootEl.textContent = '';
    const bar = buildBar();
    const split = mk('div', 'fmd-split');
    const p0Init = syncFromSingle
      ? { ...saved.panes[0], path: ctx().getCurPath() || '/', root: ctx().getRoot() }
      : { ...saved.panes[0], root: 'ssd' };
    panes = [
      makePane(0, p0Init),
      makePane(1, { ...saved.panes[1], root: 'ssd' }),
    ];
    activeIdx = saved.active === 1 ? 1 : 0;
    split.append(panes[0].el.sec, panes[1].el.sec);
    rootEl.append(bar, split);
    inited = true;
    relabel();
    updateSdUi();
    setActive(activeIdx);
  }

  function activate(syncFromSingle) {
    if (!inited) initDom(!!syncFromSingle);
    else {
      if (syncFromSingle) {
        const ap = panes[activeIdx] || panes[0];
        ap.path = ctx().getCurPath() || ap.path;
        ap.root = ctx().getRoot();
      }
      relabel();
      updateSdUi();
      setActive(activeIdx);
    }
    refreshBoth();
  }

  function deactivate(syncBack) {
    if (!inited || !syncBack) return;
    const ap = panes[activeIdx];
    if (ap) {
      ctx().setRoot(ap.root);
      ctx().setCurPath(ap.path);
    }
  }

  function onKey(ev) {
    if (!inited) return;
    const p = panes[activeIdx];
    if (!p) return;
    if (ev.key === 'Tab') { ev.preventDefault(); setActive(1 - activeIdx); }
    else if (ev.key === 'Backspace') { ev.preventDefault(); goUp(p); }
    else if (ev.key === '/') { ev.preventDefault(); if (!p.searchOpen) toggleSearch(p); else p.el.sIn.focus(); }
    else if (ev.key === 'Escape') {
      if (p.searchOpen || p.inSearch) closeSearch(p, true);
      else if (p.selected.size) { p.selected.clear(); syncSelection(p); }
    } else if (ev.key === 'Delete' && p.selected.size && p.root !== 'sd') {
      deleteSelected(p);
    }
  }

  window.__korraFmDual = {
    activate,
    deactivate,
    refreshBoth,
    relabel,
    onSdChange: () => { if (inited) updateSdUi(); },
    onKey,
  };
})();
