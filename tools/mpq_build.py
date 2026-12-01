#!/usr/bin/env python3
"""
Minimal pure-Python MPQ v0 archive builder (uncompressed, unencrypted files).
Used to create patch_rt.mpq containing font/font.gid, font/font.clh, and font/*.fnt.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mpq_extract import CRYPT_TABLE, mpq_hash, MPQ_FILE_EXISTS


def mpq_encrypt(data: bytes, key: int) -> bytes:
    n = len(data) // 4
    vals = list(struct.unpack(f'<{n}I', data[:n * 4]))
    seed = 0xEEEEEEEE
    for i in range(n):
        seed = (seed + CRYPT_TABLE[0x400 + (key & 0xFF)]) & 0xFFFFFFFF
        ch = vals[i]
        vals[i] = (ch ^ ((key + seed) & 0xFFFFFFFF)) & 0xFFFFFFFF
        key = ((((~key) << 21) + 0x11111111) | (key >> 11)) & 0xFFFFFFFF
        seed = (ch + seed + (seed << 5) + 3) & 0xFFFFFFFF
    return struct.pack(f'<{n}I', *vals)


def build_mpq(entries, out_path: str):
    """entries: list of (mpq_name, bytes_data)"""
    hash_entries = 16
    while hash_entries < len(entries) * 2:
        hash_entries <<= 1
    mask = hash_entries - 1

    # Hash table: (hash_a, hash_b, locale, platform, block_index)
    hash_table = [(0xFFFFFFFF, 0xFFFFFFFF, 0xFFFF, 0xFFFF, 0xFFFFFFFF)] * hash_entries
    block_table = []

    header_size = 32
    data_chunks = []
    cur_off = header_size

    for blk_idx, (mpq_name, payload) in enumerate(entries):
        name = mpq_name.replace('/', '\\')
        h0 = mpq_hash(name, 0) & mask
        ha = mpq_hash(name, 1)
        hb = mpq_hash(name, 2)
        idx = h0
        while hash_table[idx][4] != 0xFFFFFFFF:
            idx = (idx + 1) & mask
        hash_table[idx] = (ha, hb, 0, 0, blk_idx)

        block_table.append((cur_off, len(payload), len(payload), MPQ_FILE_EXISTS))
        data_chunks.append(payload)
        cur_off += len(payload)

    hash_table_off = cur_off
    ht_raw = b''.join(struct.pack('<IIHHI', *e) for e in hash_table)
    ht_enc = mpq_encrypt(ht_raw, mpq_hash('(hash table)', 3))

    block_table_off = hash_table_off + len(ht_enc)
    bt_raw = b''.join(struct.pack('<IIII', *e) for e in block_table)
    bt_enc = mpq_encrypt(bt_raw, mpq_hash('(block table)', 3))

    archive_size = block_table_off + len(bt_enc)
    header = struct.pack('<4sIIHHIIII',
                         b'MPQ\x1a', header_size, archive_size, 0, 3,
                         hash_table_off, block_table_off, hash_entries, len(block_table))

    os.makedirs(os.path.dirname(out_path) or '.', exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(header)
        for c in data_chunks:
            f.write(c)
        f.write(ht_enc)
        f.write(bt_enc)
    print(f"[mpq_build] Wrote {out_path}: {len(entries)} files, {archive_size} bytes")


if __name__ == '__main__':
    if len(sys.argv) < 3:
        print("Usage: mpq_build.py <out.mpq> <mpq_name=local_file> ...")
        sys.exit(1)
    out_mpq = sys.argv[1]
    items = []
    for spec in sys.argv[2:]:
        mname, lpath = spec.split('=', 1)
        with open(lpath, 'rb') as f:
            items.append((mname, f.read()))
    build_mpq(items, out_mpq)
