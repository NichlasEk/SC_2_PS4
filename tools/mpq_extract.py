#!/usr/bin/env python3
"""
Pure-Python MPQ v0 reader & extractor (zero external dependencies).
Supports uncompressed, PKWARE DCL (explode), and zlib-compressed sectors.
Designed to also run in python.wasm for EutherPort browser provisioning.
"""
import os
import struct
import sys
import zlib

# MPQ block flags
MPQ_FILE_IMPLODE       = 0x00000100
MPQ_FILE_COMPRESS      = 0x00000200
MPQ_FILE_ENCRYPTED     = 0x00010000
MPQ_FILE_FIX_KEY       = 0x00020000
MPQ_FILE_SINGLE_UNIT   = 0x01000000
MPQ_FILE_EXISTS        = 0x80000000

# MPQ multi-compression sub-flags
MPQ_COMP_HUFFMAN       = 0x01
MPQ_COMP_ZLIB          = 0x02
MPQ_COMP_PKWARE        = 0x08
MPQ_COMP_BZIP2         = 0x10
MPQ_COMP_ADPCM_MONO    = 0x40
MPQ_COMP_ADPCM_STEREO  = 0x80

def _build_crypt_table():
    table = [0] * 0x500
    seed = 0x00100001
    for i in range(0x100):
        idx = i
        for _ in range(5):
            seed = (seed * 125 + 3) % 0x2AAAAB
            temp1 = (seed & 0xFFFF) << 16
            seed = (seed * 125 + 3) % 0x2AAAAB
            temp2 = seed & 0xFFFF
            table[idx] = (temp1 | temp2) & 0xFFFFFFFF
            idx += 0x100
    return table

CRYPT_TABLE = _build_crypt_table()

def mpq_hash(name: str, hash_type: int) -> int:
    seed1 = 0x7FED7FED
    seed2 = 0xEEEEEEEE
    for ch in name.upper().encode('ascii'):
        seed1 = (CRYPT_TABLE[(hash_type << 8) + ch] ^ ((seed1 + seed2) & 0xFFFFFFFF)) & 0xFFFFFFFF
        seed2 = (ch + seed1 + seed2 + (seed2 << 5) + 3) & 0xFFFFFFFF
    return seed1

def mpq_decrypt(data: bytes, key: int) -> bytes:
    n = len(data) // 4
    vals = list(struct.unpack(f'<{n}I', data[:n*4]))
    seed = 0xEEEEEEEE
    for i in range(n):
        seed = (seed + CRYPT_TABLE[0x400 + (key & 0xFF)]) & 0xFFFFFFFF
        ch = (vals[i] ^ ((key + seed) & 0xFFFFFFFF)) & 0xFFFFFFFF
        key = ((((~key) << 21) + 0x11111111) | (key >> 11)) & 0xFFFFFFFF
        seed = (ch + seed + (seed << 5) + 3) & 0xFFFFFFFF
        vals[i] = ch
    out = struct.pack(f'<{n}I', *vals)
    if len(data) > n * 4:
        out += data[n*4:]
    return out


# --- PKWARE Data Compression Library (DCL) explode ---
# Standard tables from PKWARE DCL / StormLib / blast.c (Mark Adler)

_LIT_LEN_BITS = [
    11, 12, 12, 12, 12, 12, 12, 12, 12, 8, 7, 12, 12, 7, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 13, 12, 12, 12, 12, 12,
    4, 10, 8, 12, 10, 12, 10, 8, 7, 7, 8, 9, 7, 6, 7, 8,
    7, 6, 7, 7, 7, 7, 8, 7, 7, 8, 8, 12, 11, 7, 9, 11,
    12, 6, 7, 6, 6, 5, 7, 8, 8, 6, 11, 9, 6, 7, 6, 6,
    7, 11, 6, 6, 6, 7, 9, 8, 9, 9, 11, 8, 11, 9, 12, 8,
    12, 5, 6, 6, 6, 5, 6, 6, 6, 5, 11, 7, 5, 6, 5, 5,
    6, 10, 5, 5, 5, 5, 8, 7, 8, 8, 10, 11, 11, 12, 12, 12,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
]

