/*
 * KorraKdbx — Zero-knowledge KeePass KDBX 3.1 / 4.x crypto engine & TOTP
 * Runs 100% client-side in the browser (Argon2d, Argon2id, AES-KDF, AES-256-CBC,
 * ChaCha20, Salsa20, HMAC-SHA256, Gzip, RFC 6238 TOTP, CSPRNG generator).
 * Copyright (c) 2026 Ruslan K. (MIT License)
 */
(function (root) {
  'use strict';

  const SIG1 = 0x9AA2D903;
  const SIG2 = 0xB54BFB67;

  const CIPHER_AES256 = '31c1f2e6bf714350be5805216afc5aff';
  const CIPHER_CHACHA20 = 'd6038a2b8b6f4cb5a524339a31dbb59a';
  const KDF_AES = 'c9d9f39a628a4460bf740d08c18a4fea';
  const KDF_ARGON2D = 'ef636ddf8c29444b91f7a9a403e30a0c';
  const KDF_ARGON2ID = '9e298b1956db4773b23dfc3ec6f0a1e6';

  const te = new TextEncoder();
  const td = new TextDecoder('utf-8');

  function hex(u8) {
    let s = '';
    for (let i = 0; i < u8.length; i++) s += u8[i].toString(16).padStart(2, '0');
    return s;
  }
  function unhex(s) {
    const out = new Uint8Array(s.length / 2);
    for (let i = 0; i < out.length; i++) out[i] = parseInt(s.slice(i * 2, i * 2 + 2), 16);
    return out;
  }
  function concat(...arrs) {
    let len = 0;
    for (const a of arrs) len += a.length;
    const out = new Uint8Array(len);
    let o = 0;
    for (const a of arrs) { out.set(a, o); o += a.length; }
    return out;
  }
  function eqBytes(a, b) {
    if (a.length !== b.length) return false;
    let d = 0;
    for (let i = 0; i < a.length; i++) d |= a[i] ^ b[i];
    return d === 0;
  }
  function randBytes(n) {
    const b = new Uint8Array(n);
    crypto.getRandomValues(b);
    return b;
  }
  function b64enc(u8) {
    let s = '';
    for (let i = 0; i < u8.length; i++) s += String.fromCharCode(u8[i]);
    return btoa(s);
  }
  function b64dec(s) {
    const bin = atob(s.replace(/\s+/g, ''));
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }
  function u32le(v) {
    const b = new Uint8Array(4);
    new DataView(b.buffer).setUint32(0, v >>> 0, true);
    return b;
  }
  function u64le(v) {
    const b = new Uint8Array(8);
    const dv = new DataView(b.buffer);
    dv.setUint32(0, v >>> 0, true);
    dv.setUint32(4, Math.floor(v / 0x100000000) >>> 0, true);
    return b;
  }
  function readU64le(u8, off) {
    const dv = new DataView(u8.buffer, u8.byteOffset + off, 8);
    return dv.getUint32(0, true) + dv.getUint32(4, true) * 0x100000000;
  }

  function requireSubtle() {
    if (!crypto || !crypto.subtle) {
      throw new Error('WebCrypto requires HTTPS (open KorraOS via https://korraos.local/)');
    }
    return crypto.subtle;
  }

  async function sha256(u8) {
    return new Uint8Array(await requireSubtle().digest('SHA-256', u8));
  }
  async function sha512(u8) {
    return new Uint8Array(await requireSubtle().digest('SHA-512', u8));
  }
  async function hmacSha256(key, data) {
    const subtle = requireSubtle();
    const k = await subtle.importKey('raw', key, { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
    return new Uint8Array(await subtle.sign('HMAC', k, data));
  }
  async function aesCbcDecrypt(key, iv, ct) {
    const subtle = requireSubtle();
    const k = await subtle.importKey('raw', key, { name: 'AES-CBC' }, false, ['decrypt']);
    return new Uint8Array(await subtle.decrypt({ name: 'AES-CBC', iv }, k, ct));
  }
  async function aesCbcEncrypt(key, iv, pt) {
    const subtle = requireSubtle();
    const k = await subtle.importKey('raw', key, { name: 'AES-CBC' }, false, ['encrypt']);
    return new Uint8Array(await subtle.encrypt({ name: 'AES-CBC', iv }, k, pt));
  }

  /* ---- Gzip (native CompressionStream / DecompressionStream) ---- */
  async function gunzip(u8) {
    const ds = new DecompressionStream('gzip');
    const w = ds.writable.getWriter();
    w.write(u8); w.close();
    const r = ds.readable.getReader();
    const chunks = [];
    for (;;) {
      const { value, done } = await r.read();
      if (done) break;
      chunks.push(value);
    }
    return concat(...chunks);
  }
  async function gzip(u8) {
    const cs = new CompressionStream('gzip');
    const w = cs.writable.getWriter();
    w.write(u8); w.close();
    const r = cs.readable.getReader();
    const chunks = [];
    for (;;) {
      const { value, done } = await r.read();
      if (done) break;
      chunks.push(value);
    }
    return concat(...chunks);
  }

  /* ---- Pure-JS AES-256-ECB (for AES-KDF) ---- */
  const AES_SBOX = new Uint8Array([
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
  ]);
  const AES_RCON = [0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36];

  function aes256ExpandKey(key) {
    const rk = new Uint8Array(240);
    rk.set(key);
    let i = 32, rcon = 0;
    const t = new Uint8Array(4);
    while (i < 240) {
      t[0] = rk[i - 4]; t[1] = rk[i - 3]; t[2] = rk[i - 2]; t[3] = rk[i - 1];
      if (i % 32 === 0) {
        const tmp = AES_SBOX[t[0]];
        t[0] = AES_SBOX[t[1]] ^ AES_RCON[rcon++];
        t[1] = AES_SBOX[t[2]];
        t[2] = AES_SBOX[t[3]];
        t[3] = tmp;
      } else if (i % 32 === 16) {
        t[0] = AES_SBOX[t[0]]; t[1] = AES_SBOX[t[1]];
        t[2] = AES_SBOX[t[2]]; t[3] = AES_SBOX[t[3]];
      }
      for (let j = 0; j < 4; j++, i++) rk[i] = rk[i - 32] ^ t[j];
    }
    return rk;
  }
  function aes256EncryptBlock(rk, s) {
    const xtime = (x) => ((x << 1) ^ ((x & 0x80) ? 0x1b : 0)) & 0xff;
    for (let i = 0; i < 16; i++) s[i] ^= rk[i];
    for (let r = 1; r <= 14; r++) {
      for (let i = 0; i < 16; i++) s[i] = AES_SBOX[s[i]];
      let t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
      t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
      t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
      if (r < 14) {
        for (let c = 0; c < 16; c += 4) {
          const a0 = s[c], a1 = s[c + 1], a2 = s[c + 2], a3 = s[c + 3];
          const xr = a0 ^ a1 ^ a2 ^ a3;
          s[c]     ^= xr ^ xtime(a0 ^ a1);
          s[c + 1] ^= xr ^ xtime(a1 ^ a2);
          s[c + 2] ^= xr ^ xtime(a2 ^ a3);
          s[c + 3] ^= xr ^ xtime(a3 ^ a0);
        }
      }
      const ro = r * 16;
      for (let i = 0; i < 16; i++) s[i] ^= rk[ro + i];
    }
  }
  async function aesKdf(compKey, seed, rounds) {
    const rk = aes256ExpandKey(seed);
    const lo = compKey.slice(0, 16), hi = compKey.slice(16, 32);
    for (let i = 0; i < rounds; i++) {
      aes256EncryptBlock(rk, lo);
      aes256EncryptBlock(rk, hi);
    }
    return sha256(concat(lo, hi));
  }

  /* ---- ChaCha20 (RFC 7539) & Salsa20 (for KDBX streams & cipher) ---- */
  function rotl32(v, n) { return ((v << n) | (v >>> (32 - n))) >>> 0; }

  class ChaCha20Stream {
    constructor(key32, nonce12, counter = 0) {
      this.s = new Uint32Array(16);
      const kv = new DataView(key32.buffer, key32.byteOffset, 32);
      const nv = new DataView(nonce12.buffer, nonce12.byteOffset, 12);
      this.s[0] = 0x61707865; this.s[1] = 0x3320646e; this.s[2] = 0x79622d32; this.s[3] = 0x6b206574;
      for (let i = 0; i < 8; i++) this.s[4 + i] = kv.getUint32(i * 4, true);
      this.s[12] = counter >>> 0;
      this.s[13] = nv.getUint32(0, true);
      this.s[14] = nv.getUint32(4, true);
      this.s[15] = nv.getUint32(8, true);
      this.block = new Uint8Array(64);
      this.pos = 64;
    }
    _next() {
      const x = new Uint32Array(this.s);
      const qr = (a, b, c, d) => {
        x[a] = (x[a] + x[b]) >>> 0; x[d] = rotl32(x[d] ^ x[a], 16);
        x[c] = (x[c] + x[d]) >>> 0; x[b] = rotl32(x[b] ^ x[c], 12);
        x[a] = (x[a] + x[b]) >>> 0; x[d] = rotl32(x[d] ^ x[a], 8);
        x[c] = (x[c] + x[d]) >>> 0; x[b] = rotl32(x[b] ^ x[c], 7);
      };
      for (let i = 0; i < 10; i++) {
        qr(0,4,8,12); qr(1,5,9,13); qr(2,6,10,14); qr(3,7,11,15);
        qr(0,5,10,15); qr(1,6,11,12); qr(2,7,8,13); qr(3,4,9,14);
      }
      const dv = new DataView(this.block.buffer);
      for (let i = 0; i < 16; i++) dv.setUint32(i * 4, (x[i] + this.s[i]) >>> 0, true);
      this.s[12] = (this.s[12] + 1) >>> 0;
      this.pos = 0;
    }
    xor(data) {
      const out = new Uint8Array(data.length);
      for (let i = 0; i < data.length; i++) {
        if (this.pos >= 64) this._next();
        out[i] = data[i] ^ this.block[this.pos++];
      }
      return out;
    }
  }

  class Salsa20Stream {
    constructor(key32, nonce8) {
      this.s = new Uint32Array(16);
      const kv = new DataView(key32.buffer, key32.byteOffset, 32);
      const nv = new DataView(nonce8.buffer, nonce8.byteOffset, 8);
      this.s[0] = 0x61707865; this.s[5] = 0x3320646e; this.s[10] = 0x79622d32; this.s[15] = 0x6b206574;
      this.s[1] = kv.getUint32(0, true);  this.s[2] = kv.getUint32(4, true);
      this.s[3] = kv.getUint32(8, true);  this.s[4] = kv.getUint32(12, true);
      this.s[6] = nv.getUint32(0, true);  this.s[7] = nv.getUint32(4, true);
      this.s[8] = 0; this.s[9] = 0;
      this.s[11] = kv.getUint32(16, true); this.s[12] = kv.getUint32(20, true);
      this.s[13] = kv.getUint32(24, true); this.s[14] = kv.getUint32(28, true);
      this.block = new Uint8Array(64);
      this.pos = 64;
    }
    _next() {
      const x = new Uint32Array(this.s);
      for (let i = 0; i < 10; i++) {
        x[4]  ^= rotl32((x[0] + x[12]) >>> 0, 7);  x[8]  ^= rotl32((x[4] + x[0]) >>> 0, 9);
        x[12] ^= rotl32((x[8] + x[4]) >>> 0, 13);  x[0]  ^= rotl32((x[12] + x[8]) >>> 0, 18);
        x[9]  ^= rotl32((x[5] + x[1]) >>> 0, 7);   x[13] ^= rotl32((x[9] + x[5]) >>> 0, 9);
        x[1]  ^= rotl32((x[13] + x[9]) >>> 0, 13); x[5]  ^= rotl32((x[1] + x[13]) >>> 0, 18);
        x[14] ^= rotl32((x[10] + x[6]) >>> 0, 7);  x[2]  ^= rotl32((x[14] + x[10]) >>> 0, 9);
        x[6]  ^= rotl32((x[2] + x[14]) >>> 0, 13); x[10] ^= rotl32((x[6] + x[2]) >>> 0, 18);
        x[3]  ^= rotl32((x[15] + x[11]) >>> 0, 7); x[7]  ^= rotl32((x[3] + x[15]) >>> 0, 9);
        x[11] ^= rotl32((x[7] + x[3]) >>> 0, 13);  x[15] ^= rotl32((x[11] + x[7]) >>> 0, 18);

        x[1]  ^= rotl32((x[0] + x[3]) >>> 0, 7);   x[2]  ^= rotl32((x[1] + x[0]) >>> 0, 9);
        x[3]  ^= rotl32((x[2] + x[1]) >>> 0, 13);  x[0]  ^= rotl32((x[3] + x[2]) >>> 0, 18);
        x[6]  ^= rotl32((x[5] + x[4]) >>> 0, 7);   x[7]  ^= rotl32((x[6] + x[5]) >>> 0, 9);
        x[4]  ^= rotl32((x[7] + x[6]) >>> 0, 13);  x[5]  ^= rotl32((x[4] + x[7]) >>> 0, 18);
        x[11] ^= rotl32((x[10] + x[9]) >>> 0, 7);  x[8]  ^= rotl32((x[11] + x[10]) >>> 0, 9);
        x[9]  ^= rotl32((x[8] + x[11]) >>> 0, 13); x[10] ^= rotl32((x[9] + x[8]) >>> 0, 18);
        x[12] ^= rotl32((x[15] + x[14]) >>> 0, 7); x[13] ^= rotl32((x[12] + x[15]) >>> 0, 9);
        x[14] ^= rotl32((x[13] + x[12]) >>> 0, 13);x[15] ^= rotl32((x[14] + x[13]) >>> 0, 18);
      }
      const dv = new DataView(this.block.buffer);
      for (let i = 0; i < 16; i++) dv.setUint32(i * 4, (x[i] + this.s[i]) >>> 0, true);
      this.s[8] = (this.s[8] + 1) >>> 0;
      if (this.s[8] === 0) this.s[9] = (this.s[9] + 1) >>> 0;
      this.pos = 0;
    }
    xor(data) {
      const out = new Uint8Array(data.length);
      for (let i = 0; i < data.length; i++) {
        if (this.pos >= 64) this._next();
        out[i] = data[i] ^ this.block[this.pos++];
      }
      return out;
    }
  }

  /* ---- Blake2b (RFC 7693) & Argon2d / Argon2id (RFC 9106) using 32-bit pairs ---- */
  const B2B_IV = new Uint32Array([
    0xf3bcc908, 0x6a09e667, 0x84caa73b, 0xbb67ae85,
    0xfe94f82b, 0x3c6ef372, 0x5f1d36f1, 0xa54ff53a,
    0xade682d1, 0x510e527f, 0x2b3e6c1f, 0x9b05688c,
    0xfb41bd6b, 0x1f83d9ab, 0x137e2179, 0x5be0cd19
  ]);
  const B2B_SIGMA = [
    [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15],
    [14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3],
    [11,8,12,0,5,2,15,13,10,14,3,6,7,1,9,4],
    [7,9,3,1,13,12,11,14,2,6,5,10,4,0,15,8],
    [9,0,5,7,2,4,10,15,14,1,11,12,6,8,3,13],
    [2,12,6,10,0,11,8,3,4,13,7,5,15,14,1,9],
    [12,5,1,15,14,13,4,10,0,7,6,3,9,2,8,11],
    [13,11,7,14,12,1,3,9,5,0,15,4,8,6,2,10],
    [6,15,14,9,11,3,0,8,12,2,13,7,1,4,10,5],
    [10,2,8,4,7,6,1,5,15,11,9,14,3,12,13,0],
    [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15],
    [14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3]
  ];

  function blake2b(input, outLen = 64) {
    const h = new Uint32Array(B2B_IV);
    h[0] ^= 0x01010000 ^ outLen;
    const v = new Uint32Array(32);
    const m = new Uint32Array(32);
    const block = new Uint8Array(128);
    const bdv = new DataView(block.buffer);

    const add64 = (arr, ai, blo, bhi) => {
      const l = (arr[ai] + blo) >>> 0;
      const c = l < arr[ai] ? 1 : 0;
      arr[ai] = l;
      arr[ai + 1] = (arr[ai + 1] + bhi + c) >>> 0;
    };
    const G = (a, b, c, d, x, y) => {
      a *= 2; b *= 2; c *= 2; d *= 2; x *= 2; y *= 2;
      add64(v, a, v[b], v[b + 1]); add64(v, a, m[x], m[x + 1]);
      let lo = v[d] ^ v[a], hi = v[d + 1] ^ v[a + 1];
      v[d] = hi; v[d + 1] = lo; // rotr 32
      add64(v, c, v[d], v[d + 1]);
      lo = v[b] ^ v[c]; hi = v[b + 1] ^ v[c + 1];
      v[b] = (lo >>> 24) | (hi << 8); v[b + 1] = (hi >>> 24) | (lo << 8); // rotr 24
      add64(v, a, v[b], v[b + 1]); add64(v, a, m[y], m[y + 1]);
      lo = v[d] ^ v[a]; hi = v[d + 1] ^ v[a + 1];
      v[d] = (lo >>> 16) | (hi << 16); v[d + 1] = (hi >>> 16) | (lo << 16); // rotr 16
      add64(v, c, v[d], v[d + 1]);
      lo = v[b] ^ v[c]; hi = v[b + 1] ^ v[c + 1];
      v[b] = (hi >>> 31) | (lo << 1); v[b + 1] = (lo >>> 31) | (hi << 1); // rotr 63
    };
    const compress = (tlo, thi, last) => {
      for (let i = 0; i < 16; i++) { v[i] = h[i]; v[i + 16] = B2B_IV[i]; }
      v[24] ^= tlo; v[25] ^= thi;
      if (last) { v[28] = ~v[28]; v[29] = ~v[29]; }
      for (let i = 0; i < 32; i++) m[i] = bdv.getUint32(i * 4, true);
      for (let r = 0; r < 12; r++) {
        const s = B2B_SIGMA[r];
        G(0,4,8,12, s[0],s[1]); G(1,5,9,13, s[2],s[3]);
        G(2,6,10,14, s[4],s[5]); G(3,7,11,15, s[6],s[7]);
        G(0,5,10,15, s[8],s[9]); G(1,6,11,12, s[10],s[11]);
        G(2,7,8,13, s[12],s[13]); G(3,4,9,14, s[14],s[15]);
      }
      for (let i = 0; i < 16; i++) h[i] ^= v[i] ^ v[i + 16];
    };

    const total = input.length;
    if (total === 0) {
      compress(0, 0, true);
    } else {
      let off = 0;
      while (off + 128 < total) {
        block.set(input.subarray(off, off + 128));
        off += 128;
        compress(off >>> 0, Math.floor(off / 0x100000000) >>> 0, false);
      }
      block.fill(0);
      block.set(input.subarray(off));
      compress(total >>> 0, Math.floor(total / 0x100000000) >>> 0, true);
    }
    const out = new Uint8Array(outLen);
    const odv = new DataView(out.buffer);
    for (let i = 0; i < outLen; i++) out[i] = (h[i >> 2] >>> ((i & 3) * 8)) & 0xff;
    return out;
  }

  function blake2bLong(input, outLen) {
    const inp = concat(u32le(outLen), input);
    if (outLen <= 64) return blake2b(inp, outLen);
    const out = new Uint8Array(outLen);
    let v = blake2b(inp, 64);
    out.set(v.subarray(0, 32), 0);
    let pos = 32;
    while (outLen - pos > 64) {
      v = blake2b(v, 64);
      out.set(v.subarray(0, 32), pos);
      pos += 32;
    }
    const last = blake2b(v, outLen - pos);
    out.set(last, pos);
    return out;
  }

  // Argon2 (RFC 9106): type 0 = Argon2d, type 2 = Argon2id
  function argon2(pwd, salt, { type = 2, t = 2, mKiB = 16384, p = 1, version = 0x13, tagLen = 32, secret = new Uint8Array(0), ad = new Uint8Array(0) }) {
    const h0 = blake2b(concat(
      u32le(p), u32le(tagLen), u32le(mKiB), u32le(t), u32le(version), u32le(type),
      u32le(pwd.length), pwd,
      u32le(salt.length), salt,
      u32le(secret.length), secret,
      u32le(ad.length), ad
    ), 64);

    let mPrime = Math.max(8 * p, mKiB);
    mPrime = Math.floor(mPrime / (4 * p)) * (4 * p);
    const q = mPrime / p;
    const segLen = q / 4;

    // Flat memory: mPrime blocks * 256 uint32s (1024 bytes per block)
    const mem = new Uint32Array(mPrime * 256);
    for (let lane = 0; lane < p; lane++) {
      const b0 = blake2bLong(concat(h0, u32le(0), u32le(lane)), 1024);
      const b1 = blake2bLong(concat(h0, u32le(1), u32le(lane)), 1024);
      const dv0 = new DataView(b0.buffer), dv1 = new DataView(b1.buffer);
      const o0 = (lane * q) * 256, o1 = (lane * q + 1) * 256;
      for (let i = 0; i < 256; i++) {
        mem[o0 + i] = dv0.getUint32(i * 4, true);
        mem[o1 + i] = dv1.getUint32(i * 4, true);
      }
    }

    const R = new Uint32Array(256);
    const Z = new Uint32Array(256);
    const zeroBlk = new Uint32Array(256);
    const addrIn = new Uint32Array(256);
    const addrTmp = new Uint32Array(256);
    const addrOut = new Uint32Array(256);

    // 64-bit fBlaMka: a + b + 2 * lo32(a) * lo32(b)
    const fBla = (buf, ai, bi) => {
      const alo = buf[ai], ahi = buf[ai + 1];
      const blo = buf[bi], bhi = buf[bi + 1];
      // Exact 64-bit product of two 32-bit unsigned ints alo * blo
      const aL = alo & 0xffff, aH = alo >>> 16;
      const bL = blo & 0xffff, bH = blo >>> 16;
      const ll = aL * bL;
      const lh = aL * bH;
      const hl = aH * bL;
      const hh = aH * bH;
      const mid = (ll >>> 16) + (lh & 0xffff) + (hl & 0xffff);
      const plo = ((mid << 16) | (ll & 0xffff)) >>> 0;
      const phi = (hh + (lh >>> 16) + (hl >>> 16) + (mid >>> 16)) >>> 0;
      // 2 * prod
      const mlo = (plo << 1) >>> 0;
      const mhi = ((phi << 1) | (plo >>> 31)) >>> 0;
      // sum = a + b + 2*prod
      let s1 = (alo + blo) >>> 0;
      let c1 = s1 < alo ? 1 : 0;
      let s2 = (s1 + mlo) >>> 0;
      let c2 = s2 < s1 ? 1 : 0;
      buf[ai] = s2;
      buf[ai + 1] = (ahi + bhi + mhi + c1 + c2) >>> 0;
    };

    const gb = (buf, a, b, c, d) => {
      fBla(buf, a, b);
      let lo = buf[d] ^ buf[a], hi = buf[d + 1] ^ buf[a + 1];
      buf[d] = hi; buf[d + 1] = lo; // rotr 32
      fBla(buf, c, d);
      lo = buf[b] ^ buf[c]; hi = buf[b + 1] ^ buf[c + 1];
      buf[b] = (lo >>> 24) | (hi << 8); buf[b + 1] = (hi >>> 24) | (lo << 8); // rotr 24
      fBla(buf, a, b);
      lo = buf[d] ^ buf[a]; hi = buf[d + 1] ^ buf[a + 1];
      buf[d] = (lo >>> 16) | (hi << 16); buf[d + 1] = (hi >>> 16) | (lo << 16); // rotr 16
      fBla(buf, c, d);
      lo = buf[b] ^ buf[c]; hi = buf[b + 1] ^ buf[c + 1];
      buf[b] = (hi >>> 31) | (lo << 1); buf[b + 1] = (lo >>> 31) | (hi << 1); // rotr 63
    };

    const permP = (buf, v0,v1,v2,v3,v4,v5,v6,v7,v8,v9,v10,v11,v12,v13,v14,v15) => {
      gb(buf, v0,v4,v8,v12);  gb(buf, v1,v5,v9,v13);
      gb(buf, v2,v6,v10,v14); gb(buf, v3,v7,v11,v15);
      gb(buf, v0,v5,v10,v15); gb(buf, v1,v6,v11,v12);
      gb(buf, v2,v7,v8,v13);  gb(buf, v3,v4,v9,v14);
    };

    const fillBlock = (prevBuf, prevOff, refBuf, refOff, dstBuf, dstOff, withXor) => {
      for (let i = 0; i < 256; i++) {
        const x = prevBuf[prevOff + i] ^ refBuf[refOff + i];
        R[i] = x; Z[i] = x;
      }
      // Row-wise P (8 rows of 16 64-bit words = 32 uint32s each)
      for (let r = 0; r < 8; r++) {
        const o = r * 32;
        permP(Z, o,o+2,o+4,o+6,o+8,o+10,o+12,o+14,o+16,o+18,o+20,o+22,o+24,o+26,o+28,o+30);
      }
      // Column-wise P (8 cols of 2*8 = 16 64-bit words)
      for (let c = 0; c < 8; c++) {
        const o = c * 4;
        permP(Z,
          o, o+2, o+32, o+34, o+64, o+66, o+96, o+98,
          o+128, o+130, o+160, o+162, o+192, o+194, o+224, o+226);
      }
      if (withXor) {
        for (let i = 0; i < 256; i++) dstBuf[dstOff + i] ^= R[i] ^ Z[i];
      } else {
        for (let i = 0; i < 256; i++) dstBuf[dstOff + i] = R[i] ^ Z[i];
      }
    };

    for (let pass = 0; pass < t; pass++) {
      for (let slice = 0; slice < 4; slice++) {
        for (let lane = 0; lane < p; lane++) {
          const dataIndep = (type === 1) || (type === 2 && pass === 0 && slice < 2);
          let addrCnt = 0;
          if (dataIndep) {
            addrIn.fill(0);
            addrIn[0] = pass; addrIn[2] = lane; addrIn[4] = slice;
            addrIn[6] = mPrime; addrIn[8] = t; addrIn[10] = type;
          }
          const startIdx = (pass === 0 && slice === 0) ? 2 : 0;
          for (let idx = startIdx; idx < segLen; idx++) {
            const curCol = slice * segLen + idx;
            const prevCol = curCol === 0 ? q - 1 : curCol - 1;
            const prevOff = (lane * q + prevCol) * 256;
            const curOff = (lane * q + curCol) * 256;
            let j1, j2;
            if (dataIndep) {
              if (idx % 128 === 0 || (startIdx === 2 && idx === 2)) {
                addrCnt = Math.floor(idx / 128) + 1;
                addrIn[12] = addrCnt;
                fillBlock(zeroBlk, 0, addrIn, 0, addrTmp, 0, false);
                fillBlock(zeroBlk, 0, addrTmp, 0, addrOut, 0, false);
              }
              j1 = addrOut[(idx % 128) * 2];
              j2 = addrOut[(idx % 128) * 2 + 1];
            } else {
              j1 = mem[prevOff];
              j2 = mem[prevOff + 1];
            }
            let refLane = (pass === 0 && slice === 0) ? lane : (j2 % p);
            let refArea;
            if (pass === 0) {
              if (slice === 0) refArea = idx - 1;
              else if (refLane === lane) refArea = slice * segLen + idx - 1;
              else refArea = slice * segLen - (idx === 0 ? 1 : 0);
            } else {
              if (refLane === lane) refArea = q - segLen + idx - 1;
              else refArea = q - segLen - (idx === 0 ? 1 : 0);
            }
            // RFC 9106 mapping: x = j1^2 / 2^32, y = (refArea * x) / 2^32
            const x = Math.floor((j1 * j1) / 4294967296);
            const y = Math.floor((refArea * x) / 4294967296);
            const relPos = refArea - 1 - y;
            const startPos = (pass !== 0 && slice !== 3) ? (slice + 1) * segLen : 0;
            const refCol = (startPos + relPos) % q;
            const refOff = (refLane * q + refCol) * 256;
            fillBlock(mem, prevOff, mem, refOff, mem, curOff, pass !== 0 && version === 0x13);
          }
        }
      }
    }

    const fin = new Uint32Array(256);
    for (let lane = 0; lane < p; lane++) {
      const off = (lane * q + q - 1) * 256;
      for (let i = 0; i < 256; i++) fin[i] ^= mem[off + i];
    }
    const finBytes = new Uint8Array(1024);
    const fdv = new DataView(finBytes.buffer);
    for (let i = 0; i < 256; i++) fdv.setUint32(i * 4, fin[i], true);
    return blake2bLong(finBytes, tagLen);
  }

  /* ---- Keyfile & Composite Key ---- */
  async function parseKeyFile(bytes) {
    if (!bytes || bytes.length === 0) return null;
    if (bytes.length === 32) return bytes;
    const txt = td.decode(bytes).trim();
    if (bytes.length === 64 && /^[0-9a-fA-F]{64}$/.test(txt)) return unhex(txt);
    if (txt.startsWith('<?xml') || txt.includes('<KeyFile')) {
      const mData = txt.match(/<Data[^>]*>([\s\S]*?)<\/Data>/i);
      if (mData) {
        const inner = mData[1].replace(/\s+/g, '');
        if (/^[0-9a-fA-F]{64}$/.test(inner)) return unhex(inner);
        return b64dec(inner);
      }
    }
    return sha256(bytes);
  }

  async function makeCompositeKey(password, keyFileBytes) {
    const parts = [];
    if (password !== null && password !== undefined && (password.length > 0 || !keyFileBytes)) {
      parts.push(await sha256(te.encode(password)));
    }
    if (keyFileBytes && keyFileBytes.length > 0) {
      parts.push(await parseKeyFile(keyFileBytes));
    }
    return sha256(concat(...parts));
  }

  /* ---- KDBX VariantDictionary (v4 KDF params) ---- */
  function parseVariantDict(u8) {
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    let pos = 2; // skip version uint16
    const out = {};
    while (pos < u8.length) {
      const type = u8[pos++];
      if (type === 0) break;
      const klen = dv.getUint32(pos, true); pos += 4;
      const key = td.decode(u8.subarray(pos, pos + klen)); pos += klen;
      const vlen = dv.getUint32(pos, true); pos += 4;
      const raw = u8.subarray(pos, pos + vlen); pos += vlen;
      if (type === 0x04) out[key] = new DataView(raw.buffer, raw.byteOffset, 4).getUint32(0, true);
      else if (type === 0x05) out[key] = readU64le(raw, 0);
      else if (type === 0x08) out[key] = raw[0] !== 0;
      else if (type === 0x0C) out[key] = new DataView(raw.buffer, raw.byteOffset, 4).getInt32(0, true);
      else if (type === 0x0D) out[key] = readU64le(raw, 0);
      else if (type === 0x18) out[key] = td.decode(raw);
      else out[key] = new Uint8Array(raw);
    }
    return out;
  }

  function writeVariantDict(entries) {
    const parts = [new Uint8Array([0x00, 0x01])]; // version 1.0
    for (const [type, key, val] of entries) {
      const kb = te.encode(key);
      let vb;
      if (type === 0x04) vb = u32le(val);
      else if (type === 0x05) vb = u64le(val);
      else vb = val;
      parts.push(new Uint8Array([type]), u32le(kb.length), kb, u32le(vb.length), vb);
    }
    parts.push(new Uint8Array([0x00]));
    return concat(...parts);
  }

  /* ---- XML parsing & serialization (works in both browser DOMParser & Node tests) ---- */
  function xmlEsc(s) {
    return String(s == null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;');
  }
  function xmlUnesc(s) {
    return String(s || '')
      .replace(/&lt;/g, '<').replace(/&gt;/g, '>')
      .replace(/&quot;/g, '"').replace(/&apos;/g, "'").replace(/&amp;/g, '&');
  }

  function decryptXmlProtected(xmlStr, streamCipher) {
    if (!streamCipher) return xmlStr;
    return xmlStr.replace(/<Value\b([^>]*)\bProtected="True"([^>]*?)(?:\/>|>([\s\S]*?)<\/Value>)/gi, (m, a, b, inner) => {
      if (inner === undefined) return m;
      if (!inner.trim()) return `<Value${a}Protected="True"${b}></Value>`;
      const plain = streamCipher.xor(b64dec(inner.trim()));
      return `<Value${a}Protected="True"${b}>${xmlEsc(td.decode(plain))}</Value>`;
    });
  }

  function encryptXmlProtected(xmlStr, streamCipher) {
    if (!streamCipher) return xmlStr;
    return xmlStr.replace(/<Value\b([^>]*)\bProtected="True"([^>]*?)(?:\/>|>([\s\S]*?)<\/Value>)/gi, (m, a, b, inner) => {
      if (inner === undefined) return m;
      const plain = te.encode(xmlUnesc(inner));
      const enc = b64enc(streamCipher.xor(plain));
      return `<Value${a}Protected="True"${b}>${enc}</Value>`;
    });
  }

  function parseKdbxXml(xmlStr) {
    // Lightweight recursive parser for KeePass XML <Meta> and <Root><Group>...</Group></Root>
    const tagVal = (chunk, tag) => {
      const m = chunk.match(new RegExp(`<${tag}(?:\\s[^>]*)?>([\\s\\S]*?)<\\/${tag}>`));
      return m ? xmlUnesc(m[1]) : '';
    };
    const dbName = tagVal(xmlStr, 'DatabaseName') || 'KeePass Vault';

    // Tokenize <Group>, </Group>, <Entry>...</Entry> inside <Root>
    const rootM = xmlStr.match(/<Root\b[^>]*>([\s\S]*)<\/Root>/);
    const body = rootM ? rootM[1] : xmlStr;

    const groups = [];
    const entries = [];
    const stack = [];
    const re = /<(\/?)(Group|Entry|History)\b([^>]*)>/g;
    let m, inHistory = 0, entryStart = -1;

    // Extract direct <UUID> and <Name> of a group from its opening tag until first child <Group>/<Entry>
    const parseEntryBlock = (eb, groupUuid) => {
      // Strip <History>...</History> and self-closing <History/> so we only read current strings
      const cur = eb.replace(/<History\b[^>]*>[\s\S]*?<\/History>/g, '').replace(/<History\b[^>]*\/>/g, '');
      const uuid = tagVal(cur, 'UUID') || b64enc(randBytes(16));
      const tags = tagVal(cur, 'Tags');
      const mtime = tagVal(cur, 'LastModificationTime');
      const strings = {};
      const sre = /<String>\s*<Key>([\s\S]*?)<\/Key>\s*<Value(?:\s+Protected="(True|False)")?[^>]*?(?:\/>|>([\s\S]*?)<\/Value>)\s*<\/String>/gi;
      let sm;
      while ((sm = sre.exec(cur)) !== null) {
        strings[xmlUnesc(sm[1])] = sm[3] !== undefined ? xmlUnesc(sm[3]) : '';
      }
      const totp = strings.otp || strings['TimeOtp-Secret-Base32'] || strings.TOTP || '';
      entries.push({
        uuid,
        groupUuid,
        title: strings.Title || '(Untitled)',
        username: strings.UserName || '',
        password: strings.Password || '',
        url: strings.URL || '',
        notes: strings.Notes || '',
        totp,
        tags,
        mtime,
        extra: Object.fromEntries(Object.entries(strings).filter(([k]) => !['Title','UserName','Password','URL','Notes','otp','TimeOtp-Secret-Base32','TOTP'].includes(k)))
      });
    };

    while ((m = re.exec(body)) !== null) {
      const closing = m[1] === '/';
      const tag = m[2];
      const selfClosing = !closing && /\/\s*$/.test(m[3]);
      if (selfClosing) continue;
      if (tag === 'History') {
        inHistory += closing ? -1 : 1;
        if (inHistory < 0) inHistory = 0;
        continue;
      }
      if (inHistory > 0) continue;
      if (tag === 'Group') {
        if (!closing) {
          const parentUuid = stack.length ? stack[stack.length - 1].uuid : null;
          // Peek ahead up to next <Group> or <Entry> or </Group>
          const rest = body.slice(m.index + m[0].length);
          const stop = rest.search(/<(Group|Entry|\/Group)\b/);
          const head = stop >= 0 ? rest.slice(0, stop) : rest;
          const uuid = tagVal(head, 'UUID') || b64enc(randBytes(16));
          const name = tagVal(head, 'Name') || (stack.length ? 'Group' : 'Root');
          const g = { uuid, name, parentUuid, depth: stack.length };
          groups.push(g);
          stack.push(g);
        } else {
          stack.pop();
        }
      } else if (tag === 'Entry') {
        if (!closing) {
          entryStart = m.index;
        } else if (entryStart >= 0) {
          const curGrp = stack.length ? stack[stack.length - 1].uuid : (groups[0] ? groups[0].uuid : '');
          parseEntryBlock(body.slice(entryStart, m.index + m[0].length), curGrp);
          entryStart = -1;
        }
      }
    }

    if (!groups.length) {
      groups.push({ uuid: b64enc(randBytes(16)), name: dbName, parentUuid: null, depth: 0 });
    }
    return { dbName, groups, entries };
  }

  function buildKdbxXml(vault) {
    const nowIso = new Date().toISOString().replace(/\.\d+Z$/, 'Z');
    const byParent = new Map();
    for (const g of vault.groups) {
      const pk = g.parentUuid || '__root__';
      if (!byParent.has(pk)) byParent.set(pk, []);
      byParent.get(pk).push(g);
    }
    const entriesByGrp = new Map();
    for (const e of vault.entries) {
      const gk = e.groupUuid || vault.groups[0].uuid;
      if (!entriesByGrp.has(gk)) entriesByGrp.set(gk, []);
      entriesByGrp.get(gk).push(e);
    }
    const renderEntry = (e) => {
      const fields = [
        ['Title', e.title || '', false],
        ['UserName', e.username || '', false],
        ['Password', e.password || '', true],
        ['URL', e.url || '', false],
        ['Notes', e.notes || '', false]
      ];
      if (e.totp) fields.push(['otp', e.totp, true]);
      if (e.extra) {
        for (const [k, v] of Object.entries(e.extra)) fields.push([k, v, false]);
      }
      const strs = fields.map(([k, v, prot]) =>
        `<String><Key>${xmlEsc(k)}</Key><Value${prot ? ' Protected="True"' : ''}>${xmlEsc(v)}</Value></String>`
      ).join('');
      return `<Entry><UUID>${xmlEsc(e.uuid)}</UUID><IconID>0</IconID><Tags>${xmlEsc(e.tags || '')}</Tags>` +
        `<Times><LastModificationTime>${xmlEsc(e.mtime || nowIso)}</LastModificationTime><CreationTime>${xmlEsc(e.mtime || nowIso)}</CreationTime></Times>` +
        `${strs}</Entry>`;
    };
    const renderGroup = (g) => {
      const kids = (byParent.get(g.uuid) || []).map(renderGroup).join('');
      const ents = (entriesByGrp.get(g.uuid) || []).map(renderEntry).join('');
      return `<Group><UUID>${xmlEsc(g.uuid)}</UUID><Name>${xmlEsc(g.name)}</Name><IconID>48</IconID>${ents}${kids}</Group>`;
    };
    const roots = byParent.get('__root__') || [vault.groups[0]];
    return `<?xml version="1.0" encoding="utf-8" standalone="yes"?>` +
      `<KeePassFile><Meta><Generator>KorraOS</Generator><DatabaseName>${xmlEsc(vault.dbName || 'My Passwords')}</DatabaseName>` +
      `<MemoryProtection><ProtectTitle>False</ProtectTitle><ProtectUserName>False</ProtectUserName><ProtectPassword>True</ProtectPassword><ProtectURL>False</ProtectURL><ProtectNotes>False</ProtectNotes></MemoryProtection>` +
      `</Meta><Root>${roots.map(renderGroup).join('')}</Root></KeePassFile>`;
  }

  /* ---- KDBX Open (3.1 & 4.x) ---- */
  async function openDirect(arrayBuf, password, keyFileBytes = null) {
    const u8 = arrayBuf instanceof Uint8Array ? arrayBuf : new Uint8Array(arrayBuf);
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    if (u8.length < 16 || dv.getUint32(0, true) !== SIG1 || dv.getUint32(4, true) !== SIG2) {
      throw new Error('Not a valid KDBX file');
    }
    const verMinor = dv.getUint16(8, true);
    const verMajor = dv.getUint16(10, true);
    if (verMajor !== 3 && verMajor !== 4) {
      throw new Error(`Unsupported KDBX version ${verMajor}.${verMinor}`);
    }

    let pos = 12;
    const hdr = {};
    while (pos < u8.length) {
      const id = u8[pos++];
      const len = verMajor >= 4 ? dv.getUint32(pos, true) : dv.getUint16(pos, true);
      pos += verMajor >= 4 ? 4 : 2;
      const val = u8.subarray(pos, pos + len);
      pos += len;
      hdr[id] = val;
      if (id === 0) break;
    }
    const outerHdrBytes = u8.subarray(0, pos);
    const cipherId = hex(hdr[2] || new Uint8Array(0));
    const compression = hdr[3] ? new DataView(hdr[3].buffer, hdr[3].byteOffset, 4).getUint32(0, true) : 0;
    const masterSeed = hdr[4];
    const iv = hdr[7];

    const compKey = await makeCompositeKey(password, keyFileBytes);
    let transformedKey;
    let kdfMeta = { type: 'argon2id', mKiB: 16384, t: 3, p: 1 };

    if (verMajor >= 4) {
      const expectedSha = u8.subarray(pos, pos + 32); pos += 32;
      const expectedHmac = u8.subarray(pos, pos + 32); pos += 32;
      const actualSha = await sha256(outerHdrBytes);
      if (!eqBytes(actualSha, expectedSha)) throw new Error('Corrupted KDBX header SHA-256');

      const kd = parseVariantDict(hdr[11]);
      const kdfUuid = hex(kd['$UUID']);
      if (kdfUuid === KDF_ARGON2D || kdfUuid === KDF_ARGON2ID) {
        const aType = kdfUuid === KDF_ARGON2D ? 0 : 2;
        const mKiB = Math.round(kd['M'] / 1024);
        const t = kd['I'];
        const p = kd['P'];
        const ver = kd['V'] || 0x13;
        kdfMeta = { type: aType === 0 ? 'argon2d' : 'argon2id', mKiB, t, p };
        transformedKey = argon2(compKey, kd['S'], { type: aType, t, mKiB, p, version: ver, tagLen: 32 });
      } else if (kdfUuid === KDF_AES) {
        kdfMeta = { type: 'aes', rounds: kd['R'] };
        transformedKey = await aesKdf(compKey, kd['S'], kd['R']);
      } else {
        throw new Error('Unsupported KDF UUID: ' + kdfUuid);
      }

      const encKey = await sha256(concat(masterSeed, transformedKey));
      const hmacBase = await sha512(concat(masterSeed, transformedKey, new Uint8Array([0x01])));
      const hdrHmacKey = await sha512(concat(new Uint8Array([0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff]), hmacBase));
      const actualHmac = await hmacSha256(hdrHmacKey, outerHdrBytes);
      if (!eqBytes(actualHmac, expectedHmac)) {
        throw new Error('Wrong master password or key file');
      }

      // Unpack HMAC-authenticated block stream
      const encBlocks = [];
      let blkIdx = 0;
      while (pos < u8.length) {
        const bHmac = u8.subarray(pos, pos + 32); pos += 32;
        const bLen = dv.getUint32(pos, true); pos += 4;
        const bData = u8.subarray(pos, pos + bLen); pos += bLen;
        const idxBuf = u64le(blkIdx++);
        const bKey = await sha512(concat(idxBuf, hmacBase));
        const calcHmac = await hmacSha256(bKey, concat(idxBuf, u32le(bLen), bData));
        if (!eqBytes(calcHmac, bHmac)) throw new Error('Corrupted KDBX payload block HMAC');
        if (bLen === 0) break;
        encBlocks.push(bData);
      }
      const encPayload = concat(...encBlocks);
      let plain;
      if (cipherId === CIPHER_AES256) plain = await aesCbcDecrypt(encKey, iv, encPayload);
      else if (cipherId === CIPHER_CHACHA20) plain = new ChaCha20Stream(encKey, iv, 0).xor(encPayload);
      else throw new Error('Unsupported outer cipher: ' + cipherId);

      if (compression === 1) plain = await gunzip(plain);

      // Parse Inner Header
      let ip = 0;
      const pdv = new DataView(plain.buffer, plain.byteOffset, plain.byteLength);
      let innerStreamId = 0, innerKey = null;
      const binaries = [];
      while (ip < plain.length) {
        const id = plain[ip++];
        const len = pdv.getUint32(ip, true); ip += 4;
        const val = plain.subarray(ip, ip + len); ip += len;
        if (id === 0) break;
        if (id === 1) innerStreamId = new DataView(val.buffer, val.byteOffset, 4).getUint32(0, true);
        else if (id === 2) innerKey = val;
        else if (id === 3) binaries.push(new Uint8Array(val));
      }
      let streamCipher = null;
      if (innerStreamId === 3 && innerKey) {
        const sk = await sha512(innerKey);
        streamCipher = new ChaCha20Stream(sk.subarray(0, 32), sk.subarray(32, 44), 0);
      } else if (innerStreamId === 2 && innerKey) {
        const sk = await sha256(innerKey);
        streamCipher = new Salsa20Stream(sk, new Uint8Array([0xE8,0x30,0x09,0x4B,0x97,0x20,0x5D,0x2A]));
      }
      const xmlDec = decryptXmlProtected(td.decode(plain.subarray(ip)), streamCipher);
      const parsed = parseKdbxXml(xmlDec);
      return { ...parsed, version: `${verMajor}.${verMinor}`, kdfMeta, binaries };
    } else {
      // KDBX 3.1
      const tSeed = hdr[5];
      const tRounds = readU64le(hdr[6], 0);
      const protKey = hdr[8];
      const startBytes = hdr[9];
      const streamId = hdr[10] ? new DataView(hdr[10].buffer, hdr[10].byteOffset, 4).getUint32(0, true) : 2;
      kdfMeta = { type: 'aes', rounds: tRounds };

      transformedKey = await aesKdf(compKey, tSeed, tRounds);
      const encKey = await sha256(concat(masterSeed, transformedKey));
      const encPayload = u8.subarray(pos);
      let dec;
      if (cipherId === CIPHER_AES256) dec = await aesCbcDecrypt(encKey, iv, encPayload);
      else if (cipherId === CIPHER_CHACHA20) dec = new ChaCha20Stream(encKey, iv, 0).xor(encPayload);
      else throw new Error('Unsupported cipher: ' + cipherId);

      if (!eqBytes(dec.subarray(0, 32), startBytes)) {
        throw new Error('Wrong master password or key file');
      }
      // Unpack SHA-256 hashed block stream
      let bp = 32;
      const bdv = new DataView(dec.buffer, dec.byteOffset, dec.byteLength);
      const chunks = [];
      while (bp + 40 <= dec.length) {
        bp += 4; // block id
        const bHash = dec.subarray(bp, bp + 32); bp += 32;
        const bLen = bdv.getUint32(bp, true); bp += 4;
        if (bLen === 0) break;
        const bData = dec.subarray(bp, bp + bLen); bp += bLen;
        if (!eqBytes(await sha256(bData), bHash)) throw new Error('Corrupted KDBX 3.1 block');
        chunks.push(bData);
      }
      let xmlBytes = concat(...chunks);
      if (compression === 1) xmlBytes = await gunzip(xmlBytes);

      let streamCipher = null;
      if (streamId === 2 && protKey) {
        const sk = await sha256(protKey);
        streamCipher = new Salsa20Stream(sk, new Uint8Array([0xE8,0x30,0x09,0x4B,0x97,0x20,0x5D,0x2A]));
      } else if (streamId === 3 && protKey) {
        const sk = await sha512(protKey);
        streamCipher = new ChaCha20Stream(sk.subarray(0, 32), sk.subarray(32, 44), 0);
      }
      const xmlDec = decryptXmlProtected(td.decode(xmlBytes), streamCipher);
      const parsed = parseKdbxXml(xmlDec);
      return { ...parsed, version: `${verMajor}.${verMinor}`, kdfMeta, binaries: [] };
    }
  }

  /* ---- KDBX 4.0 Save (Argon2id + AES-256-CBC + Gzip + ChaCha20 inner stream) ---- */
  async function saveDirect(vault, password, keyFileBytes = null) {
    const masterSeed = randBytes(32);
    const kdfSalt = randBytes(32);
    const iv = randBytes(16);
    const innerKey = randBytes(64);

    // Use Argon2id (16 MiB, t=3, p=1) — strong & fast on desktop + mobile
    const mKiB = (vault.kdfMeta && vault.kdfMeta.type === 'argon2id' && vault.kdfMeta.mKiB >= 8192 && vault.kdfMeta.mKiB <= 65536)
      ? vault.kdfMeta.mKiB : 16384;
    const t = (vault.kdfMeta && vault.kdfMeta.t >= 2 && vault.kdfMeta.t <= 10) ? vault.kdfMeta.t : 3;
    const p = 1;

    const kdfDict = writeVariantDict([
      [0x42, '$UUID', unhex(KDF_ARGON2ID)],
      [0x42, 'S', kdfSalt],
      [0x04, 'P', p],
      [0x05, 'M', mKiB * 1024],
      [0x05, 'I', t],
      [0x04, 'V', 0x13]
    ]);

    const tlv4 = (id, data) => concat(new Uint8Array([id]), u32le(data.length), data);
    const sig = new Uint8Array(12);
    const sdv = new DataView(sig.buffer);
    sdv.setUint32(0, SIG1, true);
    sdv.setUint32(4, SIG2, true);
    sdv.setUint16(8, 0, true); // minor 0
    sdv.setUint16(10, 4, true); // major 4

    const outerHdr = concat(
      sig,
      tlv4(2, unhex(CIPHER_AES256)),
      tlv4(3, u32le(1)), // gzip
      tlv4(4, masterSeed),
      tlv4(7, iv),
      tlv4(11, kdfDict),
      tlv4(0, new Uint8Array([0x0d, 0x0a, 0x0d, 0x0a]))
    );

    const compKey = await makeCompositeKey(password, keyFileBytes);
    const transformedKey = argon2(compKey, kdfSalt, { type: 2, t, mKiB, p, version: 0x13, tagLen: 32 });
    const encKey = await sha256(concat(masterSeed, transformedKey));
    const hmacBase = await sha512(concat(masterSeed, transformedKey, new Uint8Array([0x01])));
    const hdrSha = await sha256(outerHdr);
    const hdrHmacKey = await sha512(concat(new Uint8Array([0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff]), hmacBase));
    const hdrHmac = await hmacSha256(hdrHmacKey, outerHdr);

    // Inner header + ChaCha20-protected XML
    const sk = await sha512(innerKey);
    const innerCipher = new ChaCha20Stream(sk.subarray(0, 32), sk.subarray(32, 44), 0);
    const xmlEnc = encryptXmlProtected(buildKdbxXml(vault), innerCipher);
    const innerParts = [
      tlv4(1, u32le(3)), // ChaCha20
      tlv4(2, innerKey)
    ];
    for (const bin of (vault.binaries || [])) innerParts.push(tlv4(3, bin));
    innerParts.push(tlv4(0, new Uint8Array(0)));
    const innerPayload = concat(...innerParts, te.encode(xmlEnc));
    const gz = await gzip(innerPayload);
    const ct = await aesCbcEncrypt(encKey, iv, gz);

    // Pack into HMAC-authenticated blocks (1 MiB chunks + empty terminator block)
    const blkParts = [];
    const CHUNK = 1048576;
    let idx = 0;
    for (let off = 0; off < ct.length; off += CHUNK) {
      const slice = ct.subarray(off, Math.min(off + CHUNK, ct.length));
      const idxBuf = u64le(idx++);
      const bKey = await sha512(concat(idxBuf, hmacBase));
      const bHmac = await hmacSha256(bKey, concat(idxBuf, u32le(slice.length), slice));
      blkParts.push(bHmac, u32le(slice.length), slice);
    }
    const endIdx = u64le(idx);
    const endKey = await sha512(concat(endIdx, hmacBase));
    const endHmac = await hmacSha256(endKey, concat(endIdx, u32le(0)));
    blkParts.push(endHmac, u32le(0));

    return concat(outerHdr, hdrSha, hdrHmac, ...blkParts);
  }

  function createEmptyVault(dbName) {
    const rootUuid = b64enc(randBytes(16));
    const genUuid = b64enc(randBytes(16));
    return {
      dbName: dbName || 'My Passwords',
      version: '4.0',
      kdfMeta: { type: 'argon2id', mKiB: 16384, t: 3, p: 1 },
      binaries: [],
      groups: [
        { uuid: rootUuid, name: dbName || 'My Passwords', parentUuid: null, depth: 0 },
        { uuid: genUuid, name: 'General', parentUuid: rootUuid, depth: 1 }
      ],
      entries: []
    };
  }

  function newUuid() { return b64enc(randBytes(16)); }

  /* ---- RFC 6238 TOTP (accepts raw Base32 secret OR otpauth://totp/...) ---- */
  function base32Decode(str) {
    const alpha = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';
    const clean = str.toUpperCase().replace(/[^A-Z2-7]/g, '');
    let bits = 0, val = 0;
    const out = [];
    for (let i = 0; i < clean.length; i++) {
      val = (val << 5) | alpha.indexOf(clean[i]);
      bits += 5;
      if (bits >= 8) { bits -= 8; out.push((val >>> bits) & 0xff); }
    }
    return new Uint8Array(out);
  }

  async function totp(otpSpec, nowMs = Date.now()) {
    if (!otpSpec) return null;
    let secret = otpSpec.trim(), digits = 6, period = 30, algo = 'SHA-1';
    if (secret.toLowerCase().startsWith('otpauth://')) {
      try {
        const u = new URL(secret);
        secret = u.searchParams.get('secret') || '';
        digits = parseInt(u.searchParams.get('digits') || '6', 10) || 6;
        period = parseInt(u.searchParams.get('period') || '30', 10) || 30;
        const a = (u.searchParams.get('algorithm') || 'SHA1').toUpperCase();
        if (a === 'SHA256' || a === 'SHA-256') algo = 'SHA-256';
        else if (a === 'SHA512' || a === 'SHA-512') algo = 'SHA-512';
      } catch (_) { return null; }
    }
    const keyBytes = base32Decode(secret);
    if (!keyBytes.length) return null;
    const epoch = Math.floor(nowMs / 1000);
    const counter = Math.floor(epoch / period);
    const rem = period - (epoch % period);
    const ctr = new Uint8Array(8);
    const cdv = new DataView(ctr.buffer);
    cdv.setUint32(0, Math.floor(counter / 0x100000000) >>> 0, false);
    cdv.setUint32(4, counter >>> 0, false);
    const subtle = requireSubtle();
    const key = await subtle.importKey('raw', keyBytes, { name: 'HMAC', hash: algo }, false, ['sign']);
    const mac = new Uint8Array(await subtle.sign('HMAC', key, ctr));
    const off = mac[mac.length - 1] & 0x0f;
    const bin = ((mac[off] & 0x7f) << 24) | (mac[off + 1] << 16) | (mac[off + 2] << 8) | mac[off + 3];
    const code = String(bin % Math.pow(10, digits)).padStart(digits, '0');
    return { code, remaining: rem, period };
  }

  /* ---- CSPRNG Password Generator (rejection sampling, zero modulo bias) ---- */
  function generatePassword({ length = 20, upper = true, lower = true, digits = true, symbols = true, noAmbiguous = false } = {}) {
    const sets = [];
    const strip = (s) => noAmbiguous ? s.replace(/[0O1lI]/g, '') : s;
    if (upper) sets.push(strip('ABCDEFGHIJKLMNOPQRSTUVWXYZ'));
    if (lower) sets.push(strip('abcdefghijklmnopqrstuvwxyz'));
    if (digits) sets.push(strip('0123456789'));
    if (symbols) sets.push('!@#$%^&*()-_=+[]{}');
    if (!sets.length) sets.push('abcdefghijklmnopqrstuvwxyz');
    const pool = sets.join('');
    const pick = (s) => {
      const lim = Math.floor(256 / s.length) * s.length;
      const b = new Uint8Array(1);
      for (;;) {
        crypto.getRandomValues(b);
        if (b[0] < lim) return s[b[0] % s.length];
      }
    };
    const chars = [];
    for (const s of sets) if (chars.length < length) chars.push(pick(s));
    while (chars.length < length) chars.push(pick(pool));
    // Fisher-Yates shuffle
    for (let i = chars.length - 1; i > 0; i--) {
      const j = pick(Array.from({ length: i + 1 }, (_, k) => k));
      const tmp = chars[i]; chars[i] = chars[j]; chars[j] = tmp;
    }
    const entropy = Math.round(length * Math.log2(pool.length));
    return { password: chars.join(''), entropy };
  }

  /* ---- Off-main-thread Web Worker execution (CSP 'self' safe; zero-linger memory) ---- */
  const isKdbxWorker = (typeof window === 'undefined' && typeof self !== 'undefined' && typeof self.importScripts === 'function');
  if (isKdbxWorker) {
    self.onmessage = async (ev) => {
      const msg = ev.data || {};
      try {
        let res;
        if (msg.op === 'open') res = await openDirect(msg.buf, msg.password, msg.keyFileBytes || null);
        else if (msg.op === 'save') res = await saveDirect(msg.vault, msg.password, msg.keyFileBytes || null);
        else throw new Error('Unknown worker op');
        if (res instanceof Uint8Array && res.byteOffset === 0 && res.byteLength === res.buffer.byteLength) {
          self.postMessage({ id: msg.id, ok: true, res }, [res.buffer]);
        } else {
          self.postMessage({ id: msg.id, ok: true, res });
        }
      } catch (e) {
        self.postMessage({ id: msg.id, ok: false, err: String((e && e.message) || e) });
      }
    };
  }

  let workerSeq = 0;
  function runKdbxWorker(payload, fallbackFn) {
    if (typeof window === 'undefined' || typeof Worker === 'undefined') return fallbackFn();
    return new Promise((resolve, reject) => {
      let w;
      let settled = false;
      try {
        w = new Worker('/kdbx.js');
      } catch (_) {
        fallbackFn().then(resolve, reject);
        return;
      }
      const id = ++workerSeq;
      const done = (fn, val) => {
        if (settled) return;
        settled = true;
        try { w.terminate(); } catch (_) {}
        fn(val);
      };
      w.onmessage = (ev) => {
        const d = ev.data || {};
        if (d.id !== id) return;
        if (d.ok) done(resolve, d.res);
        else done(reject, new Error(d.err || 'KDBX worker error'));
      };
      w.onerror = () => {
        if (settled) return;
        settled = true;
        try { w.terminate(); } catch (_) {}
        fallbackFn().then(resolve, reject);
      };
      w.postMessage(Object.assign({ id }, payload));
    });
  }

  async function open(arrayBuf, password, keyFileBytes = null) {
    return runKdbxWorker({ op: 'open', buf: arrayBuf, password, keyFileBytes }, () => openDirect(arrayBuf, password, keyFileBytes));
  }
  async function save(vault, password, keyFileBytes = null) {
    return runKdbxWorker({ op: 'save', vault, password, keyFileBytes }, () => saveDirect(vault, password, keyFileBytes));
  }

  root.KorraKdbx = { open, save, createEmptyVault, newUuid, totp, generatePassword, _argon2: argon2, _blake2b: blake2b, _ChaCha20Stream: ChaCha20Stream, _Salsa20Stream: Salsa20Stream, _hmacSha256: hmacSha256, _parseXml: parseKdbxXml, _decryptXmlProtected: decryptXmlProtected };
})(typeof window !== 'undefined' ? window : globalThis);
