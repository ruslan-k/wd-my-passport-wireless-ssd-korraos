(function () {
  const PAGE = 80;
  const CHIPS_KEY = 'korra_debrid_rec_chips';
  const PRESETS = {
    balanced:   { niche_level: 50, budget_pref: 'any',      min_rating: 6.5, min_metascore: 0 },
    niche:      { niche_level: 82, budget_pref: 'low',      min_rating: 6.6, min_metascore: 60 },
    acclaimed:  { niche_level: 45, budget_pref: 'any',      min_rating: 7.4, min_metascore: 72 },
    mainstream: { niche_level: 15, budget_pref: 'any',      min_rating: 6.8, min_metascore: 0 },
  };
  const PROVIDERS = [
    ['opencode-go',  'OpenCode Go (zen/go/v1)'],
    ['opencode-zen', 'OpenCode Zen (zen/v1)'],
    ['openai',       'OpenAI'],
    ['anthropic',    'Anthropic (Claude)'],
    ['gemini',       'Google Gemini'],
    ['openrouter',   'OpenRouter'],
    ['deepseek',     'DeepSeek'],
    ['groq',         'Groq'],
    ['mistral',      'Mistral'],
    ['xai',          'xAI (Grok)'],
    ['custom',       'Custom (OpenAI-compatible / Ollama)'],
  ];

  let ctx = null;
  let built = false, cfgBuilt = false;
  let data = null, cfgSum = null;
  let shown = PAGE, busy = false, didInit = false;
  let chipState = {}; // lowercase name -> 1 (include) | -1 (exclude)

  try {
    const raw = localStorage.getItem(CHIPS_KEY);
    if (raw) { const p = JSON.parse(raw); if (p && typeof p === 'object') chipState = p; }
  } catch (_) {}

  function saveChips() {
    try { localStorage.setItem(CHIPS_KEY, JSON.stringify(chipState)); } catch (_) {}
  }

  function el(tag, cls, text) {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text != null) n.textContent = text;
    return n;
  }
  const T = (en, ru) => (ctx ? ctx.tr(en, ru) : en);
  const $ = (id) => (ctx ? ctx.$(id) : document.getElementById(id));

  function splitCsv(s) {
    return (s || '').split(',').map((x) => x.trim()).filter(Boolean);
  }
  function hasCsv(csv, name) {
    const nl = (name || '').trim().toLowerCase();
    return splitCsv(csv).some((x) => x.toLowerCase() === nl);
  }
  function toggleCsv(csv, name, add) {
    const nl = (name || '').trim().toLowerCase();
    const arr = splitCsv(csv).filter((x) => x.toLowerCase() !== nl);
    if (add && name.trim()) arr.push(name.trim());
    return arr.join(', ');
  }

  function fmtRuntime(sec) {
    if (!sec || sec < 60) return '';
    const m = Math.round(sec / 60);
    const h = Math.floor(m / 60), r = m % 60;
    if (h && r) return T(`${h}h ${r}m`, `${h}ч ${r}м`);
    return h ? T(`${h}h`, `${h}ч`) : T(`${r}m`, `${r}м`);
  }
  function fmtBudget(b) {
    if (!b || b <= 0) return '';
    if (b >= 1e9) return `$${(b / 1e9).toFixed(1)}B`;
    if (b >= 1e6) return `$${Math.round(b / 1e6)}M`;
    if (b >= 1e3) return `$${Math.round(b / 1e3)}K`;
    return `$${b}`;
  }
  function fmtVotes(v) {
    if (!v || v <= 0) return '';
    if (v >= 1e6) return `${(v / 1e6).toFixed(1)}M`;
    if (v >= 1e3) return `${Math.round(v / 1e3)}k`;
    return String(v);
  }
  function fmtUpdated(ts) {
    if (!ts) return '';
    try { return new Date(ts * 1000).toLocaleString(undefined, { dateStyle: 'short', timeStyle: 'short' }); }
    catch (_) { return ''; }
  }
  function srcLabel(code) {
    if (code === 'imdb_similar') return T('Similar', 'Похожее');
    if (code === 'imdb_discovery') return T('Discovery', 'Поиск IMDb');
    if (code === 'ai') return 'AI';
    return code || '';
  }
  function warnText(code) {
    if (code === 'imdb_ratings_unavailable') return T('IMDb ratings are unavailable or private for this user ID.', 'Оценки IMDb недоступны или скрыты для этого ID.');
    if (code === 'ai_propose_failed') return T('AI recommendations failed — showing IMDb results only.', 'Ошибка запроса к ИИ — показаны только результаты IMDb.');
    if (code === 'ai_rerank_failed') return T('AI re-ranking failed — using IMDb scoring.', 'Ошибка ИИ-переранжирования — используется скоринг IMDb.');
    if (code === 'ai_bad_json') return T('AI returned invalid JSON — showing IMDb results only.', 'ИИ вернул некорректный JSON — показаны только результаты IMDb.');
    if (code && code.startsWith('ai_http_')) return T(`AI returned HTTP ${code.slice(8)}.`, `ИИ вернул HTTP ${code.slice(8)}.`);
    if (code && code.startsWith('imdb_')) return T(`IMDb error: ${code}`, `Ошибка IMDb: ${code}`);
    return code || '';
  }
  function errText(code) {
    if (code === 'not_configured') return T('Enable IMDb recommendations (with ur… ID) or AI in Debrid Settings.', 'Включите рекомендации IMDb (с ID ur…) или ИИ в настройках Debrid.');
    if (code === 'refresh_in_progress') return T('Recommendations refresh is already running.', 'Обновление рекомендаций уже выполняется.');
    if (code === 'server_busy') return T('Server is busy, try again in a moment.', 'Сервер занят, повторите через секунду.');
    if (code === 'invalid_ai_base_url') return T('Custom URL must be https://… or a LAN IP http://192.168.x.x / 10.x.x.x.', 'Свой URL должен быть https://… или локальным http://192.168.x.x / 10.x.x.x.');
    if (code === 'ai_not_configured') return T('Select an AI model and API key first.', 'Сначала укажите модель ИИ и API-ключ.');
    return `${T('Error', 'Ошибка')}: ${code || 'error'}`;
  }

  /* ---- Settings UI inside #debrid-recs-cfg-root ---- */

  function setCfgMsg(txt, cls) {
    const m = $('drc-cfg-msg');
    if (!m) return;
    m.className = cls || 'muted';
    m.textContent = txt || '';
  }

  function hasImdbUr() {
    const inp = $('debrid-imdb-id');
    const v = inp ? inp.value.trim().toLowerCase() : ((cfgSum && cfgSum.imdb_id) || '');
    return /^ur\d{4,16}$/.test(v) || /\/user\/ur\d{4,16}\b/.test(v);
  }

  function nicheText(v) {
    const n = Number(v) || 0;
    if (n >= 75) return `${n} · ${T('Cult / Niche', 'Культовое / нишевое')}`;
    if (n >= 58) return `${n} · ${T('Indie-leaning', 'Ближе к инди')}`;
    if (n <= 25) return `${n} · ${T('Mainstream', 'Мейнстрим')}`;
    if (n <= 42) return `${n} · ${T('Popular-leaning', 'Ближе к популярному')}`;
    return `${n} · ${T('Balanced', 'Баланс')}`;
  }

  function renderProfileChips() {
    const wrap = $('drc-prof-wrap'), box = $('drc-prof-chips');
    if (!wrap || !box) return;
    const p = (cfgSum && cfgSum.profile) || (data && data.profile) || {};
    const li = Array.isArray(p.liked_interests) ? p.liked_interests : [];
    const di = Array.isArray(p.disliked_interests) ? p.disliked_interests : [];
    const ld = Array.isArray(p.liked_directors) ? p.liked_directors : [];
    const items = [];
    li.slice(0, 12).forEach((x) => items.push({ kind: 'int', tone: 'like', name: x.name, lift: x.lift, count: x.count }));
    ld.slice(0, 8).forEach((x) => items.push({ kind: 'dir', tone: 'like', name: x.name, lift: x.lift, count: x.count }));
    di.slice(0, 6).forEach((x) => items.push({ kind: 'int', tone: 'dislike', name: x.name, lift: x.lift, count: x.count }));
    wrap.classList.toggle('hidden', items.length === 0);
    if (!items.length) return;

    const pinI = $('drc-pin-int'), blkI = $('drc-blk-int'), pinD = $('drc-pin-dir'), blkD = $('drc-blk-dir');
    const frag = document.createDocumentFragment();
    for (const it of items) {
      const pEl = it.kind === 'dir' ? pinD : pinI;
      const bEl = it.kind === 'dir' ? blkD : blkI;
      const isPin = pEl && hasCsv(pEl.value, it.name);
      const isBlk = bEl && hasCsv(bEl.value, it.name);
      const sign = it.lift >= 0 ? '+' : '';
      const prefix = it.kind === 'dir' ? '🎬 ' : '';
      const btn = el('button', `drc-pchip ${it.tone}${isPin ? ' pin' : isBlk ? ' blk' : ''}`,
        `${prefix}${it.name} ${sign}${Number(it.lift || 0).toFixed(1)} (${it.count || 0})`);
      btn.type = 'button';
      btn.title = T('Click: Boost → Block → Auto', 'Клик: Буст → Блок → Авто');
      btn.onclick = () => {
        if (!pEl || !bEl) return;
        if (!isPin && !isBlk) { pEl.value = toggleCsv(pEl.value, it.name, true); }
        else if (isPin) { pEl.value = toggleCsv(pEl.value, it.name, false); bEl.value = toggleCsv(bEl.value, it.name, true); }
        else { bEl.value = toggleCsv(bEl.value, it.name, false); }
        renderProfileChips();
      };
      frag.append(btn);
    }
    box.replaceChildren(frag);
  }

  function syncSettingsState(sum) {
    if (sum) cfgSum = sum;
    if (!cfgBuilt) return;
    const s = cfgSum || {};
    const imdbChk = $('drc-imdb-recs'), imdbHint = $('drc-imdb-hint');
    if (imdbChk) {
      imdbChk.checked = !!s.imdb_recs;
      const can = !!s.imdb_can_recs || hasImdbUr();
      imdbChk.disabled = !can && !s.imdb_recs;
      if (imdbHint) imdbHint.textContent = can
        ? T('Builds recommendations from your IMDb ratings (Similar + niche Discovery + taste profile) and excludes already-rated titles.',
            'Строит рекомендации по оценкам IMDb (Похожее + нишевый поиск + профиль вкуса) и исключает уже оценённое.')
        : T('Enter a public IMDb user ID (ur…) above first.', 'Сначала укажите публичный ID пользователя IMDb (ur…) выше.');
    }

    const active = document.activeElement;
    const setVal = (id, v) => { const n = $(id); if (n && active !== n && v !== undefined) n.value = v; };
    setVal('drc-preset', s.preset || 'balanced');
    setVal('drc-niche', s.niche_level != null ? String(s.niche_level) : '50');
    const nv = $('drc-niche-val'), nr = $('drc-niche');
    if (nv && nr) nv.textContent = nicheText(nr.value);
    setVal('drc-budget', s.budget_pref || 'any');
    setVal('drc-minr', s.min_rating != null ? String(Number(s.min_rating).toFixed(1)) : '6.5');
    setVal('drc-minmc', s.min_metascore != null ? String(s.min_metascore) : '0');
    setVal('drc-pin-int', s.pin_interests || '');
    setVal('drc-blk-int', s.block_interests || '');
    setVal('drc-pin-dir', s.pin_directors || '');
    setVal('drc-blk-dir', s.block_directors || '');
    setVal('drc-notes', s.taste_notes || '');

    const aiChk = $('drc-ai-en'), aiRr = $('drc-ai-rr'), aiProv = $('drc-ai-prov');
    if (aiChk) aiChk.checked = !!s.ai_enabled;
    if (aiRr) aiRr.checked = s.ai_rerank !== false;
    setVal('drc-ai-prov', s.ai_provider || 'opencode-go');
    setVal('drc-ai-url', s.ai_base_url || '');
    setVal('drc-ai-model', s.ai_model || '');
    const keyInp = $('drc-ai-key'), keyClr = $('drc-ai-key-clr');
    if (keyInp) keyInp.placeholder = s.ai_has_key
      ? T('Saved (leave blank to keep)', 'Сохранено (оставьте пустым чтобы не менять)')
      : T('API Key (optional for OpenCode Zen free / LAN Ollama)', 'API-ключ (не нужен для LAN Ollama / бесплатного Zen)');
    if (keyClr) keyClr.classList.toggle('hidden', !s.ai_has_key);
    const urlRow = $('drc-ai-url-row');
    if (urlRow && aiProv) urlRow.classList.toggle('hidden', aiProv.value !== 'custom');

    const pill = $('drc-ai-pill');
    if (pill) {
      if (s.ai_enabled && s.ai_ready) { pill.className = 'drc-pill wl'; pill.textContent = `${s.ai_provider} · ${s.ai_model}`; }
      else if (s.ai_has_key) { pill.className = 'drc-pill'; pill.textContent = T('Key saved', 'Ключ сохранён'); }
      else { pill.className = 'drc-pill'; pill.textContent = T('Off', 'Выкл.'); }
    }
    renderProfileChips();
  }

  function relabelSettings() {
    if (!cfgBuilt) return;
    $('drc-cfg-title').textContent = T('Recommendations (IMDb + AI Consensus)', 'Рекомендации (IMDb + ИИ-консенсус)');
    $('drc-lbl-imdb-chk').textContent = T('Enable IMDb recommendations (ratings + subgenre discovery)', 'Включить рекомендации IMDb (оценки + поиск по поджанрам)');
    $('drc-lbl-preset').textContent = T('Preset', 'Пресет');
    const pr = $('drc-preset');
    pr.options[0].textContent = T('Balanced (Auto)', 'Баланс (Авто)');
    pr.options[1].textContent = T('Cult & Niche / Indie', 'Культовое / нишевое / инди');
    pr.options[2].textContent = T('Critically Acclaimed', 'Высокий рейтинг / артхаус');
    pr.options[3].textContent = T('Mainstream & Popular', 'Мейнстрим и популярное');
    pr.options[4].textContent = T('Custom', 'Своя настройка');
    $('drc-lbl-niche').textContent = T('Niche / Popularity', 'Нишевость / популярность');
    $('drc-lbl-budget').textContent = T('Budget preference', 'Бюджет');
    const bu = $('drc-budget');
    bu.options[0].textContent = T('Any budget', 'Любой бюджет');
    bu.options[1].textContent = T('Low budget (≤ $15M)', 'Низкий бюджет (≤ $15M)');
    bu.options[2].textContent = T('Ultra-low (≤ $5M)', 'Ультра-низкий (≤ $5M)');
    $('drc-lbl-minr').textContent = T('Min IMDb rating', 'Мин. рейтинг IMDb');
    $('drc-lbl-minmc').textContent = T('Min Metascore', 'Мин. Metascore');
    $('drc-lbl-prof').textContent = T('Auto taste profile (click: Boost → Block → Auto)', 'Авто-профиль вкуса (клик: Буст → Блок → Авто)');
    $('drc-lbl-pini').textContent = T('Pinned genres / interests (boost)', 'Закреплённые жанры / поджанры (буст)');
    $('drc-lbl-blki').textContent = T('Blocked genres / interests (hide)', 'Заблокированные жанры / поджанры (скрыть)');
    $('drc-lbl-pind').textContent = T('Favorite directors (boost)', 'Любимые режиссёры (буст)');
    $('drc-lbl-blkd').textContent = T('Blocked directors (hide)', 'Скрытые режиссёры');
    $('drc-lbl-notes').textContent = T('Taste notes (sent verbatim to AI)', 'Заметки о вкусе (передаются ИИ дословно)');
    $('drc-notes').placeholder = T('Example: atmospheric low-budget sci-fi and horror with strong ratings, cult surreal cinema...', 'Например: атмосферный низкобюджетный sci-fi и хоррор с хорошими оценками, культовое и сюрреалистичное кино...');
    $('drc-ai-hdr').textContent = T('AI Consensus & Re-Ranking', 'ИИ-консенсус и переранжирование');
    $('drc-lbl-ai-en').textContent = T('Enable AI recommendations (adds 3rd consensus source)', 'Включить рекомендации от ИИ (3-й голос в консенсусе)');
    $('drc-lbl-ai-rr').textContent = T('AI re-rank top IMDb candidates', 'ИИ-переранжирование топ кандидатов IMDb');
    $('drc-lbl-ai-prov').textContent = T('AI Provider', 'Провайдер ИИ');
    $('drc-lbl-ai-url').textContent = T('Custom OpenAI-compatible Base URL', 'Свой OpenAI-совместимый Base URL');
    $('drc-lbl-ai-key').textContent = T('API Key', 'API-ключ');
    $('drc-lbl-ai-mod').textContent = T('Model', 'Модель');
    $('drc-ai-fetch').textContent = T('Fetch Models', 'Список моделей');
    $('drc-ai-test').textContent = T('Test AI', 'Проверить ИИ');
    $('drc-ai-key-clr').textContent = T('Clear Key', 'Сбросить ключ');
    $('drc-save').textContent = T('Save Recommendations', 'Сохранить рекомендации');
    syncSettingsState();
  }

  function collectCfgPayload(extra) {
    const keyInp = $('drc-ai-key');
    const p = Object.assign({
      imdb_recs: $('drc-imdb-recs').checked ? 1 : 0,
      preset: $('drc-preset').value,
      niche_level: Number($('drc-niche').value) || 0,
      budget_pref: $('drc-budget').value,
      min_rating: Number($('drc-minr').value) || 6.5,
      min_metascore: Number($('drc-minmc').value) || 0,
      pin_interests: $('drc-pin-int').value.trim(),
      block_interests: $('drc-blk-int').value.trim(),
      pin_directors: $('drc-pin-dir').value.trim(),
      block_directors: $('drc-blk-dir').value.trim(),
      taste_notes: $('drc-notes').value.trim(),
      ai_enabled: $('drc-ai-en').checked ? 1 : 0,
      ai_rerank: $('drc-ai-rr').checked ? 1 : 0,
      ai_provider: $('drc-ai-prov').value,
      ai_base_url: $('drc-ai-url').value.trim(),
      ai_model: $('drc-ai-model').value.trim(),
    }, extra || {});
    if (keyInp && keyInp.value.trim()) p.ai_api_key = keyInp.value.trim();
    return p;
  }

  async function saveRecsCfg(extra, syncIfOn) {
    const payload = collectCfgPayload(extra);
    const r = await ctx.api('/api/debrid/recs/config', { method: 'POST', body: JSON.stringify(payload) });
    if (r && r.ok) {
      const k = $('drc-ai-key');
      if (k && (payload.ai_api_key || payload.clear_ai_key)) k.value = '';
      syncSettingsState(r);
      if (ctx.onCfg) ctx.onCfg(r, !!syncIfOn);
    }
    return r;
  }

  function makeField(lblId, inputEl, flex) {
    const l = el('label', 'field');
    if (flex) { l.style.flex = flex; l.style.minWidth = '160px'; }
    const s = el('span'); s.id = lblId;
    l.append(s, inputEl);
    return l;
  }

  function mountSettings(sum) {
    ctx = window.__korraDebridRecsCtx;
    const root = $('debrid-recs-cfg-root');
    if (!root) return;
    if (!cfgBuilt) {
      cfgBuilt = true;
      const box = el('div', 'drc-cfg');
      const head = el('div', 'drc-cfg-head');
      const title = el('span', 'drc-cfg-title'); title.id = 'drc-cfg-title';
      head.append(title);

      const imdbRow = el('label', 'row');
      const imdbChk = el('input'); imdbChk.id = 'drc-imdb-recs'; imdbChk.type = 'checkbox';
      const imdbLbl = el('span'); imdbLbl.id = 'drc-lbl-imdb-chk';
      imdbRow.append(imdbChk, imdbLbl);
      const imdbHint = el('p', 'drc-cfg-hint'); imdbHint.id = 'drc-imdb-hint';

      // Preset + Niche slider
      const r1 = el('div', 'debrid-form-row');
      const preset = el('select'); preset.id = 'drc-preset';
      ['balanced', 'niche', 'acclaimed', 'mainstream', 'custom'].forEach((v) => { const o = el('option'); o.value = v; preset.append(o); });
      const nicheWrap = el('div', 'drc-slider-row');
      const niche = el('input'); niche.id = 'drc-niche'; niche.type = 'range'; niche.min = '0'; niche.max = '100'; niche.step = '1';
      const nicheVal = el('span', 'muted'); nicheVal.id = 'drc-niche-val'; nicheVal.style.minWidth = '145px'; nicheVal.style.fontSize = '12px';
      nicheWrap.append(niche, nicheVal);
      r1.append(makeField('drc-lbl-preset', preset, '1'), makeField('drc-lbl-niche', nicheWrap, '2'));

      // Budget + Min Rating + Min Metascore
      const r2 = el('div', 'debrid-form-row');
      const bud = el('select'); bud.id = 'drc-budget';
      ['any', 'low', 'ultralow'].forEach((v) => { const o = el('option'); o.value = v; bud.append(o); });
      const minr = el('input'); minr.id = 'drc-minr'; minr.type = 'number'; minr.min = '5.0'; minr.max = '8.5'; minr.step = '0.1';
      const minmc = el('select'); minmc.id = 'drc-minmc';
      [['0', 'Off'], ['55', '55+'], ['60', '60+'], ['65', '65+'], ['70', '70+'], ['75', '75+']].forEach(([v, tx]) => {
        const o = el('option'); o.value = v; o.textContent = tx; minmc.append(o);
      });
      r2.append(makeField('drc-lbl-budget', bud, '1'), makeField('drc-lbl-minr', minr, '1'), makeField('drc-lbl-minmc', minmc, '1'));

      // Auto taste profile chips
      const profWrap = el('div', 'hidden'); profWrap.id = 'drc-prof-wrap';
      const profLbl = el('div', 'drc-cfg-hint'); profLbl.id = 'drc-lbl-prof'; profLbl.style.marginBottom = '4px';
      const profChips = el('div', 'drc-prof-chips'); profChips.id = 'drc-prof-chips';
      profWrap.append(profLbl, profChips);

      // Pinned / Blocked interests & directors
      const r3 = el('div', 'debrid-form-row');
      const pini = el('input'); pini.id = 'drc-pin-int'; pini.type = 'text'; pini.placeholder = 'Folk Horror, Dark Sci-Fi, surrealism';
      const blki = el('input'); blki.id = 'drc-blk-int'; blki.type = 'text'; blki.placeholder = 'Reality TV, Soap Opera';
      r3.append(makeField('drc-lbl-pini', pini, '1'), makeField('drc-lbl-blki', blki, '1'));

      const r4 = el('div', 'debrid-form-row');
      const pind = el('input'); pind.id = 'drc-pin-dir'; pind.type = 'text'; pind.placeholder = 'Panos Cosmatos, Ben Wheatley';
      const blkd = el('input'); blkd.id = 'drc-blk-dir'; blkd.type = 'text'; blkd.placeholder = 'Director name';
      r4.append(makeField('drc-lbl-pind', pind, '1'), makeField('drc-lbl-blkd', blkd, '1'));

      const notes = el('textarea', 'drc-textarea'); notes.id = 'drc-notes'; notes.maxLength = 500;
      const notesField = makeField('drc-lbl-notes', notes);

      // AI box
      const aiBox = el('div', 'drc-ai-box');
      const aiHead = el('div', 'drc-cfg-head');
      const aiHdr = el('span', 'drc-cfg-sub'); aiHdr.id = 'drc-ai-hdr';
      const aiPill = el('span', 'drc-pill'); aiPill.id = 'drc-ai-pill';
      aiHead.append(aiHdr, aiPill);

      const aiEnRow = el('label', 'row');
      const aiChk = el('input'); aiChk.id = 'drc-ai-en'; aiChk.type = 'checkbox';
      const aiEnLbl = el('span'); aiEnLbl.id = 'drc-lbl-ai-en';
      aiEnRow.append(aiChk, aiEnLbl);

      const aiRrRow = el('label', 'row');
      const aiRr = el('input'); aiRr.id = 'drc-ai-rr'; aiRr.type = 'checkbox';
      const aiRrLbl = el('span'); aiRrLbl.id = 'drc-lbl-ai-rr';
      aiRrRow.append(aiRr, aiRrLbl);

      const air1 = el('div', 'debrid-form-row');
      const prov = el('select'); prov.id = 'drc-ai-prov';
      PROVIDERS.forEach(([v, tx]) => { const o = el('option'); o.value = v; o.textContent = tx; prov.append(o); });
      const key = el('input'); key.id = 'drc-ai-key'; key.type = 'password'; key.autocomplete = 'new-password';
      air1.append(makeField('drc-lbl-ai-prov', prov, '1'), makeField('drc-lbl-ai-key', key, '1'));

      const urlRow = el('div', 'debrid-form-row hidden'); urlRow.id = 'drc-ai-url-row';
      const urlInp = el('input'); urlInp.id = 'drc-ai-url'; urlInp.type = 'url'; urlInp.placeholder = 'http://192.168.1.10:11434/v1';
      urlRow.append(makeField('drc-lbl-ai-url', urlInp, '1'));

      const air2 = el('div', 'debrid-form-row'); air2.style.alignItems = 'flex-end';
      const mod = el('input'); mod.id = 'drc-ai-model'; mod.type = 'text'; mod.setAttribute('list', 'drc-ai-datalist');
      mod.autocomplete = 'off'; mod.spellcheck = false; mod.placeholder = 'deepseek-v4.1-flash';
      const dl = el('datalist'); dl.id = 'drc-ai-datalist';
      const modField = makeField('drc-lbl-ai-mod', mod, '2'); modField.append(dl);
      const aiBtns = el('div', 'actions'); aiBtns.style.flexWrap = 'wrap';
      const bFetch = el('button', 'btn sm'); bFetch.id = 'drc-ai-fetch'; bFetch.type = 'button';
      const bTest = el('button', 'btn sm'); bTest.id = 'drc-ai-test'; bTest.type = 'button';
      const bClr = el('button', 'btn danger sm hidden'); bClr.id = 'drc-ai-key-clr'; bClr.type = 'button';
      aiBtns.append(bFetch, bTest, bClr);
      air2.append(modField, aiBtns);

      aiBox.append(aiHead, aiEnRow, aiRrRow, air1, urlRow, air2);

      const foot = el('div', 'actions'); foot.style.flexWrap = 'wrap';
      const bSave = el('button', 'btn primary sm'); bSave.id = 'drc-save'; bSave.type = 'button';
      const msg = el('span', 'muted'); msg.id = 'drc-cfg-msg';
      foot.append(bSave, msg);

      box.append(head, imdbRow, imdbHint, r1, r2, profWrap, r3, r4, notesField, aiBox, foot);
      root.replaceChildren(box);

      const imdbInp = $('debrid-imdb-id');
      if (imdbInp) imdbInp.addEventListener('input', () => syncSettingsState());

      preset.onchange = () => {
        const p = PRESETS[preset.value];
        if (!p) return;
        niche.value = String(p.niche_level); nicheVal.textContent = nicheText(niche.value);
        bud.value = p.budget_pref; minr.value = Number(p.min_rating).toFixed(1); minmc.value = String(p.min_metascore);
      };
      const markCustom = () => { preset.value = 'custom'; };
      niche.oninput = () => { nicheVal.textContent = nicheText(niche.value); markCustom(); };
      bud.onchange = markCustom; minr.onchange = markCustom; minmc.onchange = markCustom;
      prov.onchange = () => { urlRow.classList.toggle('hidden', prov.value !== 'custom'); };

      bFetch.onclick = async () => {
        bFetch.disabled = true;
        setCfgMsg(T('Fetching models…', 'Загрузка списка моделей…'), 'muted');
        try {
          const b = { ai_provider: prov.value, ai_base_url: urlInp.value.trim() };
          if (key.value.trim()) b.ai_api_key = key.value.trim();
          const r = await ctx.api('/api/debrid/recs/ai/models', { method: 'POST', body: JSON.stringify(b) });
          if (r && r.ok && Array.isArray(r.models)) {
            dl.replaceChildren(...r.models.map((m) => { const o = el('option'); o.value = m; return o; }));
            setCfgMsg(T(`Loaded ${r.models.length} models. Pick one in the Model field.`,
                        `Загружено ${r.models.length} моделей. Выберите в поле «Модель».`), 'ok-txt');
          } else setCfgMsg(errText(r && r.error), 'err-txt');
        } catch (_) { setCfgMsg(T('Network error.', 'Ошибка сети.'), 'err-txt'); }
        finally { bFetch.disabled = false; }
      };

      bTest.onclick = async () => {
        bTest.disabled = true;
        setCfgMsg(T('Testing AI connection…', 'Проверка подключения к ИИ…'), 'muted');
        try {
          const b = { ai_provider: prov.value, ai_base_url: urlInp.value.trim(), ai_model: mod.value.trim() };
          if (key.value.trim()) b.ai_api_key = key.value.trim();
          const r = await ctx.api('/api/debrid/recs/ai/test', { method: 'POST', body: JSON.stringify(b) });
          if (r && r.ok) setCfgMsg(T(`AI OK (${r.model}, ${r.latency_ms} ms)`, `ИИ работает (${r.model}, ${r.latency_ms} мс)`), 'ok-txt');
          else setCfgMsg(errText(r && r.error), 'err-txt');
        } catch (_) { setCfgMsg(T('Network error.', 'Ошибка сети.'), 'err-txt'); }
        finally { bTest.disabled = false; }
      };

      bClr.onclick = async () => {
        bClr.disabled = true;
        try {
          const r = await saveRecsCfg({ clear_ai_key: 1 }, false);
          if (r && r.ok) setCfgMsg(T('API key cleared.', 'API-ключ сброшен.'), 'ok-txt');
        } catch (_) {}
        finally { bClr.disabled = false; }
      };

      bSave.onclick = async () => {
        bSave.disabled = true;
        setCfgMsg(T('Saving…', 'Сохранение…'), 'muted');
        try {
          const r = await saveRecsCfg(null, false);
          if (r && r.ok) {
            setCfgMsg(T('Saved. Click Refresh on Recommended tab to rebuild.',
                        'Сохранено. Нажмите «Обновить» во вкладке «Рекомендации».'), 'ok-txt');
          } else setCfgMsg(errText(r && r.error), 'err-txt');
        } catch (_) { setCfgMsg(T('Network error.', 'Ошибка сети.'), 'err-txt'); }
        finally { bSave.disabled = false; }
      };
    }
    syncSettingsState(sum);
    relabelSettings();
  }

  async function saveFromForm(imdbChanged) {
    if (!cfgBuilt) return;
    const r = await saveRecsCfg(null, !!imdbChanged);
    if (r && r.ok && imdbChanged && r.configured) didInit = false;
  }

  /* ---- Recommended Tab UI inside #debrid-recs-root ---- */

  function build() {
    const root = $('debrid-recs-root');
    if (!root || built) return;
    built = true;

    const card = el('div', 'card');
    const head = el('div', 'drc-head');
    const title = el('div', 'card-h'); title.id = 'drc-hdr';
    const hact = el('div', 'drc-head-act');
    const ref = el('button', 'btn primary sm'); ref.id = 'drc-ref'; ref.type = 'button';
    hact.append(ref);
    head.append(title, hact);

    const meta = el('div', 'drc-meta muted'); meta.id = 'drc-meta'; meta.setAttribute('role', 'status');
    const warn = el('div', 'drc-warn hidden'); warn.id = 'drc-warn';

    const chipsWrap = el('div', 'drc-chips-wrap hidden'); chipsWrap.id = 'drc-chips-wrap';
    const chips = el('div', 'drc-chips'); chips.id = 'drc-chips';
    const chipHint = el('div', 'drc-chip-hint'); chipHint.id = 'drc-chip-hint';
    chipsWrap.append(chips, chipHint);

    const flts = el('div', 'drc-filters hidden'); flts.id = 'drc-filters';
    const sk = el('select'); sk.id = 'drc-kind';
    ['all', 'movie', 'series'].forEach((v) => { const o = el('option'); o.value = v; sk.append(o); });
    const ssrc = el('select'); ssrc.id = 'drc-src';
    ['all', 'consensus', 'imdb_similar', 'imdb_discovery', 'ai'].forEach((v) => { const o = el('option'); o.value = v; ssrc.append(o); });
    const ss = el('select'); ss.id = 'drc-sort';
    ['consensus', 'rating_desc', 'year_desc', 'niche_asc', 'title_asc'].forEach((v) => { const o = el('option'); o.value = v; ss.append(o); });
    const sf = el('input'); sf.id = 'drc-flt'; sf.type = 'search'; sf.autocomplete = 'off'; sf.spellcheck = false;
    const lf = makeField('drc-lbl-flt', sf); lf.classList.add('drc-flt-field');
    flts.append(makeField('drc-lbl-kind', sk), makeField('drc-lbl-src', ssrc), makeField('drc-lbl-sort', ss), lf);

    const togs = el('div', 'drc-toggles hidden'); togs.id = 'drc-toggles';
    const hvLbl = el('label', 'row');
    const hvChk = el('input'); hvChk.id = 'drc-hide-vid'; hvChk.type = 'checkbox'; hvChk.checked = true;
    const hvTxt = el('span'); hvTxt.id = 'drc-lbl-hv';
    hvLbl.append(hvChk, hvTxt);
    togs.append(hvLbl);

    const list = el('div', 'drc-list'); list.id = 'drc-list';
    const moreWrap = el('div', 'drc-more hidden'); moreWrap.id = 'drc-more-wrap';
    const moreBtn = el('button', 'btn ghost sm'); moreBtn.id = 'drc-more'; moreBtn.type = 'button';
    const rstBtn = el('button', 'btn ghost sm hidden'); rstBtn.id = 'drc-restore'; rstBtn.type = 'button';
    moreWrap.append(moreBtn, rstBtn);

    card.append(head, meta, warn, chipsWrap, flts, togs, list, moreWrap);
    root.replaceChildren(card);

    ref.onclick = () => refresh();
    sk.onchange = () => { shown = PAGE; renderList(); };
    ssrc.onchange = () => { shown = PAGE; renderList(); };
    ss.onchange = () => { shown = PAGE; renderList(); };
    sf.oninput = () => { shown = PAGE; renderList(); };
    hvChk.onchange = () => { shown = PAGE; renderList(); };
    moreBtn.onclick = () => { shown += PAGE; renderList(); };
    rstBtn.onclick = () => restoreDismissed();

    relabel();
  }

  function syncRefBtn() {
    const ref = $('drc-ref');
    if (!ref) return;
    ref.disabled = busy;
    ref.textContent = busy ? T('Loading…', 'Загрузка…') : T('Refresh', 'Обновить');
  }

  function relabel() {
    relabelSettings();
    if (!built) return;
    $('drc-hdr').textContent = T('Recommended', 'Рекомендации');
    $('drc-chip-hint').textContent = T('Click a genre to filter · click again to exclude (−) · 3rd click clears',
                                       'Клик — включить жанр · повторный клик — исключить (−) · 3-й — сброс');
    $('drc-lbl-kind').textContent = T('Type', 'Тип');
    const sk = $('drc-kind');
    sk.options[0].textContent = T('All', 'Все');
    sk.options[1].textContent = T('Movies', 'Фильмы');
    sk.options[2].textContent = T('Series', 'Сериалы');
    $('drc-lbl-src').textContent = T('Source', 'Источник');
    const ssrc = $('drc-src');
    ssrc.options[0].textContent = T('All (Consensus)', 'Все (Консенсус)');
    ssrc.options[1].textContent = T('Consensus (2+ sources)', 'Консенсус (2+ источника)');
    ssrc.options[2].textContent = T('IMDb Similar', 'IMDb Похожее');
    ssrc.options[3].textContent = T('IMDb Discovery', 'IMDb Поиск');
    ssrc.options[4].textContent = T('AI Picks', 'Отбор ИИ');
    $('drc-lbl-sort').textContent = T('Sort', 'Сортировка');
    const ss = $('drc-sort');
    ss.options[0].textContent = T('Best match (Consensus)', 'Лучшее (Консенсус)');
    ss.options[1].textContent = T('IMDb rating ↓', 'Рейтинг IMDb ↓');
    ss.options[2].textContent = T('Year ↓', 'Год ↓');
    ss.options[3].textContent = T('Most niche (votes ↑)', 'Самое нишевое (голоса ↑)');
    ss.options[4].textContent = T('Title A–Z', 'Название A–Z');
    $('drc-lbl-flt').textContent = T('Filter', 'Фильтр');
    $('drc-flt').placeholder = T('Title, original, director, genre, why, tt…', 'Название, оригинал, режиссёр, жанр, tt…');
    $('drc-lbl-hv').textContent = T('Hide already downloaded', 'Скрыть уже скачанное');
    $('drc-lbl-hv').title = T('Hides titles that already exist in ~/Videos', 'Скрывает фильмы и сериалы, которые уже есть в ~/Videos');
    syncRefBtn();
    renderMeta();
    renderChips();
    renderList();
  }

  function toggleChip(name) {
    const k = (name || '').toLowerCase();
    if (!k) return;
    const cur = chipState[k] || 0;
    if (cur === 0) chipState[k] = 1;
    else if (cur === 1) chipState[k] = -1;
    else delete chipState[k];
    saveChips();
    shown = PAGE;
    renderChips();
    renderList();
  }

  function buildTopFacets() {
    const counts = new Map();
    const items = (data && Array.isArray(data.items)) ? data.items : [];
    if (items.length > 0) {
      for (const it of items) {
        const raw = (it && it.interests) ? String(it.interests) : '';
        if (!raw) continue;
        const seen = new Set();
        for (const part of raw.split(',')) {
          const name = part.trim();
          if (!name) continue;
          const k = name.toLowerCase();
          if (seen.has(k)) continue;
          seen.add(k);
          const cur = counts.get(k);
          if (cur) cur.count++;
          else counts.set(k, { name, count: 1 });
        }
      }
    } else if (data && Array.isArray(data.interests_facets)) {
      for (const f of data.interests_facets) {
        const name = (f && f.name) ? String(f.name).trim() : '';
        if (!name) continue;
        const k = name.toLowerCase();
        counts.set(k, { name, count: Number(f.count || 0) });
      }
    }
    const sorted = Array.from(counts.values()).sort((a, b) =>
      (b.count - a.count) || a.name.toLowerCase().localeCompare(b.name.toLowerCase())
    );
    const top = sorted.slice(0, 50);
    const topKeys = new Set(top.map((f) => f.name.toLowerCase()));
    for (const k of Object.keys(chipState)) {
      if ((chipState[k] === 1 || chipState[k] === -1) && !topKeys.has(k)) {
        const extra = counts.get(k) || { name: k, count: 0 };
        top.push(extra);
        topKeys.add(k);
      }
    }
    return top;
  }

  function renderChips() {
    const wrap = $('drc-chips-wrap'), bar = $('drc-chips');
    if (!wrap || !bar) return;
    const facets = buildTopFacets();
    const activeKeys = Object.keys(chipState).filter((k) => chipState[k] === 1 || chipState[k] === -1);
    wrap.classList.toggle('hidden', facets.length === 0 && activeKeys.length === 0);
    if (!facets.length && !activeKeys.length) return;

    const frag = document.createDocumentFragment();
    if (activeKeys.length) {
      const clr = el('button', 'drc-chip clr', T('× Clear', '× Сброс'));
      clr.type = 'button';
      clr.onclick = () => { chipState = {}; saveChips(); shown = PAGE; renderChips(); renderList(); };
      frag.append(clr);
    }
    for (const f of facets) {
      const k = (f.name || '').toLowerCase();
      const st = chipState[k] || 0;
      const b = el('button', `drc-chip${st === 1 ? ' inc' : st === -1 ? ' exc' : ''}`);
      b.type = 'button';
      b.append(el('span', '', st === -1 ? `− ${f.name}` : f.name));
      b.append(el('span', 'drc-chip-cnt', String(f.count || 0)));
      b.onclick = () => toggleChip(f.name);
      frag.append(b);
    }
    bar.replaceChildren(frag);
  }

  function renderMeta(customText, cls) {
    const meta = $('drc-meta'), warnEl = $('drc-warn');
    if (!meta) return;
    if (warnEl) {
      const ws = (data && Array.isArray(data.warnings) && data.warnings.length)
        ? data.warnings.map(warnText).filter(Boolean) : [];
      warnEl.classList.toggle('hidden', ws.length === 0);
      warnEl.textContent = ws.join(' · ');
    }
    if (customText != null) { meta.className = `drc-meta ${cls || 'muted'}`; meta.textContent = customText; return; }
    meta.className = 'drc-meta muted';
    if (!data || !data.configured) {
      meta.textContent = T('Enable IMDb recommendations or AI in Debrid Settings.', 'Включите рекомендации IMDb или ИИ в настройках Debrid.');
      return;
    }
    const items = data.items || [];
    if (!data.cached && !items.length) {
      meta.textContent = busy
        ? T('Building recommendations (IMDb + AI)…', 'Сборка рекомендаций (IMDb + ИИ)…')
        : T('No cached recommendations yet. Click Refresh.', 'Кэш пока пуст. Нажмите «Обновить».');
      return;
    }
    const srcs = [];
    if (data.imdb_recs && data.imdb_can_recs) srcs.push('IMDb');
    if (data.ai_enabled && data.ai_ready) srcs.push(`AI (${data.ai_model || data.ai_provider})`);
    const parts = [];
    if (srcs.length) parts.push(srcs.join(' + '));
    parts.push(T(`${items.length} titles`, `${items.length} тайтлов`));
    if (data.consensus_count > 0) parts.push(T(`${data.consensus_count} consensus`, `${data.consensus_count} консенсус`));
    if (data.rated_excluded > 0) parts.push(T(`${data.rated_excluded} rated excluded`, `${data.rated_excluded} оценённых исключено`));
    const upd = fmtUpdated(data.updated_at);
    if (upd) parts.push(T(`Updated ${upd}`, `Обновлено ${upd}`));
    meta.textContent = parts.join(' · ');
  }

  async function dismissItem(it) {
    if (!data || !Array.isArray(data.items)) return;
    data.items = data.items.filter((x) => x.id !== it.id);
    if ((it.source_count || 1) >= 2 && data.consensus_count > 0) data.consensus_count--;
    data.dismissed_count = (data.dismissed_count || 0) + 1;
    if (ctx && ctx.setBadge) ctx.setBadge(data.items.length);
    renderMeta();
    renderList();
    try {
      const r = await ctx.api('/api/debrid/recs/dismiss', { method: 'POST', body: JSON.stringify({ id: it.id }) });
      if (r && r.ok && typeof r.dismissed_count === 'number') data.dismissed_count = r.dismissed_count;
    } catch (_) {}
  }

  async function restoreDismissed() {
    try {
      const r = await ctx.api('/api/debrid/recs/dismiss', { method: 'POST', body: JSON.stringify({ reset: 1 }) });
      if (r && r.ok) { if (data) data.dismissed_count = 0; refresh(); }
    } catch (_) {}
  }

  function renderList() {
    const list = $('drc-list'), flts = $('drc-filters'), togs = $('drc-toggles');
    const moreWrap = $('drc-more-wrap'), moreBtn = $('drc-more'), rstBtn = $('drc-restore');
    if (!list) return;

    const all = (data && data.items) || [];
    const dc = (data && data.dismissed_count) || 0;
    flts.classList.toggle('hidden', all.length === 0);
    togs.classList.toggle('hidden', all.length === 0);
    rstBtn.classList.toggle('hidden', dc <= 0);
    if (dc > 0) rstBtn.textContent = T(`Restore hidden (${dc})`, `Вернуть скрытые (${dc})`);

    if (!all.length) {
      moreBtn.classList.add('hidden');
      moreWrap.classList.toggle('hidden', dc <= 0);
      list.replaceChildren(el('div', 'drc-empty muted',
        busy ? T('Building recommendations (IMDb + AI)…', 'Сборка рекомендаций (IMDb + ИИ)…')
             : T('No recommendations yet.', 'Рекомендаций пока нет.')));
      return;
    }

    const kind = $('drc-kind').value;
    const src = $('drc-src').value;
    const sort = $('drc-sort').value;
    const q = ($('drc-flt').value || '').trim().toLowerCase();
    const hideVid = $('drc-hide-vid').checked;
    const incKeys = Object.keys(chipState).filter((k) => chipState[k] === 1);
    const excKeys = Object.keys(chipState).filter((k) => chipState[k] === -1);

    const rows = all.filter((it) => {
      if (kind !== 'all' && it.kind !== kind) return false;
      const srcs = Array.isArray(it.sources) ? it.sources : [];
      if (src === 'consensus' && (it.source_count || srcs.length) < 2) return false;
      if ((src === 'imdb_similar' || src === 'imdb_discovery' || src === 'ai') && !srcs.includes(src)) return false;
      if (hideVid && it.in_videos) return false;
      const ilist = splitCsv(it.interests).map((x) => x.toLowerCase());
      if (excKeys.length && excKeys.some((k) => ilist.includes(k))) return false;
      if (incKeys.length && !incKeys.some((k) => ilist.includes(k))) return false;
      if (!q) return true;
      return `${it.title || ''} ${it.orig || ''} ${it.director || ''} ${it.interests || ''} ${it.keywords || ''} ${it.because || ''} ${it.ai_why || ''} ${it.id || ''} ${it.year || ''}`
        .toLowerCase().includes(q);
    });

    if (sort === 'rating_desc') rows.sort((a, b) => (b.rating || 0) - (a.rating || 0) || (b.score || 0) - (a.score || 0));
    else if (sort === 'year_desc') rows.sort((a, b) => (b.year || 0) - (a.year || 0) || (b.rating || 0) - (a.rating || 0));
    else if (sort === 'niche_asc') rows.sort((a, b) => (a.votes || 9e9) - (b.votes || 9e9) || (b.rating || 0) - (a.rating || 0));
    else if (sort === 'title_asc') rows.sort((a, b) => (a.title || '').localeCompare(b.title || '', undefined, { sensitivity: 'base' }));
    else rows.sort((a, b) => ((b.source_count || 1) - (a.source_count || 1)) || ((b.score || 0) - (a.score || 0)) || ((b.rating || 0) - (a.rating || 0)));

    if (!rows.length) {
      moreBtn.classList.add('hidden');
      moreWrap.classList.toggle('hidden', dc <= 0);
      list.replaceChildren(el('div', 'drc-empty muted', T('No matches for current filters.', 'Ничего не найдено по текущим фильтрам.')));
      return;
    }

    const slice = rows.slice(0, shown);
    const frag = document.createDocumentFragment();
    for (const it of slice) {
      const sc = it.source_count || 1;
      const srcs = Array.isArray(it.sources) ? it.sources : [];
      const row = el('div', sc >= 2 ? 'drc-row consensus' : 'drc-row');
      const main = el('div', 'drc-main');
      const tl = el('div', 'drc-title-line');
      tl.append(el('span', 'drc-title', it.title || it.id));
      if (it.year) tl.append(el('span', 'drc-year', `(${it.year})`));
      if (it.kind === 'movie' || it.kind === 'series') {
        tl.append(el('span', `drc-pill ${it.kind}`, it.kind === 'movie' ? T('Movie', 'Фильм') : T('Series', 'Сериал')));
      }
      if (sc >= 2) {
        const names = srcs.map(srcLabel).join(' + ');
        const cp = el('span', 'drc-pill consensus', `${sc}/3 · ${names}`);
        tl.append(cp);
      } else if (srcs.includes('ai')) tl.append(el('span', 'drc-pill src-ai', 'AI'));
      else if (srcs.includes('imdb_discovery')) tl.append(el('span', 'drc-pill src-disc', T('Discovery', 'Поиск IMDb')));
      else tl.append(el('span', 'drc-pill src-sim', T('Similar', 'Похожее')));

      if (it.ai_score > 0) tl.append(el('span', 'drc-pill src-ai', `AI ${it.ai_score}/10`));
      if (it.in_watchlist) tl.append(el('span', 'drc-pill wl', 'Watchlist'));
      if (it.in_videos) tl.append(el('span', 'drc-pill vid', T('Downloaded', 'Скачано')));

      if (it.id) {
        const a = el('a', 'drc-rate', it.rating > 0 ? `★ ${Number(it.rating).toFixed(1)}` : 'IMDb ↗');
        a.href = `https://www.imdb.com/title/${it.id}/`;
        a.target = '_blank'; a.rel = 'noopener noreferrer';
        if (it.votes > 0) a.title = `${it.votes.toLocaleString()} votes`;
        tl.append(a);
      }
      if (it.metascore > 0) tl.append(el('span', 'drc-pill mc', `MC ${it.metascore}`));
      const bStr = fmtBudget(it.budget);
      if (bStr) tl.append(el('span', 'drc-pill', bStr));
      main.append(tl);

      if (it.ai_why) main.append(el('div', 'drc-because', `AI: ${it.ai_why}`));
      else if (it.because) main.append(el('div', 'drc-because', `${T('Because', 'На основе')}: ${it.because}`));

      const sub = el('div', 'drc-sub');
      const parts = [];
      if (it.director) parts.push(`${T('Dir.', 'Реж.')} ${it.director}`);
      if (it.orig) parts.push(it.orig);
      const rt = fmtRuntime(it.runtime);
      if (rt) parts.push(rt);
      if (it.votes > 0) parts.push(`${fmtVotes(it.votes)} ${T('votes', 'гол.')}`);
      if (parts.length) sub.append(el('span', '', parts.join(' · ')));
      splitCsv(it.interests).slice(0, 6).forEach((gn) => {
        const st = chipState[gn.toLowerCase()] || 0;
        const t = el('button', `drc-tag${st === 1 ? ' inc' : st === -1 ? ' exc' : ''}`, gn);
        t.type = 'button';
        t.onclick = () => toggleChip(gn);
        sub.append(t);
      });
      if (sub.childNodes.length) main.append(sub);

      const acts = el('div', 'drc-actions');
      const cat = it.kind === 'movie' ? '2000' : it.kind === 'series' ? '5000' : '';
      if (it.orig) {
        const bo = el('button', 'btn ghost sm', T('Orig', 'Ориг.'));
        bo.type = 'button'; bo.title = it.orig;
        bo.onclick = () => ctx.searchTitle(it.kind === 'movie' && it.year ? `${it.orig} ${it.year}` : it.orig, cat);
        acts.append(bo);
      }
      const bs = el('button', 'btn primary sm', T('Search', 'Искать'));
      bs.type = 'button';
      bs.onclick = () => ctx.searchTitle(it.kind === 'movie' && it.year ? `${it.title} ${it.year}` : it.title, cat);
      acts.append(bs);

      const bx = el('button', 'btn ghost sm drc-dismiss', '×');
      bx.type = 'button';
      bx.title = T('Dismiss recommendation', 'Скрыть рекомендацию');
      bx.setAttribute('aria-label', bx.title);
      bx.onclick = () => dismissItem(it);
      acts.append(bx);

      row.append(main, acts);
      frag.append(row);
    }
    list.replaceChildren(frag);

    const rem = rows.length - slice.length;
    moreBtn.classList.toggle('hidden', rem <= 0);
    if (rem > 0) moreBtn.textContent = T(`Show more (${rem} left)`, `Показать ещё (осталось ${rem})`);
    moreWrap.classList.toggle('hidden', rem <= 0 && dc <= 0);
  }

  function applyResult(r) {
    data = r; shown = PAGE; didInit = true;
    if (cfgBuilt) syncSettingsState(r);
    if (ctx && ctx.setBadge) ctx.setBadge((r.items && r.items.length) || r.count || 0);
    relabel();
  }

  function onData(r) {
    if (!r || !r.ok) return;
    if (!built) { data = r; return; }
    applyResult(r);
  }

  async function refresh() {
    if (!ctx) ctx = window.__korraDebridRecsCtx;
    build();
    if (busy) return;
    busy = true;
    syncRefBtn();
    renderMeta(T('Building recommendations (IMDb + AI)…', 'Сборка рекомендаций (IMDb + ИИ)…'), 'muted');
    try {
      const r = await ctx.runRefresh();
      if (r && r.ok) applyResult(r);
      else renderMeta(errText(r && r.error), 'err-txt');
    } catch (_) {
      renderMeta(T('Network error.', 'Ошибка сети.'), 'err-txt');
    } finally {
      busy = false; syncRefBtn(); renderList();
    }
  }

  async function activate() {
    ctx = window.__korraDebridRecsCtx;
    build();
    const pending = ctx.getSyncPromise && ctx.getSyncPromise();
    if (pending) {
      busy = true; syncRefBtn();
      renderMeta(T('Building recommendations (IMDb + AI)…', 'Сборка рекомендаций (IMDb + ИИ)…'), 'muted');
      try {
        const r = await pending;
        if (r && r.ok) applyResult(r);
        else renderMeta(errText(r && r.error), 'err-txt');
      } catch (_) {
        renderMeta(T('Network error.', 'Ошибка сети.'), 'err-txt');
      } finally {
        busy = false; syncRefBtn(); renderList();
      }
      return;
    }
    if (didInit) return;
    didInit = true;
    renderMeta(T('Loading…', 'Загрузка…'), 'muted');
    try {
      const r = await ctx.api('/api/debrid/recs');
      if (r && r.ok) {
        applyResult(r);
        if (r.configured && (!r.cached || r.stale)) refresh();
      } else {
        didInit = false;
        renderMeta(errText(r && r.error), 'err-txt');
      }
    } catch (_) {
      didInit = false;
      renderMeta(T('Network error.', 'Ошибка сети.'), 'err-txt');
    }
  }

  window.__korraDebridRecs = { activate, refresh, relabel, onData, mountSettings, saveFromForm };
})();