_LIT_CODES = [
    0x0490, 0x0FE0, 0x07E0, 0x0BE0, 0x03E0, 0x0DE0, 0x05E0, 0x09E0,
    0x01E0, 0x00B8, 0x0062, 0x0EE0, 0x06E0, 0x0022, 0x0AE0, 0x02E0,
    0x0CE0, 0x04E0, 0x08E0, 0x00E0, 0x0F60, 0x0760, 0x0B60, 0x0360,
    0x0D60, 0x0560, 0x1240, 0x0960, 0x0160, 0x0E60, 0x0660, 0x0A60,
    0x000F, 0x0250, 0x0038, 0x0260, 0x0050, 0x0C60, 0x0390, 0x00D8,
    0x0042, 0x0002, 0x0058, 0x01B0, 0x007C, 0x0029, 0x003C, 0x0098,
    0x005C, 0x0009, 0x001C, 0x006C, 0x002C, 0x004C, 0x0018, 0x000C,
    0x0074, 0x00E8, 0x0068, 0x0460, 0x0090, 0x0034, 0x00B0, 0x0710,
    0x0860, 0x0031, 0x0054, 0x0011, 0x0021, 0x0017, 0x0014, 0x00A8,
    0x0028, 0x0001, 0x0310, 0x0130, 0x003E, 0x0064, 0x001E, 0x002E,
    0x0024, 0x0510, 0x000E, 0x0036, 0x0016, 0x0044, 0x0030, 0x00C8,
    0x01D0, 0x00D0, 0x0110, 0x0048, 0x0610, 0x0150, 0x0060, 0x0088,
    0x0FA0, 0x0007, 0x0026, 0x0006, 0x003A, 0x001B, 0x001A, 0x002A,
    0x000A, 0x000B, 0x0210, 0x0004, 0x0013, 0x0032, 0x0003, 0x001D,
    0x0012, 0x0190, 0x000D, 0x0015, 0x0005, 0x0019, 0x0008, 0x0078,
    0x00F0, 0x0070, 0x0290, 0x0410, 0x0010, 0x07A0, 0x0BA0, 0x03A0,
    0x0240, 0x1C40, 0x0C40, 0x1440, 0x0440, 0x1840, 0x0840, 0x1040,
    0x0040, 0x1F80, 0x0F80, 0x1780, 0x0780, 0x1B80, 0x0B80, 0x1380,
    0x0380, 0x1D80, 0x0D80, 0x1580, 0x0580, 0x1980, 0x0980, 0x1180,
    0x0180, 0x1E80, 0x0E80, 0x1680, 0x0680, 0x1A80, 0x0A80, 0x1280,
    0x0280, 0x1C80, 0x0C80, 0x1480, 0x0480, 0x1880, 0x0880, 0x1080,
    0x0080, 0x1F00, 0x0F00, 0x1700, 0x0700, 0x1B00, 0x0B00, 0x1300,
    0x0300, 0x1D00, 0x0D00, 0x1500, 0x0500, 0x1900, 0x0900, 0x1100,
    0x0100, 0x1E00, 0x0E00, 0x1600, 0x0600, 0x1A00, 0x0A00, 0x1200,
    0x0200, 0x1C00, 0x0C00, 0x1400, 0x0400, 0x1800, 0x0800, 0x1000,
    0x0000, 0x1FC0, 0x0FC0, 0x17C0, 0x07C0, 0x1BC0, 0x0BC0, 0x13C0,
    0x03C0, 0x1DC0, 0x0DC0, 0x15C0, 0x05C0, 0x19C0, 0x09C0, 0x11C0,
    0x01C0, 0x1EC0, 0x0EC0, 0x16C0, 0x06C0, 0x1AC0, 0x0AC0, 0x12C0,
    0x02C0, 0x1CC0, 0x0CC0, 0x14C0, 0x04C0, 0x18C0, 0x08C0, 0x10C0,
    0x00C0, 0x1F40, 0x0F40, 0x1740, 0x0740, 0x1B40, 0x0B40, 0x1340,
    0x0340, 0x1D40, 0x0D40, 0x1540, 0x0540, 0x1940, 0x0940, 0x1140,
    0x0140, 0x1E40, 0x0E40, 0x1640, 0x0640, 0x1A40, 0x0A40, 0x1240,
]

