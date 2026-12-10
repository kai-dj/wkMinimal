#!/usr/bin/env python3
"""Reader for Worms Armageddon DIR archives (Gfx.dir etc.).

Format (reverse engineered 2026-11-23):
  0x00  "DIR\\x1a"
  0x04  u32 file size
  0x08  u32 offset of the table of contents (TOC)
  TOC:  u32 (=0x0a), 1024 × u32 hash bucket heads (relative to TOC start, 0 = empty),
        then entries: u32 next (relative), u32 offset, u32 length, name\\0, padded to 4 bytes

Usage: wadir.py <file.dir> [ls | x <name> <target>]
"""
import struct
import sys
from pathlib import Path


def read_dir(path):
    """Returns {file name: bytes} for all files in the archive."""
    b = Path(path).read_bytes()
    assert b[:4] == b"DIR\x1a", "not a DIR archive"
    toc = struct.unpack_from("<I", b, 8)[0]
    p = toc + 4 + 1024 * 4
    files = {}
    while p + 12 <= len(b):
        _next, off, length = struct.unpack_from("<III", b, p)
        end = b.index(b"\0", p + 12)
        name = b[p + 12:end].decode("latin-1")
        if not name:
            break
        files[name] = b[off:off + length]
        p = (end + 1 + 3) & ~3
    return files


if __name__ == "__main__":
    files = read_dir(sys.argv[1])
    cmd = sys.argv[2] if len(sys.argv) > 2 else "ls"
    if cmd == "ls":
        for n, d in files.items():
            print(f"{len(d):8d}  {d[:4]!r:12}  {n}")
    elif cmd == "x":
        Path(sys.argv[4]).write_bytes(files[sys.argv[3]])
