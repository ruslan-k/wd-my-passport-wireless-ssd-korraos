/* Browser-side streaming fMP4 + WebGL YUV + AudioContext player for legacy codecs
 * (MPEG-4 Part 2 / XviD / DivX, MPEG-1/2, H.263, MJPEG). Zero video re-encode on WD. */
'use strict';

window.KorraWasmPlayer = (() => {
  const SR_TBL = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350];

  function u32(b, o) { return ((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]) >>> 0; }
  function i32(b, o) { return (b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]; }
  function u16(b, o) { return (b[o] << 8) | b[o + 1]; }
  function u64(b, o) { return u32(b, o) * 4294967296 + u32(b, o + 4); }
  function i64(b, o) { return i32(b, o) * 4294967296 + u32(b, o + 4); }
  function fcc(b, o) { return String.fromCharCode(b[o], b[o + 1], b[o + 2], b[o + 3]); }

  function readDescrLen(b, pos, end) {
    let len = 0, p = pos;
    for (let i = 0; i < 4 && p < end; i++) {
      const c = b[p++];
      len = (len << 7) | (c & 0x7f);
      if (!(c & 0x80)) break;
    }
    return [len, p];
  }

  function parseEsds(b, start, end) {
    // Search for DecoderSpecificInfo tag 0x05 inside esds descriptor tree
    let p = start + 4; // version+flags
    let out = null;
    function walk(s, e) {
      let q = s;
      while (q < e - 2) {
        const tag = b[q++];
        const [len, nq] = readDescrLen(b, q, e);
        q = nq;
        if (q + len > e) break;
        if (tag === 0x05) { out = b.slice(q, q + len); return; }
        if (tag === 0x03 && q + 3 <= q + len) {
          const fl = b[q + 2]; let o = q + 3;
          if (fl & 0x80) o += 2;
          if (fl & 0x40 && o < q + len) o += 1 + b[o];
          if (fl & 0x20) o += 2;
          walk(o, q + len);
        } else if (tag === 0x04) walk(q + 13, q + len);
        q += len;
      }
    }
    walk(p, end);
    return out;
  }

  function parseAacAsc(asc) {
    if (!asc || asc.length < 2) return { obj: 2, srIdx: 3, ch: 2 };
    const b0 = asc[0], b1 = asc[1];
    const obj = (b0 >> 3) & 0x1f;
    const srIdx = ((b0 & 7) << 1) | ((b1 >> 7) & 1);
    const ch = (b1 >> 3) & 0x0f;
    return { obj: obj || 2, srIdx: srIdx < 13 ? srIdx : 3, ch: ch || 2 };
  }

  function makeAdtsHeader(aacLen, cfg) {
    const frameLen = aacLen + 7;
    const profile = Math.max(0, Math.min(3, (cfg.obj || 2) - 1));
    const sr = cfg.srIdx & 0x0f;
    const ch = cfg.ch & 0x07;
    const h = new Uint8Array(7);
    h[0] = 0xff;
    h[1] = 0xf1;
    h[2] = (profile << 6) | (sr << 2) | ((ch >> 2) & 1);
    h[3] = ((ch & 3) << 6) | ((frameLen >> 11) & 3);
    h[4] = (frameLen >> 3) & 0xff;
    h[5] = ((frameLen & 7) << 5) | 0x1f;
    h[6] = 0xfc;
    return h;
  }

  function codecIdFromName(name) {
    const n = (name || '').toLowerCase();
    if (n === 'mpeg4' || n === 'mp4v' || n === 'xvid' || n === 'divx') return 1;
    if (n === 'mpeg2video' || n === 'mp2v') return 2;
    if (n === 'mpeg1video' || n === 'mp1v') return 3;
    if (n === 'h263' || n === 's263') return 4;
    if (n === 'mjpeg' || n === 'jpeg') return 5;
    if (n === 'vc1' || n === 'vc-1' || n === 'wvc1') return 6;
    if (n === 'wmv3') return 7;
    return 1;
  }

  function isVc1KeyPacket(d, flags) {
    if (!d || d.length < 5) return false;
    // Non-Annex-E VC-1 (no 00 00 01 start code prefix): fall back to MP4 sync flag
    if (!(d[0] === 0 && d[1] === 0 && d[2] === 1)) return !(flags & 0x10000);
    const n = Math.min(d.length, 256);
    for (let i = 0; i + 4 <= n; i++) {
      if (d[i] === 0 && d[i + 1] === 0 && d[i + 2] === 1) {
        const sc = d[i + 3];
        if (sc === 0x0f || sc === 0x0e) return true; // SC_SEQ / SC_ENTRY
        if (sc === 0x0d && i + 4 < d.length) {
          const b = d[i + 4];
          // Progressive PTYPE=110 (0xC0..0xDF), Interlace FCM=0+110 (0x60..0x6F), FCM=10+110 (0xB0..0xB7), FCM=11+000 (0xC0..0xC7)
          return (b & 0xe0) === 0xc0 || (b & 0xf0) === 0x60 || (b & 0xf8) === 0xb0;
        }
      }
    }
    return false;
  }

  function parseMoov(b, start, end) {
    const tracks = {};
    const defaults = {};
    let mvhdTs = 1000;
    function walkChildren(s, e, cb) {
      let p = s;
      while (p + 8 <= e) {
        let sz = u32(b, p);
        const type = fcc(b, p + 4);
        let hdr = 8;
        if (sz === 1) { if (p + 16 > e) break; sz = u64(b, p + 8); hdr = 16; }
        else if (sz === 0) sz = e - p;
        if (sz < hdr || p + sz > e) break;
        cb(type, p + hdr, p + sz);
        p += sz;
      }
    }
    walkChildren(start, end, (type, s, e) => {
      if (type === 'mvhd') {
        if (s + 16 <= e) {
          const ver = b[s];
          const ts = ver === 1 ? (s + 24 <= e ? u32(b, s + 20) : 0) : u32(b, s + 12);
          if (ts > 0) mvhdTs = ts;
        }
      } else if (type === 'mvex') {
        walkChildren(s, e, (t2, s2, e2) => {
          if (t2 === 'trex' && s2 + 24 <= e2) {
            const tid = u32(b, s2 + 4);
            defaults[tid] = {
              dur: u32(b, s2 + 12),
              size: u32(b, s2 + 16),
              flags: u32(b, s2 + 20),
            };
          }
        });
      } else if (type === 'trak') {
        const tk = { id: 0, handler: '', timescale: 1000, w: 0, h: 0, extra: null, aacCfg: null, sampleName: '', elst: [], startPresSec: 0, editShiftSec: 0 };
        walkChildren(s, e, (t2, s2, e2) => {
          if (t2 === 'tkhd' && s2 + 24 <= e2) {
            const ver = b[s2];
            tk.id = ver === 1 ? u32(b, s2 + 20) : u32(b, s2 + 12);
          } else if (t2 === 'edts') {
            walkChildren(s2, e2, (t3, s3, e3) => {
              if (t3 === 'elst' && s3 + 8 <= e3) {
                const ver = b[s3];
                const cnt = u32(b, s3 + 4);
                const entSz = ver === 1 ? 20 : 12;
                let o = s3 + 8;
                for (let i = 0; i < cnt && o + entSz <= e3; i++) {
                  const dur = ver === 1 ? u64(b, o) : u32(b, o);
                  o += ver === 1 ? 8 : 4;
                  const mt = ver === 1 ? i64(b, o) : i32(b, o);
                  o += (ver === 1 ? 8 : 4) + 4;
                  tk.elst.push({ dur, mt });
                }
              }
            });
          } else if (t2 === 'mdia') {
            walkChildren(s2, e2, (t3, s3, e3) => {
              if (t3 === 'mdhd' && s3 + 16 <= e3) {
                const ver = b[s3];
                tk.timescale = ver === 1 ? u32(b, s3 + 20) : u32(b, s3 + 12);
              } else if (t3 === 'hdlr' && s3 + 12 <= e3) {
                tk.handler = fcc(b, s3 + 8);
              } else if (t3 === 'minf') {
                walkChildren(s3, e3, (t4, s4, e4) => {
                  if (t4 === 'stbl') {
                    walkChildren(s4, e4, (t5, s5, e5) => {
                      if (t5 === 'stsd' && s5 + 16 <= e5) {
                        const es = s5 + 8;
                        const esz = u32(b, es);
                        const ename = fcc(b, es + 4);
                        tk.sampleName = ename;
                        const ee = Math.min(e5, es + esz);
                        if (tk.handler === 'vide' && es + 86 <= ee) {
                          tk.w = u16(b, es + 32);
                          tk.h = u16(b, es + 34);
                          walkChildren(es + 86, ee, (t6, s6, e6) => {
                            if (t6 === 'esds') tk.extra = parseEsds(b, s6, e6);
                            else if (t6 === 'dvc1' && e6 - s6 > 7) tk.extra = b.slice(s6 + 7, e6);
                          });
                        } else if (tk.handler === 'soun' && es + 36 <= ee) {
                          walkChildren(es + 36, ee, (t6, s6, e6) => {
                            if (t6 === 'esds') {
                              const asc = parseEsds(b, s6, e6);
                              tk.aacCfg = parseAacAsc(asc);
                            }
                          });
                        }
                      }
                    });
                  }
                });
              }
            });
          }
        });
        if (tk.id) tracks[tk.id] = tk;
      }
    });
    Object.values(tracks).forEach((tk) => {
      if (!tk.elst.length) return;
      let emptySec = 0, firstMt = null;
      for (const en of tk.elst) {
        if (en.mt < 0 && firstMt === null) emptySec += en.dur / mvhdTs;
        else if (firstMt === null) firstMt = en.mt;
      }
      tk.startPresSec = emptySec;
      tk.editShiftSec = emptySec - (firstMt !== null ? (firstMt / (tk.timescale || 1000)) : 0);
    });
    return { tracks, defaults, mvhdTs };
  }

  function parseMoof(b, start, end, defaults) {
    const trafs = [];
    let p = start;
    while (p + 8 <= end) {
      let sz = u32(b, p);
      const type = fcc(b, p + 4);
      let hdr = 8;
      if (sz === 1) { sz = u64(b, p + 8); hdr = 16; }
      else if (sz === 0) sz = end - p;
      if (sz < hdr || p + sz > end) break;
      if (type === 'traf') {
        const tf = { tid: 0, baseTime: 0, defDur: 0, defSize: 0, defFlags: 0, dataOff: 0, samples: [] };
        let tp = p + hdr, te = p + sz;
        while (tp + 8 <= te) {
          let ssz = u32(b, tp);
          const tt = fcc(b, tp + 4);
          const ts = tp + 8, tee = tp + ssz;
          if (ssz < 8 || tee > te) break;
          if (tt === 'tfhd' && ts + 8 <= tee) {
            const fl = u32(b, ts) & 0xffffff;
            tf.tid = u32(b, ts + 4);
            const td = defaults[tf.tid] || { dur: 0, size: 0, flags: 0 };
            tf.defDur = td.dur; tf.defSize = td.size; tf.defFlags = td.flags;
            let o = ts + 8;
            if (fl & 0x01) o += 8;
            if (fl & 0x02) o += 4;
            if (fl & 0x08) { tf.defDur = u32(b, o); o += 4; }
            if (fl & 0x10) { tf.defSize = u32(b, o); o += 4; }
            if (fl & 0x20) { tf.defFlags = u32(b, o); o += 4; }
          } else if (tt === 'tfdt' && ts + 8 <= tee) {
            const ver = b[ts];
            tf.baseTime = ver === 1 && ts + 12 <= tee ? u64(b, ts + 4) : u32(b, ts + 4);
          } else if (tt === 'trun' && ts + 8 <= tee) {
            const ver = b[ts];
            const fl = u32(b, ts) & 0xffffff;
            const cnt = u32(b, ts + 4);
            let o = ts + 8;
            let curOff = 0;
            if (fl & 0x01) { curOff = i32(b, o); o += 4; }
            let firstFlags = tf.defFlags;
            if (fl & 0x04) { firstFlags = u32(b, o); o += 4; }
            tf.dataOff = curOff;
            let dts = tf.baseTime;
            for (let i = 0; i < cnt && o <= tee; i++) {
              const dur = (fl & 0x100) ? u32(b, o) : tf.defDur; if (fl & 0x100) o += 4;
              const ssz2 = (fl & 0x200) ? u32(b, o) : tf.defSize; if (fl & 0x200) o += 4;
              const sfl = (fl & 0x400) ? u32(b, o) : (i === 0 ? firstFlags : tf.defFlags); if (fl & 0x400) o += 4;
              let cto = 0;
              if (fl & 0x800) { cto = ver === 1 ? i32(b, o) : u32(b, o); o += 4; }
              tf.samples.push({ dur, size: ssz2, dts, pts: dts + cto, flags: sfl });
              dts += dur;
            }
          }
          tp += ssz;
        }
        trafs.push(tf);
      }
      p += sz;
    }
    return trafs;
  }

  function createYuvRenderer(canvas) {
    let gl = null, prog = null, texY = null, texU = null, texV = null;
    try {
      gl = canvas.getContext('webgl', { alpha: false, antialias: false, preserveDrawingBuffer: true });
    } catch (_) { gl = null; }
    if (gl) {
      const vs = 'attribute vec2 p;varying vec2 v;void main(){v=vec2(p.x*.5+.5,.5-p.y*.5);gl_Position=vec4(p,0,1);}';
      const fs = 'precision mediump float;varying vec2 v;uniform sampler2D yT,uT,vT;void main(){float y=texture2D(yT,v).r;float u=texture2D(uT,v).r-.5;float w=texture2D(vT,v).r-.5;y=(y-0.062745)*1.16438;vec3 c=vec3(y+1.59603*w,y-0.39176*u-0.81297*w,y+2.01723*u);gl_FragColor=vec4(clamp(c,0.,1.),1.);}';
      const mkSh = (t, s) => { const sh = gl.createShader(t); gl.shaderSource(sh, s); gl.compileShader(sh); return sh; };
      prog = gl.createProgram();
      gl.attachShader(prog, mkSh(gl.VERTEX_SHADER, vs));
      gl.attachShader(prog, mkSh(gl.FRAGMENT_SHADER, fs));
      gl.linkProgram(prog);
      gl.useProgram(prog);
      const buf = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, buf);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
      const loc = gl.getAttribLocation(prog, 'p');
      gl.enableVertexAttribArray(loc);
      gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);
      const mkT = (unit, name) => {
        const tx = gl.createTexture();
        gl.activeTexture(gl.TEXTURE0 + unit);
        gl.bindTexture(gl.TEXTURE_2D, tx);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.uniform1i(gl.getUniformLocation(prog, name), unit);
        return tx;
      };
      texY = mkT(0, 'yT');
      texU = mkT(1, 'uT');
      texV = mkT(2, 'vT');
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      let texW = 0, texH = 0, texCW = 0, texCH = 0;
      return {
        draw(f) {
          if (canvas.width !== f.w || canvas.height !== f.h) {
            canvas.width = f.w; canvas.height = f.h;
            gl.viewport(0, 0, f.w, f.h);
          }
          const resize = (f.w !== texW || f.h !== texH || f.cw !== texCW || f.ch !== texCH);
          if (resize) { texW = f.w; texH = f.h; texCW = f.cw; texCH = f.ch; }
          gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, texY);
          if (resize) gl.texImage2D(gl.TEXTURE_2D, 0, gl.LUMINANCE, f.w, f.h, 0, gl.LUMINANCE, gl.UNSIGNED_BYTE, f.y);
          else gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, f.w, f.h, gl.LUMINANCE, gl.UNSIGNED_BYTE, f.y);
          gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, texU);
          if (resize) gl.texImage2D(gl.TEXTURE_2D, 0, gl.LUMINANCE, f.cw, f.ch, 0, gl.LUMINANCE, gl.UNSIGNED_BYTE, f.u);
          else gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, f.cw, f.ch, gl.LUMINANCE, gl.UNSIGNED_BYTE, f.u);
          gl.activeTexture(gl.TEXTURE2); gl.bindTexture(gl.TEXTURE_2D, texV);
          if (resize) gl.texImage2D(gl.TEXTURE_2D, 0, gl.LUMINANCE, f.cw, f.ch, 0, gl.LUMINANCE, gl.UNSIGNED_BYTE, f.v);
          else gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, f.cw, f.ch, gl.LUMINANCE, gl.UNSIGNED_BYTE, f.v);
          gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        },
        clear() { gl.clearColor(0, 0, 0, 1); gl.clear(gl.COLOR_BUFFER_BIT); },
      };
    }
    const ctx2d = canvas.getContext('2d');
    let imgData = null;
    return {
      draw(f) {
        if (canvas.width !== f.w || canvas.height !== f.h) {
          canvas.width = f.w; canvas.height = f.h;
          imgData = ctx2d.createImageData(f.w, f.h);
        }
        const d = imgData.data;
        const sx = f.w / f.cw, sy = f.h / f.ch;
        for (let r = 0; r < f.h; r++) {
          const cr = (r / sy) | 0;
          for (let c = 0; c < f.w; c++) {
            const cc = (c / sx) | 0;
            const yv = (f.y[r * f.w + c] - 16) * 1.16438;
            const uv = f.u[cr * f.cw + cc] - 128;
            const vv = f.v[cr * f.cw + cc] - 128;
            const o = (r * f.w + c) * 4;
            d[o] = Math.max(0, Math.min(255, yv + 1.59603 * vv));
            d[o + 1] = Math.max(0, Math.min(255, yv - 0.39176 * uv - 0.81297 * vv));
            d[o + 2] = Math.max(0, Math.min(255, yv + 2.01723 * uv));
            d[o + 3] = 255;
          }
        }
        ctx2d.putImageData(imgData, 0, 0);
      },
      clear() { if (ctx2d) ctx2d.clearRect(0, 0, canvas.width, canvas.height); },
    };
  }

  let sharedWorker = null;
  let nextSeq = 1;
  let activeHandler = null;
  let activeInst = null;

  function ensureWorker() {
    if (!sharedWorker) {
      sharedWorker = new Worker('/video/wasm-worker.js');
      sharedWorker.onmessage = (ev) => { if (activeHandler) activeHandler(ev); };
      sharedWorker.onerror = (err) => {
        if (activeHandler) activeHandler({ data: { type: 'error', fatal: true, msg: (err && err.message) || 'worker_err' } });
      };
    }
    return sharedWorker;
  }

  function resetWorker() {
    if (sharedWorker) { try { sharedWorker.terminate(); } catch (_) {} sharedWorker = null; }
  }

  function create(opts) {
    // opts: { canvas, url, startOffset, codecName, width, height, hasAudio, volume, muted, rate, onTime, onPlay, onPause, onSpin, onEnd, onError, onReadyOffset }
    const canvas = opts.canvas;
    const renderer = createYuvRenderer(canvas);
    renderer.clear();

    const mySeq = nextSeq++;

    const ac = new AbortController();
    let destroyed = false;
    let paused = false;
    let ended = false;
    let eof = false;
    let buffering = false;
    let acResuming = false;
    let hasAudio = !!opts.hasAudio;
    let volume = opts.volume != null ? opts.volume : 1;
    let muted = !!opts.muted;
    let rate = opts.rate || 1;
    let baseOffset = opts.startOffset || 0;
    let started = false;
    let renderedFirst = false;

    // AudioContext master clock
    const AC = window.AudioContext || window.webkitAudioContext;
    let actx = null, gain = null;
    try {
      actx = AC ? new AC() : null;
      if (actx) {
        gain = actx.createGain();
        gain.gain.value = muted ? 0 : volume;
        gain.connect(actx.destination);
      }
    } catch (_) { actx = null; }

    let mediaBase = 0; // media sec corresponding to clockAnchor
    let clockSrc = 'perf'; // 'ac' when AudioContext is running, else 'perf'
    let clockAnchor = 0; // actx.currentTime or performance.now()/1000
    let aNextCtxTime = 0;
    let aNextMediaPts = 0;
    let aBufferedEnd = 0;
    let aSources = []; // [{ src, abuf, pts, when, off, dur }]
    let aPending = []; // [{ abuf, pts }]
    let aBatch = [];
    let aBatchDur = 0;
    let aBatchFirstPts = 0;
    let aCfg = { obj: 2, srIdx: 3, ch: 2 };
    let aDecoding = Promise.resolve();
    let aDecodedCount = 0;

    // Video queue
    const vCodecId = codecIdFromName(opts.codecName);
    let vTrack = null, aTrack = null, defaults = {};
    let vFrames = []; // sorted by ptsSec
    let vPktQ = []; // encoded packets [{ buf, ptsMs, size }]
    let vPktBytes = 0;
    let vPktLastPts = 0;
    let vDrainSent = false;
    let vSawKey = (vCodecId !== 6);
    let vPreKeyMoofs = 0;
    let aStartCut = -1;
    let vInFlight = 0;
    let vBufferedEnd = 0;
    let vOpened = false;
    let lastVideoFrame = null;
    let lastDrawnPts = 0;
    let lastRafMs = performance.now();
    let streamWake = null;
    let rafId = 0;
    let bgTimer = 0;

    const worker = ensureWorker();

    function isHd() {
      const w = (vTrack && vTrack.w) || opts.width || 0;
      const h = (vTrack && vTrack.h) || opts.height || 0;
      return w * h >= 1280 * 720;
    }

    function pumpVideoWorker() {
      if (destroyed || !vOpened) return;
      const maxDecoded = isHd() ? 36 : 60;
      const maxInF = isHd() ? 8 : 12;
      while (!destroyed && vPktQ.length > 0 && vInFlight < maxInF && (vFrames.length + vInFlight) < maxDecoded) {
        const pkt = vPktQ.shift();
        vPktBytes = Math.max(0, vPktBytes - pkt.size);
        vInFlight++;
        worker.postMessage({ type: 'pkt', seq: mySeq, data: pkt.buf, ptsMs: pkt.ptsMs }, [pkt.buf]);
      }
      if (eof && !vPktQ.length && !vDrainSent) {
        vDrainSent = true;
        worker.postMessage({ type: 'drain', seq: mySeq });
      }
    }

    function wakeStream() {
      pumpVideoWorker();
      if (streamWake) { const fn = streamWake; streamWake = null; fn(); }
    }

    function isBg() {
      return document.hidden || (performance.now() - lastRafMs > 400);
    }

    function readClock(src) {
      return src === 'ac' && actx ? actx.currentTime : (performance.now() / 1000);
    }

    function mediaTime() {
      if (!started) return 0;
      if (paused || buffering) return mediaBase;
      if (clockSrc === 'ac' && (!actx || actx.state !== 'running')) {
        if (acResuming) return mediaBase;
        reanchorClock(mediaBase);
      }
      return Math.max(0, mediaBase + (readClock(clockSrc) - clockAnchor) * rate);
    }

    function reanchorClock(newMt) {
      mediaBase = Math.max(0, newMt != null ? newMt : mediaTime());
      clockSrc = (actx && actx.state === 'running') ? 'ac' : 'perf';
      clockAnchor = readClock(clockSrc);
    }

    function resumeAudioCtx() {
      if (!actx || actx.state === 'running' || acResuming) return;
      acResuming = true;
      actx.resume().catch(() => {}).finally(() => {
        acResuming = false;
        if (destroyed || paused) return;
        if (actx && actx.state === 'running') {
          if (started && !buffering && clockSrc !== 'ac') reanchorClock();
          schedulePendingAudio();
        } else if (started && !buffering && clockSrc === 'ac') {
          reanchorClock(mediaBase);
        }
      });
    }

    if (actx) {
      actx.onstatechange = () => {
        if (destroyed || paused) return;
        if (actx.state === 'running') {
          if (started && !buffering && clockSrc !== 'ac') {
            const curMt = mediaTime();
            reanchorClock(curMt);
            while (aPending.length && aPending[0].pts + aPending[0].abuf.duration <= curMt - 0.05) {
              aPending.shift();
            }
          }
          schedulePendingAudio();
        } else if (started && !buffering && !acResuming && clockSrc === 'ac') {
          reanchorClock(mediaBase);
        }
      };
    }

    function syncAudioGain() {
      if (gain) gain.gain.value = muted ? 0 : volume;
    }

    function startClockAt(mt, anchorCtxTime) {
      started = true;
      buffering = false;
      mediaBase = Math.max(0, mt || 0);
      if (anchorCtxTime != null && actx && actx.state === 'running') {
        clockSrc = 'ac';
        clockAnchor = anchorCtxTime;
      } else {
        reanchorClock(mediaBase);
      }
      if (actx && hasAudio && !paused && actx.state !== 'running') resumeAudioCtx();
      if (opts.onSpin) opts.onSpin(false);
      if (!paused && opts.onPlay) opts.onPlay();
    }

    function stopAllAudioSources() {
      for (const e of aSources) {
        e.src.onended = null;
        try { e.src.stop(); } catch (_) {}
      }
      aSources = [];
      aNextCtxTime = 0;
      aNextMediaPts = 0;
    }

    function startAudioNode(abuf, pts, when, off) {
      const src = actx.createBufferSource();
      src.buffer = abuf;
      src.playbackRate.value = rate;
      src.connect(gain);
      const rem = Math.max(0, abuf.duration - off);
      if (off > 0) src.start(when, off);
      else src.start(when);
      aNextCtxTime = when + rem / rate;
      aNextMediaPts = pts + abuf.duration;
      const entry = { src, abuf, pts, when, off, dur: abuf.duration };
      aSources.push(entry);
      src.onended = () => {
        const ix = aSources.indexOf(entry);
        if (ix >= 0) aSources.splice(ix, 1);
        if (!destroyed && started && !paused && isBg()) drainBgFrames();
        wakeStream();
      };
    }

    function schedulePendingAudio() {
      if (destroyed || paused || !actx || actx.state !== 'running') return;
      while (aPending.length) {
        const { abuf, pts } = aPending.shift();
        const dur = abuf.duration || 0;
        if (dur <= 0) continue;
        const nowT = actx.currentTime;
        if (!started || buffering) {
          const when = nowT + 0.04;
          aNextCtxTime = 0;
          if (!started) startClockAt(pts, when);
          else {
            buffering = false;
            mediaBase = pts;
            clockSrc = 'ac';
            clockAnchor = when;
            if (opts.onSpin) opts.onSpin(false);
          }
          startAudioNode(abuf, pts, when, 0);
          continue;
        }
        if (clockSrc !== 'ac') reanchorClock();
        const targetWhen = clockAnchor + (pts - mediaBase) / rate;
        const hasChain = aSources.length > 0 && aNextCtxTime > nowT + 0.005;
        let when, off = 0;
        if (hasChain && Math.abs(targetWhen - aNextCtxTime) <= 0.035) {
          when = aNextCtxTime;
        } else if (hasChain && targetWhen > aNextCtxTime + 0.035) {
          when = Math.max(nowT + 0.02, targetWhen);
        } else if (!hasChain && targetWhen > nowT + 1.5) {
          when = nowT + 0.03;
          mediaBase = pts;
          clockSrc = 'ac';
          clockAnchor = when;
        } else if (!hasChain && targetWhen >= nowT + 0.01) {
          when = targetWhen;
        } else if (!hasChain && targetWhen < nowT - 0.5 && (!vFrames.length || pts >= vFrames[0].ptsSec - 0.5)) {
          when = nowT + 0.03;
          mediaBase = pts;
          clockSrc = 'ac';
          clockAnchor = when;
        } else {
          const playAt = hasChain ? aNextCtxTime : (nowT + 0.02);
          off = (playAt - targetWhen) * rate;
          if (off >= dur - 0.02) continue;
          when = playAt;
        }
        startAudioNode(abuf, pts, when, off);
      }
    }

    function flushAudioBatch(force) {
      if (!actx || !aBatch.length) return;
      const minDur = aDecodedCount === 0 ? 0.35 : 1.2;
      if (!force && aBatchDur < minDur) return;
      const chunks = aBatch;
      const total = chunks.reduce((s, x) => s + x.length, 0);
      const merged = new Uint8Array(total);
      let off = 0;
      for (const c of chunks) { merged.set(c, off); off += c.length; }
      const batchPts = aBatchFirstPts;
      const batchDur = aBatchDur;
      aBatch = [];
      aBatchDur = 0;
      aDecodedCount++;
      aDecoding = aDecoding.then(async () => {
        if (destroyed) return;
        let abuf;
        try {
          abuf = await actx.decodeAudioData(merged.buffer.slice(0));
        } catch (_) {
          // Fallback if audio decode fails on a chunk
          return;
        }
        if (destroyed) return;
        aBufferedEnd = Math.max(aBufferedEnd, batchPts + (abuf.duration || batchDur));
        aPending.push({ abuf, pts: batchPts });
        if (!actx || actx.state !== 'running') {
          if (started) {
            const mt = mediaTime();
            while (aPending.length && aPending[0].pts + aPending[0].abuf.duration < mt - 0.1) aPending.shift();
          }
          while (aPending.length > 16) aPending.shift();
        }
        schedulePendingAudio();
        if (!paused && actx && actx.state === 'suspended' && !acResuming) resumeAudioCtx();
      });
    }

    function checkFreezeOrUnderrun() {
      if (destroyed || !started || paused || buffering || eof) return;
      if (hasAudio && aSources.length > 0) return;
      const mt = mediaTime();
      const maxBuf = hasAudio ? Math.max(vBufferedEnd, aBufferedEnd) : vBufferedEnd;
      if (mt > maxBuf + 0.6) {
        let resumePts;
        if (vFrames.length) {
          resumePts = (hasAudio && aBufferedEnd >= vFrames[0].ptsSec && aBufferedEnd <= vFrames[vFrames.length - 1].ptsSec)
            ? aBufferedEnd : vFrames[0].ptsSec;
        } else if (aPending.length) {
          resumePts = aPending[0].pts;
        } else {
          resumePts = maxBuf;
        }
        reanchorClock(resumePts);
        aNextCtxTime = 0;
        aNextMediaPts = 0;
        if (!vFrames.length && !aPending.length) {
          buffering = true;
          if (opts.onSpin) opts.onSpin(true);
        }
        wakeStream();
        return;
      }
      if (!vFrames.length && !aPending.length && mt > maxBuf + 0.15) {
        mediaBase = maxBuf;
        buffering = true;
        aNextCtxTime = 0;
        aNextMediaPts = 0;
        if (opts.onSpin) opts.onSpin(true);
        wakeStream();
      }
    }

    function maybeExitBufferingFallback() {
      if (!buffering || paused || destroyed) return;
      if (eof || ((!hasAudio || !actx || actx.state !== 'running') && vFrames.length >= 2) || vFrames.length >= 12) {
        buffering = false;
        reanchorClock(vFrames.length ? vFrames[0].ptsSec : mediaBase);
        if (opts.onSpin) opts.onSpin(false);
      }
    }

    function drainBgFrames() {
      if (destroyed || !started || paused) return;
      maybeExitBufferingFallback();
      if (buffering) return;
      checkFreezeOrUnderrun();
      if (buffering) return;
      const mt = mediaTime();
      let popped = false;
      while (vFrames.length && vFrames[0].ptsSec <= mt + 0.015) {
        lastVideoFrame = vFrames.shift();
        popped = true;
      }
      if (popped) wakeStream();
      if (!actx || actx.state !== 'running') {
        while (aPending.length && aPending[0].pts + aPending[0].abuf.duration < mt - 0.1) aPending.shift();
      }
    }

    function checkEof() {
      if (eof && !vPktQ.length && !vFrames.length && !vInFlight && !aSources.length && !aBatch.length && !aPending.length && !ended) {
        ended = true;
        paused = true;
        buffering = false;
        if (opts.onSpin) opts.onSpin(false);
        if (opts.onEnd) opts.onEnd();
      }
    }

    const myHandler = (ev) => {
      if (destroyed) return;
      const m = ev.data || {};
      if (m.seq != null && m.seq !== mySeq) return;
      if (m.type === 'opened') {
        vOpened = (m.rc === 0);
        if (!vOpened && opts.onError) opts.onError('wasm_open_' + m.rc);
        else if (vOpened) wakeStream();
      } else if (m.type === 'frame') {
        const ptsSec = m.ptsMs / 1000;
        const fr = {
          w: m.w, h: m.h, cw: m.cw, ch: m.ch, pf: m.pf, ptsSec,
          y: new Uint8Array(m.y), u: new Uint8Array(m.u), v: new Uint8Array(m.v),
        };
        // Insert sorted by PTS for B-frame order
        let pos = vFrames.length;
        while (pos > 0 && vFrames[pos - 1].ptsSec > ptsSec) pos--;
        vFrames.splice(pos, 0, fr);
        if (ptsSec > vBufferedEnd) vBufferedEnd = ptsSec;
        if (!renderedFirst) {
          renderedFirst = true;
          lastDrawnPts = ptsSec;
          renderer.draw(fr);
          if (!hasAudio && !started) startClockAt(ptsSec);
        } else if (started && !paused && isBg()) {
          drainBgFrames();
        }
        if (buffering && !paused) maybeExitBufferingFallback();
      } else if (m.type === 'pkt_done') {
        vInFlight = Math.max(0, vInFlight - 1);
        wakeStream();
      } else if (m.type === 'error') {
        if (m.fatal) resetWorker();
        if (opts.onError) opts.onError(m.msg || 'wasm_err');
      }
    };
    activeHandler = myHandler;

    worker.postMessage({ type: 'init', seq: mySeq });

    function tick() {
      if (destroyed) return;
      lastRafMs = performance.now();
      rafId = requestAnimationFrame(tick);
      if (started && !paused) {
        schedulePendingAudio();
        maybeExitBufferingFallback();
        checkFreezeOrUnderrun();
        if (!buffering) {
          const mt = mediaTime();
          let drawF = lastVideoFrame;
          lastVideoFrame = null;
          while (vFrames.length && vFrames[0].ptsSec <= mt + 0.015) {
            drawF = vFrames.shift();
          }
          if (drawF) {
            lastDrawnPts = drawF.ptsSec;
            renderer.draw(drawF);
            wakeStream();
          }
          if (opts.onTime) opts.onTime(baseOffset + mt);
          checkEof();
        }
      } else if (!started && ((!hasAudio && vFrames.length >= 2) || (eof && vFrames.length >= 1) || ((!actx || actx.state !== 'running') && vFrames.length >= 4) || vFrames.length >= 12)) {
        startClockAt(vFrames[0].ptsSec);
      }
    }
    rafId = requestAnimationFrame(tick);

    bgTimer = setInterval(() => {
      if (destroyed || !started || paused || !isBg()) return;
      schedulePendingAudio();
      drainBgFrames();
      if (!buffering) {
        const mt = mediaTime();
        if (opts.onTime) opts.onTime(baseOffset + mt);
        checkEof();
      }
    }, 250);

    function onVis() {
      if (destroyed || !started || paused) return;
      if (!document.hidden) {
        if (actx && hasAudio && actx.state === 'suspended') resumeAudioCtx();
        checkFreezeOrUnderrun();
        schedulePendingAudio();
        maybeExitBufferingFallback();
        if (!buffering) {
          const mt = mediaTime();
          let drawF = lastVideoFrame;
          lastVideoFrame = null;
          while (vFrames.length && vFrames[0].ptsSec <= mt + 0.015) {
            drawF = vFrames.shift();
          }
          if (drawF) {
            lastDrawnPts = drawF.ptsSec;
            renderer.draw(drawF);
          }
          wakeStream();
        }
      } else {
        drainBgFrames();
      }
    }
    document.addEventListener('visibilitychange', onVis);

    async function runStream() {
      try {
        const r = await fetch(opts.url, { signal: ac.signal });
        if (!r.ok || !r.body) {
          eof = true;
          if (opts.onError) opts.onError('stream_http_' + r.status);
          return;
        }
        const xs = parseFloat(r.headers.get('X-Video-Start'));
        if (isFinite(xs) && xs >= 0) {
          baseOffset = xs;
          if (opts.onReadyOffset) opts.onReadyOffset(xs);
        }
        const reader = r.body.getReader();
        let buf = new Uint8Array(262144);
        let bufOff = 0;
        let bufLen = 0;
        let pendingMoof = null;
        let moofStartInBuf = 0;

        const compactBuf = () => {
          if (bufOff > 0) {
            if (bufLen > bufOff) buf.copyWithin(0, bufOff, bufLen);
            if (pendingMoof) moofStartInBuf -= bufOff;
            bufLen -= bufOff;
            bufOff = 0;
          }
        };
        const append = (chunk) => {
          const need = chunk.length;
          const avail = bufLen - bufOff;
          if (avail + need > buf.length) {
            let ncap = buf.length || 262144;
            while (ncap < avail + need) ncap *= 2;
            const nb = new Uint8Array(ncap);
            if (avail > 0) nb.set(buf.subarray(bufOff, bufLen), 0);
            if (pendingMoof) moofStartInBuf -= bufOff;
            buf = nb;
            bufOff = 0;
            bufLen = avail;
          } else if (bufLen + need > buf.length) {
            compactBuf();
          }
          buf.set(chunk, bufLen);
          bufLen += need;
        };

        const waitReadBackpressure = async () => {
          const maxPktQ = isHd() ? 120 : 240;
          const maxPktBytes = isHd() ? 32 * 1024 * 1024 : 16 * 1024 * 1024;
          while (!destroyed && !ac.signal.aborted &&
                 (vPktQ.length >= maxPktQ || vPktBytes >= maxPktBytes ||
                  (started && !buffering && vBufferedEnd - mediaTime() > 6 && vPktQ.length >= 48 && (!hasAudio || aBufferedEnd - mediaTime() > 6)))) {
            await new Promise((res) => { streamWake = res; setTimeout(res, 100); });
          }
        };

        while (!destroyed && !ac.signal.aborted) {
          // Backpressure on encoded packet lookahead so memory stays bounded while keeping reader streaming
          await waitReadBackpressure();
          if (destroyed || ac.signal.aborted) break;

          const { done, value } = await reader.read();
          if (done) {
            eof = true;
            flushAudioBatch(true);
            pumpVideoWorker();
            maybeExitBufferingFallback();
            if (opts.onSpin && !vPktQ.length) opts.onSpin(false);
            break;
          }
          if (value && value.byteLength) append(value);

          // Parse complete top-level MP4 boxes
          let pos = bufOff;
          while (!destroyed && !ac.signal.aborted && pos + 8 <= bufLen) {
            let sz = u32(buf, pos);
            const type = fcc(buf, pos + 4);
            let hdr = 8;
            if (sz === 1) {
              if (pos + 16 > bufLen) break;
              sz = u64(buf, pos + 8); hdr = 16;
            } else if (sz === 0) break;
            if (pos + sz > bufLen) break;

            const bs = pos + hdr, be = pos + sz;
            if (type === 'moov') {
              const info = parseMoov(buf, bs, be);
              defaults = info.defaults;
              Object.values(info.tracks).forEach((tk) => {
                if (tk.handler === 'vide' && !vTrack) vTrack = tk;
                if (tk.handler === 'soun' && !aTrack) aTrack = tk;
              });
              if (!aTrack) hasAudio = false;
              else if (aTrack.aacCfg) aCfg = aTrack.aacCfg;
              aStartCut = (vTrack && aTrack && (vTrack.startPresSec || 0) > (aTrack.startPresSec || 0) + 0.04)
                ? (vTrack.startPresSec - 0.005) : -1;
              if (vTrack) {
                worker.postMessage({
                  type: 'open',
                  seq: mySeq,
                  codecId: vCodecId,
                  width: vTrack.w || opts.width || 0,
                  height: vTrack.h || opts.height || 0,
                  extra: vTrack.extra ? vTrack.extra.buffer.slice(0) : null,
                });
              }
            } else if (type === 'moof') {
              pendingMoof = parseMoof(buf, bs, be, defaults);
              moofStartInBuf = pos;
            } else if (type === 'mdat' && pendingMoof) {
              let skipMoof = false;
              if (!vSawKey && vTrack) {
                let firstKeyPtsSec = -1;
                for (const tf of pendingMoof) {
                  if (tf.tid !== vTrack.id) continue;
                  const ts = vTrack.timescale || 1000;
                  const shift = vTrack.editShiftSec || 0;
                  let so = tf.dataOff ? (moofStartInBuf + tf.dataOff) : bs;
                  if (so < bs || so > be) so = bs;
                  for (const s of tf.samples) {
                    if (so + s.size > be) break;
                    const sampleBytes = buf.subarray(so, so + s.size);
                    so += s.size;
                    if (isVc1KeyPacket(sampleBytes, s.flags)) {
                      firstKeyPtsSec = s.pts / ts + shift;
                      break;
                    }
                  }
                  if (firstKeyPtsSec >= 0) break;
                }
                if (firstKeyPtsSec >= 0) {
                  aStartCut = Math.max(aStartCut, firstKeyPtsSec - 0.005);
                } else {
                  vPreKeyMoofs++;
                  if (vPreKeyMoofs <= 4) skipMoof = true;
                  else vSawKey = true;
                }
              }
              if (!skipMoof) {
                // 2-pass demux: ALL audio trafs before video trafs, zero awaits inside mdat
                for (let pass = 0; pass < 2; pass++) {
                  const want = pass === 0 ? 'soun' : 'vide';
                  for (const tf of pendingMoof) {
                    const tk = (vTrack && tf.tid === vTrack.id) ? vTrack : (aTrack && tf.tid === aTrack.id) ? aTrack : null;
                    if (!tk || tk.handler !== want) continue;
                    const ts = tk.timescale || 1000;
                    const shift = tk.editShiftSec || 0;
                    let so = tf.dataOff ? (moofStartInBuf + tf.dataOff) : bs;
                    if (so < bs || so > be) so = bs;
                    for (const s of tf.samples) {
                      if (destroyed || ac.signal.aborted) break;
                      if (so + s.size > be) break;
                      const sampleBytes = buf.subarray(so, so + s.size);
                      const ptsSec = s.pts / ts + shift;
                      const durSec = s.dur / ts;
                      so += s.size;
                      if (want === 'soun' && actx && hasAudio) {
                        const effDur = durSec > 0 ? durSec : (1024 / (SR_TBL[aCfg.srIdx] || 48000));
                        if (aStartCut >= 0 && ptsSec + effDur <= aStartCut) continue;
                        const adts = makeAdtsHeader(sampleBytes.length, aCfg);
                        const pkt = new Uint8Array(7 + sampleBytes.length);
                        pkt.set(adts, 0);
                        pkt.set(sampleBytes, 7);
                        if (!aBatch.length) aBatchFirstPts = ptsSec;
                        aBatch.push(pkt);
                        aBatchDur += effDur;
                        flushAudioBatch(false);
                      } else if (want === 'vide') {
                        if (!vSawKey) {
                          if (!isVc1KeyPacket(sampleBytes, s.flags)) continue;
                          vSawKey = true;
                        }
                        const cp = sampleBytes.slice(0);
                        vPktQ.push({ buf: cp.buffer, ptsMs: ptsSec * 1000, size: cp.byteLength });
                        vPktBytes += cp.byteLength;
                        if (ptsSec > vPktLastPts) vPktLastPts = ptsSec;
                      }
                    }
                  }
                }
              }
              pendingMoof = null;
              if (!skipMoof) pumpVideoWorker();
            }
            pos += sz;
          }
          bufOff = pos;
          if (bufOff >= bufLen) {
            if (pendingMoof) moofStartInBuf -= bufOff;
            bufOff = 0;
            bufLen = 0;
          }
        }
      } catch (_) {
        if (!destroyed && opts.onSpin) opts.onSpin(false);
      }
    }

    if (opts.onSpin) opts.onSpin(true);
    runStream();

    const inst = {
      play() {
        if (!paused) return;
        paused = false;
        if (actx && hasAudio) {
          if (aSources.length === 0) {
            aNextCtxTime = 0;
            aNextMediaPts = 0;
          }
          if (actx.state === 'running') {
            reanchorClock(mediaBase);
            schedulePendingAudio();
          } else {
            clockSrc = 'ac';
            clockAnchor = actx.currentTime;
            resumeAudioCtx();
          }
        } else {
          reanchorClock(mediaBase);
        }
        wakeStream();
        if (opts.onPlay) opts.onPlay();
      },
      pause() {
        if (paused) return;
        mediaBase = mediaTime();
        paused = true;
        if (actx && actx.state === 'running') actx.suspend().catch(() => {});
        if (opts.onPause) opts.onPause();
      },
      isPaused: () => paused,
      currentTime: () => baseOffset + mediaTime(),
      bufferedEnd: () => baseOffset + Math.max(vBufferedEnd, vPktLastPts, aBufferedEnd),
      setVolume(v) { volume = Math.max(0, Math.min(1, v)); syncAudioGain(); },
      setMuted(m) { muted = !!m; syncAudioGain(); },
      setRate(r) {
        const nr = r || 1;
        if (nr === rate) return;
        const curMt = started ? mediaTime() : 0;
        rate = nr;
        if (started && !paused && !buffering) reanchorClock(curMt);
        if (aSources.length) {
          const requeue = aSources
            .filter((e) => e.pts + e.dur > curMt + 0.01)
            .map((e) => ({ abuf: e.abuf, pts: e.pts }));
          stopAllAudioSources();
          aPending = requeue.concat(aPending);
          schedulePendingAudio();
        }
      },
      stats() {
        return {
          mt: started ? mediaTime() : 0,
          vPts: lastDrawnPts,
          aPts: aNextMediaPts,
          aSrcs: aSources.length,
          vQ: vFrames.length,
          buf: buffering,
          paused,
        };
      },
      destroy() {
        destroyed = true;
        cancelAnimationFrame(rafId);
        clearInterval(bgTimer);
        document.removeEventListener('visibilitychange', onVis);
        try { ac.abort(); } catch (_) {}
        wakeStream();
        stopAllAudioSources();
        aPending = [];
        vFrames = [];
        vPktQ = [];
        vPktBytes = 0;
        lastVideoFrame = null;
        if (activeHandler === myHandler) activeHandler = null;
        if (actx) { try { actx.close(); } catch (_) {} actx = null; }
        try { if (sharedWorker === worker) worker.postMessage({ type: 'flush', seq: mySeq }); } catch (_) {}
        renderer.clear();
        if (activeInst === inst) activeInst = null;
      },
    };
    activeInst = inst;
    return inst;
  }

  return { create, _active: () => activeInst };
})();