_LEN_BITS  = [3, 2, 3, 3, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 7, 7]
_LEN_CODES = [0x05, 0x03, 0x01, 0x06, 0x0A, 0x02, 0x0C, 0x14,
              0x04, 0x18, 0x08, 0x30, 0x10, 0x20, 0x40, 0x00]
_LEN_BASE  = [2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264]
_LEN_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]

_DIST_BITS = [
    2, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
]
_DIST_CODES = [
    0x03, 0x0D, 0x05, 0x19, 0x09, 0x11, 0x01, 0x3E,
    0x1E, 0x2E, 0x0E, 0x36, 0x16, 0x26, 0x06, 0x3A,
    0x1A, 0x2A, 0x0A, 0x32, 0x12, 0x22, 0x42, 0x02,
    0x7C, 0x3C, 0x5C, 0x1C, 0x6C, 0x2C, 0x4C, 0x0C,
    0x74, 0x34, 0x54, 0x14, 0x64, 0x24, 0x44, 0x04,
    0x78, 0x38, 0x58, 0x18, 0x68, 0x28, 0x48, 0x08,
    0xF0, 0x70, 0xB0, 0x30, 0xD0, 0x50, 0x90, 0x10,
    0xE0, 0x60, 0xA0, 0x20, 0xC0, 0x40, 0x80, 0x00,
]

def _build_lookup(bits_list, codes_list, max_bits):
    # Direct lookup table of size 1 << max_bits -> (symbol, bit_length)
    tbl = [None] * (1 << max_bits)
    for sym, (nb, code) in enumerate(zip(bits_list, codes_list)):
        step = 1 << nb
        for idx in range(code, 1 << max_bits, step):
            tbl[idx] = (sym, nb)
    return tbl

_LEN_TABLE  = _build_lookup(_LEN_BITS, _LEN_CODES, 7)
_DIST_TABLE = _build_lookup(_DIST_BITS, _DIST_CODES, 8)
_LIT_TABLE  = _build_lookup(_LIT_LEN_BITS, _LIT_CODES, 13)

def pkware_explode(data: bytes) -> bytes:
    if len(data) < 2:
        raise ValueError("PKWARE stream too short")
    lit_mode = data[0]
    dict_bits = data[1]
    if lit_mode not in (0, 1) or dict_bits not in (4, 5, 6):
        raise ValueError(f"Invalid PKWARE header: lit={lit_mode}, dict={dict_bits}")

    pos = 2
    n = len(data)
    bitbuf = 0
    bitcnt = 0

    def ensure(k):
        nonlocal pos, bitbuf, bitcnt
        while bitcnt < k and pos < n:
            bitbuf |= data[pos] << bitcnt
            pos += 1
            bitcnt += 8

    out = bytearray()
    dist_mask = (1 << dict_bits) - 1

    while True:
        ensure(1)
        is_copy = bitbuf & 1
        bitbuf >>= 1
        bitcnt -= 1

        if not is_copy:
            if lit_mode == 0:
                ensure(8)
                out.append(bitbuf & 0xFF)
                bitbuf >>= 8
                bitcnt -= 8
            else:
                ensure(13)
                sym, nb = _LIT_TABLE[bitbuf & 0x1FFF]
                bitbuf >>= nb
                bitcnt -= nb
                out.append(sym)
        else:
            ensure(7)
            lsym, lnb = _LEN_TABLE[bitbuf & 0x7F]
            bitbuf >>= lnb
            bitcnt -= lnb
            length = _LEN_BASE[lsym]
            extra = _LEN_EXTRA[lsym]
            if extra:
                ensure(extra)
                length += bitbuf & ((1 << extra) - 1)
                bitbuf >>= extra
                bitcnt -= extra
            if length == 519:
                break

            ensure(8)
            dsym, dnb = _DIST_TABLE[bitbuf & 0xFF]
            bitbuf >>= dnb
            bitcnt -= dnb
            if length == 2:
                ensure(2)
                dist = (dsym << 2) | (bitbuf & 3)
                bitbuf >>= 2
                bitcnt -= 2
            else:
                ensure(dict_bits)
                dist = (dsym << dict_bits) | (bitbuf & dist_mask)
                bitbuf >>= dict_bits
                bitcnt -= dict_bits
            dist += 1

            src = len(out) - dist
            if src < 0:
                raise ValueError(f"PKWARE invalid back-reference dist={dist}, out_len={len(out)}")
            # Byte-by-byte copy when overlapping
            if dist >= length:
                out.extend(out[src:src + length])
            else:
                for _ in range(length):
                    out.append(out[src])
                    src += 1

    return bytes(out)


