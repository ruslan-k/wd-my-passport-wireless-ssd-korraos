/* Browser Web Worker wrapping TelegramMessenger/TinyASR WASM for multi-point subtitle sync */
'use strict';

let x = null;
let M = null;
let vadBytes = null;
const loadedPacks = {};

function mem() { return new Uint8Array(x.memory.buffer); }
function cstrRead(p) {
  if (!p) return '';
  const m = mem();
  let e = p;
  while (m[e]) e++;
  return new TextDecoder().decode(m.slice(p, e));
}
function put(b) {
  const p = x.tinyasr_alloc(b.length);
  mem().set(b, p);
  return [p, b.length];
}
function putCStr(s) { return put(new TextEncoder().encode((s || '') + '\0')); }
function release(pair) { x.tinyasr_dealloc(pair[0], pair[1]); }

async function loadRuntime() {
  if (x) return;
  const [wr, vr] = await Promise.all([
    fetch('/api/video/asr-asset?name=tinyasr.wasm'),
    fetch('/api/video/asr-asset?name=silero_vad.onnx'),
  ]);
  if (!wr.ok || !vr.ok) throw new Error('asr_runtime_missing');
  const [wBytes, vBytes] = await Promise.all([wr.arrayBuffer(), vr.arrayBuffer()]);
  vadBytes = new Uint8Array(vBytes);
  const mod = await WebAssembly.compile(wBytes);
  const inst = await WebAssembly.instantiate(mod, { env: { now: () => performance.now() / 1000 } });
  x = inst.exports;
}

async function loadPack(pack) {
  if (loadedPacks[pack]) { M = loadedPacks[pack]; return; }
  const r = await fetch(`/api/video/asr-asset?name=${encodeURIComponent(pack + '.tzf')}`);
  if (!r.ok) throw new Error('asr_pack_missing');
  const buf = new Uint8Array(await r.arrayBuffer());
  const a = put(buf), v = put(vadBytes), err = x.tinyasr_alloc(256);
  const m = x.tinyasr_load(a[0], a[1], v[0], v[1], err, 256);
  const em = cstrRead(err);
  x.tinyasr_dealloc(err, 256);
  release(a); release(v);
  if (!m) throw new Error(em || 'tinyasr_load_failed');
  loadedPacks[pack] = m;
  M = m;
}

function collectWordsArray(arrJson, outWords) {
  let ws = [];
  try { ws = JSON.parse(arrJson || '[]'); } catch (_) { return; }
  if (!Array.isArray(ws)) return;
  for (const w of ws) {
    const tx = (w && (w.text || w.word) || '').trim();
    const st = Number(w && (w.start ?? w.t0) != null ? (w.start ?? w.t0) : -1);
    if (tx && tx !== '\n' && tx !== '\n\n' && isFinite(st) && st >= 0) outWords.push({ w: tx, s: st });
  }
}

function transcribePcm(pcmFloat, lang) {
  let useLang = (lang || '').trim();
  if (!useLang && typeof x.tinyasr_lang === 'function') {
    useLang = cstrRead(x.tinyasr_lang(M, 0));
  }
  const lPair = putCStr(useLang);
  const err = x.tinyasr_alloc(512);
  const F = x.tinyasr_file_new(M, lPair[0], 1, err, 512);
  const em = cstrRead(err);
  release(lPair); x.tinyasr_dealloc(err, 512);
  if (!F) throw new Error(em || 'file_new_failed');
  const words = [];
  const drain = () => {
    for (let rPtr; (rPtr = x.tinyasr_file_next(F)); ) {
      collectWordsArray(cstrRead(rPtr), words);
    }
  };
  try {
    const CH = 80000;
    for (let off = 0; off < pcmFloat.length; off += CH) {
      const sl = pcmFloat.subarray(off, Math.min(pcmFloat.length, off + CH));
      const p = x.tinyasr_alloc(sl.length * 4);
      new Float32Array(x.memory.buffer, p, sl.length).set(sl);
      x.tinyasr_file_push(F, p, sl.length);
      x.tinyasr_dealloc(p, sl.length * 4);
      drain();
    }
    x.tinyasr_file_finish(F);
    drain();
  } finally {
    x.tinyasr_file_free(F);
  }
  return words;
}

self.onmessage = async (ev) => {
  const m = ev.data || {};
  try {
    if (m.type === 'init') {
      await loadRuntime();
      await loadPack(m.pack);
      self.postMessage({ type: 'ready' });
      return;
    }
    if (m.type === 'run') {
      const pcm = new Float32Array(m.pcm);
      const words = transcribePcm(pcm, m.lang);
      self.postMessage({ type: 'words', id: m.id, words });
    }
  } catch (err) {
    self.postMessage({ type: 'error', id: m.id, msg: String(err && err.message || err) });
  }
};
