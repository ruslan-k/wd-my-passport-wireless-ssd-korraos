(function () {
  const PAGE = 80;
  let ctx = null, built = false, data = null, shown = PAGE, busy = false, didInit = false;

  function el(tag, cls, text) {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text != null) n.textContent = text;
    return n;
  }
  const T = (en, ru) => ctx.tr(en, ru);
  const $ = (id) => ctx.$(id);

  function extUrl(id) {
    if (!id) return '';
    return id.startsWith('ls')
      ? `https://www.imdb.com/list/${id}/`
      : `https://www.imdb.com/user/${id}/watchlist/`;
  }

  function fmtRuntime(sec) {
    if (!sec || sec < 60) return '';
    const m = Math.round(sec / 60);
    const h = Math.floor(m / 60), r = m % 60;
    if (h && r) return T(`${h}h ${r}m`, `${h}ч ${r}м`);
    return h ? T(`${h}h`, `${h}ч`) : T(`${r}m`, `${r}м`);
  }

  function fmtUpdated(ts) {
    if (!ts) return '';
    try { return new Date(ts * 1000).toLocaleString(undefined, { dateStyle: 'short', timeStyle: 'short' }); }
    catch (_) { return ''; }
  }

  function errText(code) {
    if (code === 'invalid_imdb_id') return T('Enter a valid IMDb ID (ur..., ls...) or URL in Settings.', 'Укажите корректный ID IMDb (ur..., ls...) или ссылку в настройках.');
    if (code === 'private_list') return T('This IMDb list is private. Make it public in IMDb settings.', 'Список IMDb закрыт. Сделайте его публичным в настройках IMDb.');
    if (code === 'not_found') return T('IMDb watchlist/list not found.', 'Список IMDb не найден.');
    if (code === 'imdb_not_configured') return T('Set your IMDb ID in Debrid Settings.', 'Укажите ID IMDb в настройках Debrid.');
    if (code === 'server_busy') return T('Server is busy, try again in a moment.', 'Сервер занят, повторите через секунду.');
    if (code && code.startsWith('http_')) return T(`IMDb returned ${code.toUpperCase()}.`, `IMDb вернул ${code.toUpperCase()}.`);
    return `${T('Failed to load from IMDb', 'Ошибка загрузки с IMDb')}: ${code || 'error'}`;
  }

  function build() {
    const root = $('debrid-wl-root');
    if (!root || built) return;
    built = true;

    const card = el('div', 'card');
    const head = el('div', 'dwl-head');
    const title = el('div', 'card-h'); title.id = 'dwl-hdr';
    const hact = el('div', 'dwl-head-act');
    const ext = el('a', 'btn ghost sm hidden'); ext.id = 'dwl-ext';
    ext.target = '_blank'; ext.rel = 'noopener noreferrer';
    const ref = el('button', 'btn primary sm'); ref.id = 'dwl-ref'; ref.type = 'button';
    hact.append(ext, ref);
    head.append(title, hact);

    const meta = el('div', 'dwl-meta muted'); meta.id = 'dwl-meta';
    meta.setAttribute('role', 'status');

    const flts = el('div', 'dwl-filters hidden'); flts.id = 'dwl-filters';

    const lk = el('label', 'field');
    const lks = el('span'); lks.id = 'dwl-lbl-kind';
    const sk = el('select'); sk.id = 'dwl-kind';
    ['all', 'movie', 'series'].forEach((v) => { const o = el('option'); o.value = v; sk.append(o); });
    lk.append(lks, sk);

    const ls = el('label', 'field');
    const lss = el('span'); lss.id = 'dwl-lbl-sort';
    const ss = el('select'); ss.id = 'dwl-sort';
    ['added_desc', 'added_asc', 'rating_desc', 'year_desc', 'year_asc', 'title_asc'].forEach((v) => {
      const o = el('option'); o.value = v; ss.append(o);
    });
    ls.append(lss, ss);

    const lf = el('label', 'field dwl-flt-field');
    const lfs = el('span'); lfs.id = 'dwl-lbl-flt';
    const sf = el('input'); sf.id = 'dwl-flt'; sf.type = 'search';
    sf.autocomplete = 'off'; sf.spellcheck = false;
    lf.append(lfs, sf);

    flts.append(lk, ls, lf);

    const list = el('div', 'dwl-list'); list.id = 'dwl-list';
    const moreWrap = el('div', 'dwl-more hidden'); moreWrap.id = 'dwl-more-wrap';
    const moreBtn = el('button', 'btn ghost sm'); moreBtn.id = 'dwl-more'; moreBtn.type = 'button';
    moreWrap.append(moreBtn);
    card.append(head, meta, flts, list, moreWrap);

    root.replaceChildren(card);

    ref.onclick = () => refresh();
    sk.onchange = () => { shown = PAGE; renderList(); };
    ss.onchange = () => { shown = PAGE; renderList(); };
    sf.oninput = () => { shown = PAGE; renderList(); };
    moreBtn.onclick = () => { shown += PAGE; renderList(); };

    relabel();
  }

  function syncRefBtn() {
    const ref = $('dwl-ref');
    if (!ref) return;
    ref.disabled = busy;
    ref.textContent = busy ? T('Loading…', 'Загрузка…') : T('Refresh', 'Обновить');
  }

  function relabel() {
    if (!built) return;
    const hdr = $('dwl-hdr');
    const lname = data && data.list_name && data.list_name.toUpperCase() !== 'WATCHLIST' ? ` · ${data.list_name}` : '';
    hdr.textContent = T('IMDb Watchlist', 'Список IMDb') + lname;
    $('dwl-ext').textContent = T('Open on IMDb ↗', 'Открыть на IMDb ↗');

    $('dwl-lbl-kind').textContent = T('Type', 'Тип');
    const sk = $('dwl-kind');
    sk.options[0].textContent = T('All', 'Все');
    sk.options[1].textContent = T('Movies', 'Фильмы');
    sk.options[2].textContent = T('Series', 'Сериалы');

    $('dwl-lbl-sort').textContent = T('Sort', 'Сортировка');
    const ss = $('dwl-sort');
    ss.options[0].textContent = T('Date added ↓', 'Добавлено ↓');
    ss.options[1].textContent = T('Date added ↑', 'Добавлено ↑');
    ss.options[2].textContent = T('IMDb rating ↓', 'Рейтинг IMDb ↓');
    ss.options[3].textContent = T('Year ↓', 'Год ↓');
    ss.options[4].textContent = T('Year ↑', 'Год ↑');
    ss.options[5].textContent = T('Title A–Z', 'Название A–Z');

    $('dwl-lbl-flt').textContent = T('Filter', 'Фильтр');
    $('dwl-flt').placeholder = T('Title, original, genre, tt…', 'Название, оригинал, жанр, tt…');
    syncRefBtn();
    renderMeta();
    renderList();
  }

  function renderMeta(customText, cls) {
    const meta = $('dwl-meta');
    if (!meta) return;
    if (customText != null) { meta.className = `dwl-meta ${cls || 'muted'}`; meta.textContent = customText; return; }
    meta.className = 'dwl-meta muted';
    if (!data || !data.imdb_id) {
      meta.textContent = T('Configure IMDb Watchlist in Debrid Settings.', 'Укажите ID IMDb в настройках Debrid.');
      return;
    }
    const items = data.items || [];
    if (!data.cached && !items.length) {
      meta.textContent = busy
        ? T('Loading watchlist from IMDb…', 'Загрузка списка с IMDb…')
        : T('No cached list yet. Click Refresh to fetch from IMDb.', 'Кэш пока пуст. Нажмите «Обновить» для загрузки с IMDb.');
      return;
    }
    let mov = 0, ser = 0;
    for (const it of items) { if (it.kind === 'movie') mov++; else if (it.kind === 'series') ser++; }
    const parts = [T(`${items.length} titles`, `${items.length} тайтлов`)];
    if (mov || ser) parts.push(T(`${mov} movies · ${ser} series`, `${mov} фильмов · ${ser} сериалов`));
    if (data.truncated && data.total > items.length) parts.push(T(`of ${data.total}`, `из ${data.total}`));
    const upd = fmtUpdated(data.updated_at);
    if (upd) parts.push(T(`Updated ${upd}`, `Обновлено ${upd}`));
    parts.push(T('Monthly sync', 'Синк раз в месяц'));
    meta.textContent = parts.join(' · ');
  }

  function syncHeaderControls() {
    const id = (data && data.imdb_id) || '';
    const ext = $('dwl-ext');
    if (ext) {
      if (id) { ext.href = extUrl(id); ext.classList.remove('hidden'); }
      else { ext.classList.add('hidden'); }
    }
    if (ctx && ctx.setBadge && id) ctx.setBadge((data && data.items && data.items.length) || (data && data.count) || 0);
    syncRefBtn();
  }

  function renderList() {
    const list = $('dwl-list'), flts = $('dwl-filters'), moreWrap = $('dwl-more-wrap');
    if (!list) return;
    const all = (data && data.items) || [];
    flts.classList.toggle('hidden', all.length === 0);
    if (!all.length) {
      moreWrap.classList.add('hidden');
      list.replaceChildren(el('div', 'dwl-empty muted',
        busy ? T('Loading watchlist from IMDb…', 'Загрузка списка с IMDb…') : T('List is empty.', 'Список пуст.')));
      return;
    }

    const kind = $('dwl-kind').value;
    const sort = $('dwl-sort').value;
    const q = ($('dwl-flt').value || '').trim().toLowerCase();

    const rows = all.filter((it) => {
      if (kind !== 'all' && it.kind !== kind) return false;
      if (!q) return true;
      return `${it.title || ''} ${it.orig || ''} ${it.genres || ''} ${it.id || ''} ${it.year || ''}`.toLowerCase().includes(q);
    });

    if (sort === 'added_asc') rows.sort((a, b) => (a.added || '').localeCompare(b.added || ''));
    else if (sort === 'rating_desc') rows.sort((a, b) => (b.rating || 0) - (a.rating || 0) || (b.year || 0) - (a.year || 0));
    else if (sort === 'year_desc') rows.sort((a, b) => (b.year || 0) - (a.year || 0) || (a.title || '').localeCompare(b.title || ''));
    else if (sort === 'year_asc') rows.sort((a, b) => ((a.year || 9999) - (b.year || 9999)) || (a.title || '').localeCompare(b.title || ''));
    else if (sort === 'title_asc') rows.sort((a, b) => (a.title || '').localeCompare(b.title || '', undefined, { sensitivity: 'base' }));

    if (!rows.length) {
      moreWrap.classList.add('hidden');
      list.replaceChildren(el('div', 'dwl-empty muted', T('No matches.', 'Ничего не найдено.')));
      return;
    }

    const slice = rows.slice(0, shown);
    const frag = document.createDocumentFragment();
    for (const it of slice) {
      const row = el('div', 'dwl-row');
      const main = el('div', 'dwl-main');
      const tl = el('div', 'dwl-title-line');
      tl.append(el('span', 'dwl-title', it.title || it.id));
      if (it.year) tl.append(el('span', 'dwl-year', `(${it.year})`));
      if (it.kind === 'movie' || it.kind === 'series') {
        tl.append(el('span', `dwl-pill ${it.kind}`, it.kind === 'movie' ? T('Movie', 'Фильм') : T('Series', 'Сериал')));
      }
      if (it.id) {
        const a = el('a', 'dwl-rate', it.rating > 0 ? `★ ${Number(it.rating).toFixed(1)}` : 'IMDb ↗');
        a.href = `https://www.imdb.com/title/${it.id}/`;
        a.target = '_blank'; a.rel = 'noopener noreferrer';
        tl.append(a);
      }
      main.append(tl);

      const parts = [];
      if (it.orig) parts.push(it.orig);
      if (it.genres) parts.push(it.genres);
      const rt = fmtRuntime(it.runtime);
      if (rt) parts.push(rt);
      if (it.added) parts.push(it.added);
      if (parts.length) main.append(el('div', 'dwl-sub', parts.join(' · ')));

      const acts = el('div', 'dwl-actions');
      const cat = it.kind === 'movie' ? '2000' : it.kind === 'series' ? '5000' : '';
      if (it.orig) {
        const bo = el('button', 'btn ghost sm', T('Orig', 'Ориг.'));
        bo.type = 'button';
        bo.title = it.orig;
        bo.onclick = () => ctx.searchTitle(it.kind === 'movie' && it.year ? `${it.orig} ${it.year}` : it.orig, cat);
        acts.append(bo);
      }
      const bs = el('button', 'btn primary sm', T('Search', 'Искать'));
      bs.type = 'button';
      bs.onclick = () => ctx.searchTitle(it.kind === 'movie' && it.year ? `${it.title} ${it.year}` : it.title, cat);
      acts.append(bs);

      row.append(main, acts);
      frag.append(row);
    }
    list.replaceChildren(frag);

    const rem = rows.length - slice.length;
    moreWrap.classList.toggle('hidden', rem <= 0);
    if (rem > 0) $('dwl-more').textContent = T(`Show more (${rem} left)`, `Показать ещё (осталось ${rem})`);
  }

  function applyResult(r) {
    data = r;
    shown = PAGE;
    didInit = true;
    relabel();
    syncHeaderControls();
  }

  function onData(r) {
    if (!r || !r.ok) return;
    if (!built) { data = r; return; }
    applyResult(r);
  }

  function reset() {
    data = null;
    didInit = false;
    shown = PAGE;
    if (built) { relabel(); syncHeaderControls(); }
  }

  async function refresh() {
    if (!ctx) ctx = window.__korraDebridWlCtx;
    build();
    if (busy) return;
    busy = true;
    syncRefBtn();
    renderMeta(T('Loading watchlist from IMDb…', 'Загрузка списка с IMDb…'), 'muted');
    try {
      const r = await ctx.runRefresh();
      if (r && r.ok) applyResult(r);
      else renderMeta(errText(r && r.error), 'err-txt');
    } catch (_) {
      renderMeta(T('Network error.', 'Ошибка сети.'), 'err-txt');
    } finally {
      busy = false;
      syncRefBtn();
      renderList();
    }
  }

  async function activate() {
    ctx = window.__korraDebridWlCtx;
    build();
    const pending = ctx.getSyncPromise && ctx.getSyncPromise();
    if (pending) {
      busy = true;
      syncRefBtn();
      renderMeta(T('Loading watchlist from IMDb…', 'Загрузка списка с IMDb…'), 'muted');
      try {
        const r = await pending;
        if (r && r.ok) applyResult(r);
        else renderMeta(errText(r && r.error), 'err-txt');
      } catch (_) {
        renderMeta(T('Network error.', 'Ошибка сети.'), 'err-txt');
      } finally {
        busy = false;
        syncRefBtn();
        renderList();
      }
      return;
    }
    if (didInit) return;
    didInit = true;
    renderMeta(T('Loading…', 'Загрузка…'), 'muted');
    try {
      const r = await ctx.api('/api/debrid/watchlist');
      if (r && r.ok) {
        applyResult(r);
        if (r.imdb_id && (!r.cached || r.stale)) refresh();
      } else {
        didInit = false;
        renderMeta(errText(r && r.error), 'err-txt');
      }
    } catch (_) {
      didInit = false;
      renderMeta(T('Network error.', 'Ошибка сети.'), 'err-txt');
    }
  }

  window.__korraDebridWl = { activate, refresh, relabel, reset, onData };
})();