class MPQArchive:
    def __init__(self, path: str):
        self.path = path
        self.f = open(path, 'rb')
        self.header_offset = self._find_header()
        self.f.seek(self.header_offset + 4)
        (self.header_size, self.archive_size, self.format_version,
         self.sector_size_shift, self.hash_table_offset, self.block_table_offset,
         self.hash_table_entries, self.block_table_entries) = struct.unpack('<IIHHIIII', self.f.read(28))
        self.sector_size = 512 << self.sector_size_shift

        # Read and decrypt hash table
        self.f.seek(self.header_offset + self.hash_table_offset)
        ht_raw = mpq_decrypt(self.f.read(self.hash_table_entries * 16), mpq_hash('(hash table)', 3))
        self.hash_table = [struct.unpack_from('<IIHH I', ht_raw, i * 16)
                           for i in range(self.hash_table_entries)]

        # Read and decrypt block table
        self.f.seek(self.header_offset + self.block_table_offset)
        bt_raw = mpq_decrypt(self.f.read(self.block_table_entries * 16), mpq_hash('(block table)', 3))
        self.block_table = [struct.unpack_from('<IIII', bt_raw, i * 16)
                            for i in range(self.block_table_entries)]

    def _find_header(self) -> int:
        self.f.seek(0, os.SEEK_END)
        fsize = self.f.tell()
        for off in range(0, min(fsize, 16 * 1024 * 1024), 512):
            self.f.seek(off)
            if self.f.read(4) == b'MPQ\x1a':
                return off
        raise ValueError(f"No MPQ header found in {self.path}")

    def close(self):
        self.f.close()

    def lookup(self, filename: str):
        name = filename.replace('/', '\\')
        mask = self.hash_table_entries - 1
        start = mpq_hash(name, 0) & mask
        hash_a = mpq_hash(name, 1)
        hash_b = mpq_hash(name, 2)
        idx = start
        while True:
            ha, hb, locale, platform, blk_idx = self.hash_table[idx]
            if blk_idx == 0xFFFFFFFF:
                return None
            if blk_idx != 0xFFFFFFFE and ha == hash_a and hb == hash_b:
                return blk_idx
            idx = (idx + 1) & mask
            if idx == start:
                return None

    def read_file(self, filename: str) -> bytes:
        blk_idx = self.lookup(filename)
        if blk_idx is None:
            raise FileNotFoundError(f"Not in MPQ: {filename}")
        file_pos, comp_size, file_size, flags = self.block_table[blk_idx]
        if not (flags & MPQ_FILE_EXISTS):
            raise FileNotFoundError(f"Block not marked exists: {filename}")
        if file_size == 0:
            return b''

        base_name = filename.replace('/', '\\').split('\\')[-1]
        key = mpq_hash(base_name, 3)
        if flags & MPQ_FILE_FIX_KEY:
            key = ((key + file_pos) ^ file_size) & 0xFFFFFFFF

        self.f.seek(self.header_offset + file_pos)
        raw = self.f.read(comp_size)

        if flags & MPQ_FILE_SINGLE_UNIT:
            if flags & MPQ_FILE_ENCRYPTED:
                raw = mpq_decrypt(raw, key)
            return self._decompress_sector(raw, file_size, flags)

        if not (flags & (MPQ_FILE_IMPLODE | MPQ_FILE_COMPRESS)):
            if flags & MPQ_FILE_ENCRYPTED:
                out = bytearray()
                num_sec = (file_size + self.sector_size - 1) // self.sector_size
                for s in range(num_sec):
                    chunk = raw[s * self.sector_size : (s + 1) * self.sector_size]
                    out.extend(mpq_decrypt(chunk, (key + s) & 0xFFFFFFFF))
                return bytes(out[:file_size])
            return raw[:file_size]

        # Sector offset table
        num_sec = (file_size + self.sector_size - 1) // self.sector_size
        tbl_bytes = (num_sec + 1) * 4
        tbl_raw = raw[:tbl_bytes]
        if flags & MPQ_FILE_ENCRYPTED:
            tbl_raw = mpq_decrypt(tbl_raw, (key - 1) & 0xFFFFFFFF)
        offsets = struct.unpack(f'<{num_sec + 1}I', tbl_raw)

        out = bytearray()
        for s in range(num_sec):
            s_start, s_end = offsets[s], offsets[s + 1]
            sec_raw = raw[s_start:s_end]
            if flags & MPQ_FILE_ENCRYPTED:
                sec_raw = mpq_decrypt(sec_raw, (key + s) & 0xFFFFFFFF)
            expected = min(self.sector_size, file_size - len(out))
            out.extend(self._decompress_sector(sec_raw, expected, flags))
        return bytes(out)

    def _decompress_sector(self, data: bytes, expected_size: int, flags: int) -> bytes:
        if len(data) == expected_size:
            return data
        if flags & MPQ_FILE_IMPLODE:
            return pkware_explode(data)
        if flags & MPQ_FILE_COMPRESS:
            comp_type = data[0]
            payload = data[1:]
            if comp_type == MPQ_COMP_ZLIB:
                return zlib.decompress(payload)
            if comp_type == MPQ_COMP_PKWARE:
                return pkware_explode(payload)
            raise NotImplementedError(f"Unsupported MPQ compression mask: 0x{comp_type:02x}")
        return data


