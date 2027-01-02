(() => {
  'use strict';

  const KEY = 'korra_debrid_recent_dirs';
  const MAX = 10;
  const ctx = () => window.__korraDebridDestCtx;
  const $ = (id) => ctx().$(id);
  const tr = (en, ru) => ctx().tr(en, ru);

  function normDir(raw) {
    const p = String(raw || '').trim().replace(/\/+$/, '');
    return (p === '/mnt/data' || p.startsWith('/mnt/data/')) ? p : '';
  }

  function loadRecent() {
    try {
      const parsed = JSON.parse(localStorage.getItem(KEY) || '[]');
      if (!Array.isArray(parsed)) return [];
      const map = new Map();
      for (const it of parsed) {
        if (!it || typeof it !== 'object') continue;
        const path = normDir(it.path);
        const ts = Number(it.ts) || 0;
        if (!path) continue;
        if (!map.has(path) || ts > map.get(path)) map.set(path, ts);
      }
      return Array.from(map, ([path, ts]) => ({ path, ts }))
        .sort((a, b) => b.ts - a.ts)
        .slice(0, MAX);
    } catch (_) {
      return [];
    }
  }

  function saveRecent(list) {
    try { localStorage.setItem(KEY, JSON.stringify(list.slice(0, MAX))); } catch (_) {}
  }

  function seed(tasks) {
    if (loadRecent().length > 0) return;
    const seen = new Set();
    const seeded = [];
    const now = Date.now();
    const sorted = (tasks || []).slice().sort((a, b) => (b.id || 0) - (a.id || 0));
    for (const t of sorted) {
      const p = normDir(t && t.dest_dir);
      if (!p || seen.has(p)) continue;
      seen.add(p);
      seeded.push({ path: p, ts: now - seeded.length });
      if (seeded.length >= MAX) break;
    }
    const def = normDir(ctx().getDefaultDir());
    if (seeded.length > 0 && def && !seen.has(def) && seeded.length < MAX) {
      seeded.push({ path: def, ts: now - seeded.length });
    }
    if (seeded.length) saveRecent(seeded);
  }

  function shortDir(p) {
    return p === '/mnt/data' ? '/' : (p.startsWith('/mnt/data/') ? p.slice('/mnt/data/'.length) : p);
  }

  function syncHighlight() {
    const cur = normDir($('debrid-dest-inp').value);
    const wrap = $('debrid-dest-recent');
    if (!wrap) return;
    wrap.querySelectorAll('.debrid-recent-chip').forEach((btn) => {
      btn.classList.toggle('active', !!cur && btn.dataset.path === cur);
    });
  }

  function renderRecent() {
    const wrap = $('debrid-dest-recent-wrap');
    const listEl = $('debrid-dest-recent');
    const lblEl = $('debrid-dest-recent-lbl');
    if (!wrap || !listEl) return;
    let items = loadRecent();
    const def = normDir(ctx().getDefaultDir());
    if (!items.length && def) items = [{ path: def, ts: 0 }];
    if (lblEl) lblEl.textContent = tr('Recent folders', 'Недавние папки');
    listEl.textContent = '';
    wrap.classList.toggle('hidden', items.length === 0);
    items.forEach((it) => {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'debrid-recent-chip';
      btn.dataset.path = it.path;
      btn.title = it.path;
      btn.textContent = '📁 ' + shortDir(it.path);
      btn.onclick = () => {
        $('debrid-dest-inp').value = it.path;
        $('debrid-dest-err').textContent = '';
        syncHighlight();
        $('debrid-dest-ok').focus();
      };
      btn.ondblclick = () => {
        $('debrid-dest-inp').value = it.path;
        $('debrid-dest-form').requestSubmit();
      };
      listEl.appendChild(btn);
    });
    syncHighlight();
  }

  let mode = '';
  let taskId = 0;
  let pending = null;
  let busy = false;

  function focusEnd() {
    setTimeout(() => {
      const inp = $('debrid-dest-inp');
      if (!inp) return;
      inp.focus();
      inp.setSelectionRange(inp.value.length, inp.value.length);
    }, 20);
  }

  function close() {
    $('debrid-dest-modal').classList.add('hidden');
    mode = '';
    taskId = 0;
    pending = null;
    busy = false;
    $('debrid-dest-ok').disabled = false;
  }

  function openMove(t) {
    mode = 'move';
    taskId = t.id;
    pending = null;
    busy = false;
    $('debrid-dest-mtitle').textContent = tr('Move to Directory', 'Переместить в директорию');
    $('debrid-dest-task').textContent = t.name || `#${t.id}`;
    $('debrid-dest-hint').textContent = t.state === 'completed'
      ? tr('Downloaded file/folder on SSD will be moved to the new directory.', 'Скачанный файл/папка на SSD будет перенесён в новую директорию.')
      : tr('File will be saved to this directory upon completion (created automatically if missing).', 'Файл сохранится в эту директорию по завершении (создастся автоматически, если её нет).');
    $('debrid-dest-inp').value = (t.dest_dir || ctx().getDefaultDir() || '/mnt/data/Downloads/Debrid').replace(/\/+$/, '');
    $('debrid-dest-err').textContent = '';
    $('debrid-dest-ok').disabled = false;
    $('debrid-dest-ok').textContent = tr('Move', 'Переместить');
    $('debrid-dest-cancel').textContent = tr('Cancel', 'Отмена');
    renderRecent();
    $('debrid-dest-modal').classList.remove('hidden');
    focusEnd();
  }

  function openAdd(result) {
    if (!ctx().getProv()) {
      ctx().searchMsg(tr('Add a service in Settings first.', 'Сначала добавьте сервис в настройках.'), 'err-txt');
      return;
    }
    mode = 'add';
    taskId = 0;
    pending = result;
    busy = false;
    const recent = loadRecent();
    const initDest = (recent[0] && recent[0].path) || normDir(ctx().getAddDest()) || normDir(ctx().getDefaultDir()) || '/mnt/data/Downloads/Debrid';
    $('debrid-dest-mtitle').textContent = tr('Download via Debrid', 'Скачать через Debrid');
    $('debrid-dest-task').textContent = result.title || result.link;
    $('debrid-dest-hint').textContent = (result.meta ? result.meta + ' · ' : '') + tr('Choose destination folder (Tab to autocomplete; missing folders are created automatically).', 'Выберите папку назначения (Tab для автодополнения; отсутствующие папки создадутся автоматически).');
    $('debrid-dest-inp').value = initDest;
    $('debrid-dest-err').textContent = '';
    $('debrid-dest-ok').disabled = false;
    $('debrid-dest-ok').textContent = tr('Download', 'Скачать');
    $('debrid-dest-cancel').textContent = tr('Cancel', 'Отмена');
    renderRecent();
    $('debrid-dest-modal').classList.remove('hidden');
    focusEnd();
  }

  $('debrid-dest-mclose').onclick = close;
  $('debrid-dest-cancel').onclick = close;
  $('debrid-dest-modal').addEventListener('click', (ev) => {
    if (ev.target === $('debrid-dest-modal')) close();
  });
  $('debrid-dest-inp').addEventListener('input', syncHighlight);
  $('debrid-dest-inp').addEventListener('keydown', (ev) => {
    const acm = $('debrid-dest-inp').parentElement?.querySelector('.path-ac-menu');
    if (ev.key === 'Escape' && !ev.defaultPrevented && (!acm || acm.classList.contains('hidden'))) close();
  });
  $('debrid-dest-form').onsubmit = async (ev) => {
    ev.preventDefault();
    if (!mode || busy) return;
    const newDest = normDir($('debrid-dest-inp').value);
    const errEl = $('debrid-dest-err');
    if (!newDest) {
      errEl.textContent = tr('Path must be inside /mnt/data', 'Путь должен находиться внутри /mnt/data');
      return;
    }
    errEl.textContent = '';
    if (mode === 'move') {
      const r = await ctx().api('/api/debrid/dest', {
        method: 'POST',
        body: JSON.stringify({ id: taskId, dest_dir: newDest })
      });
      if (r && r.ok) {
        ctx().recordDir(newDest);
        close();
        ctx().refreshTasks();
      } else {
        const code = (r && r.error) || 'move_failed';
        errEl.textContent = code === 'target_exists'
          ? tr('A file with the same name already exists in the target directory.', 'Файл с таким именем уже существует в целевой папке.')
          : `${tr('Error', 'Ошибка')}: ${ctx().debridError(code)}`;
      }
      return;
    }
    busy = true;
    const okBtn = $('debrid-dest-ok');
    okBtn.disabled = true;
    okBtn.textContent = tr('Submitting...', 'Отправка...');
    try {
      const ok = await ctx().submitAdd(false, pending, newDest, errEl);
      if (ok) close();
    } finally {
      busy = false;
      if (mode === 'add') {
        okBtn.disabled = false;
        okBtn.textContent = tr('Download', 'Скачать');
      }
    }
  };

  seed(ctx().getTasks());
  window.__korraDebridDest = { openMove, openAdd, close, seed, _test: { normDir, loadRecent, saveRecent, shortDir } };
})();
