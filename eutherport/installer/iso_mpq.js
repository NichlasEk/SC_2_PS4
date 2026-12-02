// Pure-JS ISO9660 (.iso / raw 2352-byte .bin) + MPQ v0 extractor & builder for StarCraft: Brood War EutherPort.
// Works both in browser (File/Blob) and in Node.js (for automated verification).
(function (root) {
    'use strict';

    // ---- MPQ Crypto Table & Hash ----
    const CRYPT_TABLE = new Uint32Array(0x500);
    (function initCryptTable() {
        let seed = 0x00100001;
        for (let i = 0; i < 0x100; i++) {
            let idx = i;
            for (let j = 0; j < 5; j++) {
                seed = (Math.imul(seed, 125) + 3) % 0x2AAAAB;
                const t1 = (seed & 0xFFFF) << 16;
                seed = (Math.imul(seed, 125) + 3) % 0x2AAAAB;
                const t2 = seed & 0xFFFF;
                CRYPT_TABLE[idx] = (t1 | t2) >>> 0;
                idx += 0x100;
            }
        }
    })();

    function mpqHash(name, hashType) {
        let s1 = 0x7FED7FED >>> 0;
        let s2 = 0xEEEEEEEE >>> 0;
        const up = name.toUpperCase();
        for (let i = 0; i < up.length; i++) {
            const ch = up.charCodeAt(i) & 0xFF;
            s1 = (CRYPT_TABLE[(hashType << 8) + ch] ^ ((s1 + s2) >>> 0)) >>> 0;
            s2 = (ch + s1 + s2 + ((s2 << 5) >>> 0) + 3) >>> 0;
        }
        return s1 >>> 0;
    }

    function mpqDecrypt(u8, key) {
        const out = new Uint8Array(u8);
        const dv = new DataView(out.buffer, out.byteOffset, out.byteLength);
        let seed = 0xEEEEEEEE >>> 0;
        let k = key >>> 0;
        const n = out.length >>> 2;
        for (let i = 0; i < n; i++) {
            seed = (seed + CRYPT_TABLE[0x400 + (k & 0xFF)]) >>> 0;
            const ch = (dv.getUint32(i * 4, true) ^ ((k + seed) >>> 0)) >>> 0;
            k = ((((~k) << 21) + 0x11111111) | (k >>> 11)) >>> 0;
            seed = (ch + seed + ((seed << 5) >>> 0) + 3) >>> 0;
            dv.setUint32(i * 4, ch, true);
        }
        return out;
    }

    function mpqEncrypt(u8, key) {
        const out = new Uint8Array(u8);
        const dv = new DataView(out.buffer, out.byteOffset, out.byteLength);
        let seed = 0xEEEEEEEE >>> 0;
        let k = key >>> 0;
        const n = out.length >>> 2;
        for (let i = 0; i < n; i++) {
            seed = (seed + CRYPT_TABLE[0x400 + (k & 0xFF)]) >>> 0;
            const ch = dv.getUint32(i * 4, true);
            const enc = (ch ^ ((k + seed) >>> 0)) >>> 0;
            k = ((((~k) << 21) + 0x11111111) | (k >>> 11)) >>> 0;
            seed = (ch + seed + ((seed << 5) >>> 0) + 3) >>> 0;
            dv.setUint32(i * 4, enc, true);
        }
        return out;
    }

    // ---- PKWARE DCL Explode (exact port of tools/mpq_extract.py) ----
    const LEN_BITS = [3,2,3,3,4,4,4,5,5,5,5,6,6,6,7,7];
    const LEN_CODE = [5,3,1,6,10,2,12,20,4,24,8,48,16,32,64,0];
    const LEN_BASE = [0,1,2,3,4,5,6,7,8,10,14,22,38,70,134,262];
    const EX_LEN_BITS = [0,0,0,0,0,0,0,0,1,2,3,4,5,6,7,8];
    const DIST_BITS = [
        2,4,4,5,5,5,5,6,6,6,6,6,6,6,6,6,
        6,6,6,6,6,6,7,7,7,7,7,7,7,7,7,7,
        7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
    ];
    const DIST_CODE = [
        0x03,0x0d,0x05,0x19,0x09,0x11,0x01,0x3e,0x1e,0x2e,0x0e,0x36,0x16,0x26,0x06,0x3a,
        0x1a,0x2a,0x0a,0x32,0x12,0x22,0x42,0x02,0x7c,0x3c,0x5c,0x1c,0x6c,0x2c,0x4c,0x0c,
        0x74,0x34,0x54,0x14,0x64,0x24,0x44,0x04,0x78,0x38,0x58,0x18,0x68,0x28,0x48,0x08,
        0xf0,0x70,0xb0,0x30,0xd0,0x50,0x90,0x10,0xe0,0x60,0xa0,0x20,0xc0,0x40,0x80,0x00,
    ];

    function buildLookup(bitsList, codesList, maxBits) {
        const size = 1 << maxBits;
        const tbl = new Uint16Array(size);
        for (let sym = 0; sym < bitsList.length; sym++) {
            const b = bitsList[sym];
            const c = codesList[sym];
            const step = 1 << b;
            for (let idx = c; idx < size; idx += step) {
                tbl[idx] = (sym << 4) | b;
            }
        }
        return tbl;
    }

    const LEN_LUT = buildLookup(LEN_BITS, LEN_CODE, 7);
    const DIST_LUT = buildLookup(DIST_BITS, DIST_CODE, 8);

    function pkwareExplode(data) {
        if (data.length < 4) throw new Error('PKWARE data too short');
        const ctype = data[0];
        const dsizeBits = data[1];
        if (ctype !== 0) throw new Error('Unsupported PKWARE ASCII mode');
        if (dsizeBits < 4 || dsizeBits > 6) throw new Error('Invalid PKWARE dsizeBits=' + dsizeBits);
        const dsizeMask = (1 << dsizeBits) - 1;

        let pos = 2;
        let bitBuf = 0;
        let bitCnt = 0;
        function ensure(k) {
            while (bitCnt < k && pos < data.length) {
                bitBuf |= (data[pos++] << bitCnt);
                bitCnt += 8;
            }
        }

        const out = new Uint8Array(4096);
        let outLen = 0;
        let cap = 4096;
        let buf = out;

        function ensureCap(extra) {
            if (outLen + extra <= cap) return;
            while (outLen + extra > cap) cap *= 2;
            const nb = new Uint8Array(cap);
            nb.set(buf.subarray(0, outLen));
            buf = nb;
        }

        while (true) {
            ensure(1);
            if (bitCnt < 1) break;
            const flag = bitBuf & 1;
            bitBuf >>>= 1;
            bitCnt -= 1;
            if (flag === 0) {
                ensure(8);
                if (bitCnt < 8) break;
                ensureCap(1);
                buf[outLen++] = bitBuf & 0xFF;
                bitBuf >>>= 8;
                bitCnt -= 8;
            } else {
                ensure(7);
                const le = LEN_LUT[bitBuf & 0x7F];
                const sym = le >>> 4;
                const lb = le & 0xF;
                bitBuf >>>= lb;
                bitCnt -= lb;
                const ex = EX_LEN_BITS[sym];
                let extra = 0;
                if (ex > 0) {
                    ensure(ex);
                    extra = bitBuf & ((1 << ex) - 1);
                    bitBuf >>>= ex;
                    bitCnt -= ex;
                }
                const length = LEN_BASE[sym] + extra + 2;
                if (length === 519) break; // End of stream (262 + 255 + 2)

                ensure(8);
                const de = DIST_LUT[bitBuf & 0xFF];
                const dhi = de >>> 4;
                const db = de & 0xF;
                bitBuf >>>= db;
                bitCnt -= db;

                let dist;
                if (length === 2) {
                    ensure(2);
                    dist = (dhi << 2) | (bitBuf & 3);
                    bitBuf >>>= 2;
                    bitCnt -= 2;
                } else {
                    ensure(dsizeBits);
                    dist = (dhi << dsizeBits) | (bitBuf & dsizeMask);
                    bitBuf >>>= dsizeBits;
                    bitCnt -= dsizeBits;
                }
                dist += 1;
                ensureCap(length);
                let src = outLen - dist;
                for (let k = 0; k < length; k++) {
                    buf[outLen++] = src >= 0 ? buf[src++] : 0;
                }
            }
        }
        return buf.subarray(0, outLen);
    }

    async function zlibInflate(u8) {
        if (typeof DecompressionStream !== 'undefined') {
            const ds = new DecompressionStream('deflate');
            return new Uint8Array(await new Response(new Blob([u8]).stream().pipeThrough(ds)).arrayBuffer());
        }
        // Node.js fallback
        const zlib = require('zlib');
        return new Uint8Array(zlib.inflateSync(Buffer.from(u8.buffer, u8.byteOffset, u8.byteLength)));
    }

    // ---- ISO9660 / Raw Mode1-2352 Disc Reader ----
    // Accepts a Blob/File (browser) or a custom { size, sliceBytes(start, len) -> Promise<Uint8Array> } (Node)
    function makeReader(source) {
        if (typeof source.sliceBytes === 'function') return source;
        return {
            size: source.size,
            name: source.name || 'disc.iso',
            sliceBytes: async (start, len) => new Uint8Array(await source.slice(start, start + len).arrayBuffer()),
            rawBlobSlice: (start, len) => source.slice(start, start + len),
        };
    }

    async function openIsoDisc(source) {
        const reader = makeReader(source);
        const head = await reader.sliceBytes(0, 16);
        let raw = (head[0] === 0 && head[11] === 0);
        for (let i = 1; i <= 10; i++) if (head[i] !== 0xFF) raw = false;

        const secSz = raw ? 2352 : 2048;
        let dataOff = raw ? 16 : 0;

        let pvd = await reader.sliceBytes(16 * secSz + dataOff, 2048);
        const sig = String.fromCharCode(pvd[1], pvd[2], pvd[3], pvd[4], pvd[5]);
        if (sig !== 'CD001' && raw) {
            dataOff = 24;
            pvd = await reader.sliceBytes(16 * secSz + dataOff, 2048);
        }
        if (String.fromCharCode(pvd[1], pvd[2], pvd[3], pvd[4], pvd[5]) !== 'CD001') {
            throw new Error('Not a valid ISO9660 disc image: ' + (reader.name || ''));
        }
        const dec = new TextDecoder('ascii');
        const volId = dec.decode(pvd.subarray(40, 72)).trim();
        const dv = new DataView(pvd.buffer, pvd.byteOffset, pvd.byteLength);
        const rootLba = dv.getUint32(156 + 2, true);
        const rootSize = dv.getUint32(156 + 10, true);

        async function readSectors(lba, byteLen) {
            if (!raw) {
                return await reader.sliceBytes(lba * 2048, byteLen);
            }
            const nsecs = Math.ceil(byteLen / 2048);
            const out = new Uint8Array(byteLen);
            // Read in 1024-sector (~2.4 MB) batches for speed
            const BATCH = 1024;
            let dstOff = 0;
            for (let s = 0; s < nsecs; s += BATCH) {
                const cnt = Math.min(BATCH, nsecs - s);
                const chunk = await reader.sliceBytes((lba + s) * secSz, cnt * secSz);
                for (let k = 0; k < cnt; k++) {
                    const take = Math.min(2048, byteLen - dstOff);
                    out.set(chunk.subarray(k * secSz + dataOff, k * secSz + dataOff + take), dstOff);
                    dstOff += take;
                }
            }
            return out;
        }

        const rootBuf = await readSectors(rootLba, rootSize);
        const rdv = new DataView(rootBuf.buffer, rootBuf.byteOffset, rootBuf.byteLength);
        const files = {};
        let pos = 0;
        while (pos < rootSize) {
            const rlen = rootBuf[pos];
            if (rlen === 0) {
                pos = (Math.floor(pos / 2048) + 1) * 2048;
                continue;
            }
            const lba = rdv.getUint32(pos + 2, true);
            const size = rdv.getUint32(pos + 10, true);
            const flags = rootBuf[pos + 25];
            const nlen = rootBuf[pos + 32];
            const rawName = dec.decode(rootBuf.subarray(pos + 33, pos + 33 + nlen));
            const name = rawName.split(';')[0];
            if (!(flags & 2) && name && name !== '\x00' && name !== '\x01') {
                files[name.toLowerCase()] = { name, lba, size };
            }
            pos += rlen;
        }

        async function readIsoFileRange(entry, offset, length) {
            if (offset + length > entry.size) length = Math.max(0, entry.size - offset);
            if (length === 0) return new Uint8Array(0);
            if (!raw) {
                return await reader.sliceBytes(entry.lba * 2048 + offset, length);
            }
            const startSec = Math.floor(offset / 2048);
            const inSec = offset % 2048;
            const totalNeed = inSec + length;
            const rawData = await readSectors(entry.lba + startSec, totalNeed);
            return rawData.subarray(inSec, inSec + length);
        }

        async function getIsoFileBlob(entry, onProgress) {
            if (!raw && reader.rawBlobSlice) {
                return reader.rawBlobSlice(entry.lba * 2048, entry.size);
            }
            // Raw .bin: strip 2352->2048 in 8 MB batches into a Blob
            const parts = [];
            const STEP = 4096 * 2048; // 8 MiB user data per batch
            for (let off = 0; off < entry.size; off += STEP) {
                const take = Math.min(STEP, entry.size - off);
                const u8 = await readIsoFileRange(entry, off, take);
                parts.push(u8);
                if (onProgress) onProgress((off + take) / entry.size);
            }
            return new Blob(parts);
        }

        return { volId, raw, secSz, dataOff, files, readIsoFileRange, getIsoFileBlob };
    }

    // ---- MPQ v0 Archive Reader over ISO File ----
    async function openMpqInIso(disc, entry) {
        // Scan for 'MPQ\x1a' on 512-byte boundaries inside INSTALL.EXE
        let mpqOff = -1;
        const scan = await disc.readIsoFileRange(entry, 0, Math.min(entry.size, 2 * 1024 * 1024));
        for (let off = 0; off + 32 <= scan.length; off += 512) {
            if (scan[off] === 0x4D && scan[off + 1] === 0x50 && scan[off + 2] === 0x51 && scan[off + 3] === 0x1A) {
                mpqOff = off;
                break;
            }
        }
        if (mpqOff < 0) throw new Error('MPQ header not found in ' + entry.name);

        const hdr = await disc.readIsoFileRange(entry, mpqOff, 32);
        const hdv = new DataView(hdr.buffer, hdr.byteOffset, hdr.byteLength);
        const blkShift = hdv.getUint16(14, true);
        const htOff = hdv.getUint32(16, true);
        const btOff = hdv.getUint32(20, true);
        const htCnt = hdv.getUint32(24, true);
        const btCnt = hdv.getUint32(28, true);
        const sectorSize = 512 << blkShift;

        const htRaw = await disc.readIsoFileRange(entry, mpqOff + htOff, htCnt * 16);
        const btRaw = await disc.readIsoFileRange(entry, mpqOff + btOff, btCnt * 16);
        const ht = mpqDecrypt(htRaw, mpqHash('(hash table)', 3));
        const bt = mpqDecrypt(btRaw, mpqHash('(block table)', 3));
        const htdv = new DataView(ht.buffer, ht.byteOffset, ht.byteLength);
        const btdv = new DataView(bt.buffer, bt.byteOffset, bt.byteLength);

        function lookup(filename) {
            const norm = filename.replace(/\//g, '\\');
            const mask = htCnt - 1;
            const start = mpqHash(norm, 0) & mask;
            const ha = mpqHash(norm, 1);
            const hb = mpqHash(norm, 2);
            let idx = start;
            for (let i = 0; i < htCnt; i++) {
                const a = htdv.getUint32(idx * 16, true);
                const b = htdv.getUint32(idx * 16 + 4, true);
                const bi = htdv.getUint32(idx * 16 + 12, true);
                if (bi === 0xFFFFFFFF) return -1;
                if (a === ha && b === hb && bi !== 0xFFFFFFFE) return bi;
                idx = (idx + 1) & mask;
            }
            return -1;
        }

        async function readFile(filename) {
            const bi = lookup(filename);
            if (bi < 0 || bi >= btCnt) throw new Error('File not found in MPQ: ' + filename);
            const foff = btdv.getUint32(bi * 16, true);
            const csz = btdv.getUint32(bi * 16 + 4, true);
            const usz = btdv.getUint32(bi * 16 + 8, true);
            const flags = btdv.getUint32(bi * 16 + 12, true);

            if (usz === 0) return new Uint8Array(0);
            const isCompressed = (flags & 0x00000300) !== 0;
            const isEncrypted = (flags & 0x00010000) !== 0;
            const isFixKey = (flags & 0x00020000) !== 0;
            const isSingle = (flags & 0x01000000) !== 0;

            let fkey = 0;
            if (isEncrypted) {
                const base = filename.replace(/\//g, '\\').split('\\').pop();
                fkey = mpqHash(base, 3);
                if (isFixKey) fkey = (((fkey + foff) >>> 0) ^ usz) >>> 0;
            }

            if (!isCompressed) {
                let raw = await disc.readIsoFileRange(entry, mpqOff + foff, usz);
                if (isEncrypted) raw = mpqDecrypt(raw, fkey);
                return raw;
            }

            const rawAll = await disc.readIsoFileRange(entry, mpqOff + foff, csz);
            if (isSingle) {
                let data = isEncrypted ? mpqDecrypt(rawAll, fkey) : rawAll;
                return await decompressSector(data, usz, flags);
            }

            const nSec = Math.ceil(usz / sectorSize);
            let stBytes = rawAll.subarray(0, (nSec + 1) * 4);
            if (isEncrypted) stBytes = mpqDecrypt(stBytes, (fkey - 1) >>> 0);
            const stdv = new DataView(stBytes.buffer, stBytes.byteOffset, stBytes.byteLength);

            const out = new Uint8Array(usz);
            let outPos = 0;
            for (let s = 0; s < nSec; s++) {
                const s0 = stdv.getUint32(s * 4, true);
                const s1 = stdv.getUint32((s + 1) * 4, true);
                const exp = Math.min(sectorSize, usz - outPos);
                let sdata = rawAll.subarray(s0, s1);
                if (isEncrypted) sdata = mpqDecrypt(sdata, (fkey + s) >>> 0);
                if (sdata.length === exp) {
                    out.set(sdata, outPos);
                } else {
                    const dec = await decompressSector(sdata, exp, flags);
                    out.set(dec.subarray(0, exp), outPos);
                }
                outPos += exp;
            }
            return out;
        }

        async function decompressSector(data, expected, flags) {
            if (data.length === expected) return data;
            if (flags & 0x00000100) return pkwareExplode(data);
            const mask = data[0];
            let cur = data.subarray(1);
            if (mask & 0x02) cur = await zlibInflate(cur);
            if (mask & 0x08) cur = pkwareExplode(cur);
            return cur;
        }

        return { mpqOff, sectorSize, lookup, readFile };
    }

    // ---- Minimal MPQ v0 Builder (for patch_rt.mpq) ----
    function buildMpq(entries) {
        let hashEntries = 16;
        while (hashEntries < entries.length * 2) hashEntries <<= 1;
        const mask = hashEntries - 1;

        const ht = new Uint8Array(hashEntries * 16);
        ht.fill(0xFF);
        const htdv = new DataView(ht.buffer);

        const bt = new Uint8Array(entries.length * 16);
        const btdv = new DataView(bt.buffer);

        let curOff = 32;
        for (let bi = 0; bi < entries.length; bi++) {
            const [rawName, payload] = entries[bi];
            const name = rawName.replace(/\//g, '\\');
            let idx = mpqHash(name, 0) & mask;
            const ha = mpqHash(name, 1);
            const hb = mpqHash(name, 2);
            while (htdv.getUint32(idx * 16 + 12, true) !== 0xFFFFFFFF) {
                idx = (idx + 1) & mask;
            }
            htdv.setUint32(idx * 16, ha, true);
            htdv.setUint32(idx * 16 + 4, hb, true);
            htdv.setUint16(idx * 16 + 8, 0, true);
            htdv.setUint16(idx * 16 + 10, 0, true);
            htdv.setUint32(idx * 16 + 12, bi, true);

            btdv.setUint32(bi * 16, curOff, true);
            btdv.setUint32(bi * 16 + 4, payload.length, true);
            btdv.setUint32(bi * 16 + 8, payload.length, true);
            btdv.setUint32(bi * 16 + 12, 0x80000000, true);
            curOff += payload.length;
        }

        const htOff = curOff;
        const htEnc = mpqEncrypt(ht, mpqHash('(hash table)', 3));
        const btOff = htOff + htEnc.length;
        const btEnc = mpqEncrypt(bt, mpqHash('(block table)', 3));
        const totalSize = btOff + btEnc.length;

        const out = new Uint8Array(totalSize);
        const dv = new DataView(out.buffer);
        out[0] = 0x4D; out[1] = 0x50; out[2] = 0x51; out[3] = 0x1A;
        dv.setUint32(4, 32, true);
        dv.setUint32(8, totalSize, true);
        dv.setUint16(12, 0, true);
        dv.setUint16(14, 3, true);
        dv.setUint32(16, htOff, true);
        dv.setUint32(20, btOff, true);
        dv.setUint32(24, hashEntries, true);
        dv.setUint32(28, entries.length, true);

        let pos = 32;
        for (const [, payload] of entries) {
            out.set(payload, pos);
            pos += payload.length;
        }
        out.set(htEnc, htOff);
        out.set(btEnc, btOff);
        return out;
    }

    const exportsObj = { openIsoDisc, openMpqInIso, buildMpq, mpqHash };
    if (typeof module !== 'undefined' && module.exports) module.exports = exportsObj;
    else root.IsoMpq = exportsObj;
})(typeof globalThis !== 'undefined' ? globalThis : this);