if __name__ == '__main__':
    if len(sys.argv) < 2:
        print("Usage: mpq_extract.py <archive> [list|extract <file> <out>]")
        sys.exit(1)
    mpq = MPQArchive(sys.argv[1])
    cmd = sys.argv[2] if len(sys.argv) > 2 else 'info'
    if cmd == 'info':
        print(f"MPQ @ 0x{mpq.header_offset:x}: {mpq.block_table_entries} blocks, sector={mpq.sector_size}")
        flags_hist = {}
        for pos, cs, fs, fl in mpq.block_table:
            flags_hist[fl] = flags_hist.get(fl, 0) + 1
        for fl, cnt in sorted(flags_hist.items()):
            print(f"  flags=0x{fl:08x}: {cnt} files")
        if mpq.lookup('(listfile)') is not None:
            lf = mpq.read_file('(listfile)').decode('ascii', errors='replace').splitlines()
            print(f"  (listfile) has {len(lf)} entries:")
            for line in lf[:40]:
                print("   ", line)
        else:
            print("  No (listfile) in archive.")
    elif cmd == 'probe':
        for name in sys.argv[3:]:
            idx = mpq.lookup(name)
            if idx is not None:
                pos, cs, fs, fl = mpq.block_table[idx]
                print(f"  FOUND {name}: blk={idx}, size={fs}, comp={cs}, flags=0x{fl:08x}")
            else:
                print(f"  miss  {name}")
    elif cmd == 'extract':
        name, out_path = sys.argv[3], sys.argv[4]
        data = mpq.read_file(name)
        os.makedirs(os.path.dirname(out_path) or '.', exist_ok=True)
        with open(out_path, 'wb') as f:
            f.write(data)
        print(f"Extracted {name} -> {out_path} ({len(data)} bytes)")
    mpq.close()
