# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

import os
import struct
import sys

def _lz4_block(src, pos, end, out):

    while pos < end:
        token = src[pos]
        pos += 1
        lit = token >> 4
        if lit == 15:
            while True:
                b = src[pos]
                pos += 1
                lit += b
                if b != 255:
                    break
        out += src[pos:pos + lit]
        pos += lit
        if pos >= end:
            break
        off = src[pos] | (src[pos + 1] << 8)
        pos += 2
        mlen = token & 15
        if mlen == 15:
            while True:
                b = src[pos]
                pos += 1
                mlen += b
                if b != 255:
                    break
        mlen += 4
        start = len(out) - off
        if off >= mlen:
            out += out[start:start + mlen]
        else:
            for k in range(mlen):
                out.append(out[start + k])
    return out

def lz4_frame_decompress(src):
    if struct.unpack_from("<I", src, 0)[0] != 0x184D2204:
        raise ValueError("not an LZ4 frame")
    flg = src[4]
    pos = 6
    content_size = (flg >> 3) & 1
    block_checksum = (flg >> 4) & 1
    dict_id = flg & 1
    if content_size:
        pos += 8
    if dict_id:
        pos += 4
    pos += 1
    out = bytearray()
    while True:
        size = struct.unpack_from("<I", src, pos)[0]
        pos += 4
        if size == 0:
            break
        raw = size & 0x80000000
        size &= 0x7FFFFFFF
        if raw:
            out += src[pos:pos + size]
        else:
            _lz4_block(src, pos, pos + size, out)
        pos += size
        if block_checksum:
            pos += 4
    return bytes(out)

class BSA:
    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        h = self.f.read(36)
        magic, ver, off, flags, nfold, nfile, lfold, lfile, fflags = struct.unpack("<4s8I", h)
        if magic != b"BSA\0" or ver != 105:
            raise ValueError("not a BSA v105")
        self.flags = flags
        self.compressed = bool(flags & 4)
        self.embed = bool(flags & 0x100)
        f = self.f
        folders = []
        for _ in range(nfold):
            hsh, count, _pad, offset = struct.unpack("<QIIQ", f.read(24))
            folders.append(count)
        self.files = {}
        records = []
        for count in folders:
            n = f.read(1)[0]
            fname = f.read(n)[:-1].decode("latin1")
            for _ in range(count):
                hsh, size, offset = struct.unpack("<QII", f.read(16))
                records.append((fname, size, offset))
        names = f.read(lfile).split(b"\0")
        for (folder, size, offset), name in zip(records, names):
            key = (folder + "\\" + name.decode("latin1")).lower()
            self.files[key] = (size, offset)

    @staticmethod
    def norm(p):
        return p.replace("/", "\\").lower().strip("\\")

    def read(self, path):
        size, offset = self.files[self.norm(path)]
        comp = self.compressed
        if size & 0x40000000:
            comp = not comp
        size &= 0x3FFFFFFF
        self.f.seek(offset)
        data = self.f.read(size)
        if self.embed:
            n = data[0]
            data = data[1 + n:]
        if comp:
            orig = struct.unpack_from("<I", data, 0)[0]
            out = lz4_frame_decompress(data[4:])
            if len(out) != orig:
                raise ValueError(f"size mismatch {path}: {len(out)} != {orig}")
            return out
        return data

def main(argv):
    bsa = BSA(argv[1])
    cmd = argv[2]
    if cmd == "list":
        sub = argv[3].lower() if len(argv) > 3 else ""
        for k in sorted(bsa.files):
            if sub in k:
                print(k)
    elif cmd == "extract":
        out_dir = argv[3]
        for p in argv[4:]:
            data = bsa.read(p)
            dest = os.path.join(out_dir, *BSA.norm(p).split("\\"))
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with open(dest, "wb") as fh:
                fh.write(data)
            print(f"{p} -> {dest} ({len(data)} bytes)")
    else:
        raise SystemExit("missing arguments")

if __name__ == "__main__":
    main(sys.argv)
