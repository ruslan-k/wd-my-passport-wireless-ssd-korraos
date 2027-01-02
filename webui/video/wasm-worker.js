/* Off-main-thread LGPL FFmpeg WASM decoder worker for legacy video codecs */
'use strict';

let W = null;
let initP = null;
let opened = false;
let curSeq = 0;
let msgQ = Promise.resolve();

function u8() { return new Uint8Array(W.memory.buffer); }

function copyPlane(ptr, stride, w, h) {
  const out = new Uint8Array(w * h);
  const mem = u8();
  if (stride === w) {
    out.set(mem.subarray(ptr, ptr + w * h));
  } else {
    for (let r = 0; r < h; r++) {
      out.set(mem.subarray(ptr + r * stride, ptr + r * stride + w), r * w);
    }
  }
  return out;
}

function emitFrame() {
  const w = W.ld_width();
  const h = W.ld_height();
  const pf = W.ld_pix_fmt();
  if (w <= 0 || h <= 0 || pf < 0) return;
  const cw = (pf === 2) ? w : ((w + 1) >> 1);
  const ch = (pf === 0) ? ((h + 1) >> 1) : h;
  const y = copyPlane(W.ld_plane_y(), W.ld_stride_y(), w, h);
  const u = copyPlane(W.ld_plane_u(), W.ld_stride_u(), cw, ch);
  const v = copyPlane(W.ld_plane_v(), W.ld_stride_v(), cw, ch);
  const ptsMs = W.ld_pts_ms();
  self.postMessage(
    { type: 'frame', seq: curSeq, w, h, cw, ch, pf, ptsMs, y: y.buffer, u: u.buffer, v: v.buffer },
    [y.buffer, u.buffer, v.buffer]
  );
}

function initWasm() {
  if (W) return Promise.resolve();
  if (initP) return initP;
  initP = (async () => {
    const res = await fetch('/video/legacy-dec.wasm');
    if (!res.ok) throw new Error('wasm_http_' + res.status);
    const bytes = await res.arrayBuffer();
    const imports = {
      env: {
        emscripten_notify_memory_growth: () => {},
      },
      wasi_snapshot_preview1: {
        fd_write: () => 0,
        fd_close: () => 0,
        fd_seek: () => 0,
        fd_read: () => 0,
        fd_fdstat_get: () => 0,
        environ_sizes_get: (pc, pb) => {
          const dv = new DataView(W.memory.buffer);
          dv.setUint32(pc, 0, true);
          dv.setUint32(pb, 0, true);
          return 0;
        },
        environ_get: () => 0,
        clock_time_get: (_id, _prec, out) => {
          const dv = new DataView(W.memory.buffer);
          const ns = BigInt(Math.round(performance.now() * 1e6));
          dv.setBigUint64(out, ns, true);
          return 0;
        },
        proc_exit: () => {},
      },
    };
    let inst;
    try {
      inst = await WebAssembly.instantiate(bytes, imports);
    } catch (_) {
      inst = await WebAssembly.instantiate(bytes, { wasi_snapshot_preview1: imports.wasi_snapshot_preview1 });
    }
    W = inst.instance.exports;
    if (typeof W._initialize === 'function') W._initialize();
  })().catch((err) => { initP = null; throw err; });
  return initP;
}

async function handleMsg(m) {
  const seq = m.seq | 0;
  try {
    if (m.type === 'init') {
      await initWasm();
      self.postMessage({ type: 'ready' });
      return;
    }
    if (!W) await initWasm();
    if (m.type === 'open') {
      curSeq = seq;
      const ex = m.extra ? new Uint8Array(m.extra) : null;
      let ep = 0;
      if (ex && ex.length) {
        ep = W.ld_alloc(ex.length);
        if (ep) u8().set(ex, ep);
      }
      const rc = W.ld_open(m.codecId | 0, m.width | 0, m.height | 0, ep, ex ? ex.length : 0);
      if (ep) W.ld_free(ep);
      opened = (rc === 0);
      self.postMessage({ type: 'opened', seq: curSeq, rc });
      return;
    }
    if (m.type === 'pkt') {
      try {
        if (opened && seq === curSeq) {
          const d = new Uint8Array(m.data);
          const p = W.ld_alloc(d.length);
          if (p) {
            u8().set(d, p);
            let r = W.ld_decode(p, d.length, m.ptsMs);
            W.ld_free(p);
            while (r === 1) {
              emitFrame();
              r = W.ld_receive_next();
            }
          }
        }
      } finally {
        self.postMessage({ type: 'pkt_done', seq });
      }
      return;
    }
    if (m.type === 'drain') {
      if (opened && seq === curSeq) {
        let r = W.ld_drain();
        while (r === 1) {
          emitFrame();
          r = W.ld_receive_next();
        }
      }
      self.postMessage({ type: 'drained', seq });
      return;
    }
    if (m.type === 'flush') {
      if (opened && seq === curSeq) W.ld_flush();
      return;
    }
    if (m.type === 'close') {
      if (opened && (!seq || seq === curSeq)) { W.ld_close(); opened = false; }
      return;
    }
  } catch (err) {
    self.postMessage({ type: 'error', seq, fatal: !W, msg: String(err && err.message || err) });
  }
}

self.onmessage = (ev) => {
  const m = ev.data || {};
  msgQ = msgQ.then(() => handleMsg(m));
};
