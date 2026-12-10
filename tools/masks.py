#!/usr/bin/env python3
"""Collision masks of W:A: Gfx.dir → masks.img → ASCII + PNG.

masks.img (IMG\\x1a, 8 bpp, 1 palette colour, Team17-compressed, 512×64) holds the game's
collision shapes as pixels (worm 9×16 = worms2d.info User:Etho/Physics Engine, confirmed).
Usage: masks.py <W:A folder>/DATA/Gfx/Gfx.dir [out dir]   (out dir default: this folder)
"""
import struct, sys, zlib
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))   # wadir.py (from wkHatFun) next to this file
import wadir  # noqa: E402

def read_img(d):
    """IMG\\x1a → (width, height, bytes per pixel index)."""
    assert d[:4] == b"IMG\x1a"
    p = 8
    bpp, flags = d[p], d[p + 1]; p += 2
    if flags & 0x80:
        n = struct.unpack_from("<H", d, p)[0]; p += 2 + 3 * n
    w, h = struct.unpack_from("<HH", d, p); p += 4
    src, size = d[p:], w * h * bpp // 8
    if not flags & 0x40:
        return w, h, src[:size]
    out, i = bytearray(), 0                     # Team17 LZ: literal < 0x80, else back reference
    while i < len(src):
        c = src[i]; i += 1
        if not c & 0x80:
            out.append(c); continue
        a1, a2 = (c >> 3) & 15, ((c << 8) | src[i]) & 0x7FF; i += 1
        if a1 == 0:
            if a2 == 0: break
            cnt, off = src[i] + 18, a2; i += 1
        else:
            cnt, off = a1 + 2, a2 + 1
        for _ in range(cnt): out.append(out[-off])
    return w, h, bytes(out[:size])

def png(path, w, h, px):
    raw = b"".join(b"\0" + bytes(255 if px[y * w + x] else 0 for x in range(w)) for y in range(h))
    chunk = lambda t, b: struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    gfx = Path(sys.argv[1])
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).resolve().parents[1]
    w, h, px = read_img(wadir.read_dir(str(gfx))["masks.img"])
    png(out / "masks.png", w, h, px)
    lines = [f"masks.img from {gfx.name}: {w}x{h}, X = solid. Blocks = column runs with pixels; one block can hold several masks.", ""]
    x = 0
    while x < w:
        if not any(px[y * w + x] for y in range(h)): x += 1; continue
        a = x
        while x < w and any(px[y * w + x] for y in range(h)): x += 1
        ys = [y for y in range(h) if any(px[y * w + c] for c in range(a, x))]
        lines.append(f"== x {a}..{x - 1} ({x - a} wide), y {ys[0]}..{ys[-1]}")
        lines += ["".join("X" if px[y * w + c] else "." for c in range(a, x)) for y in range(ys[0], ys[-1] + 1)]
        lines.append("")
    (out / "masks.txt").write_text("\n".join(lines))
    print(f"{w}x{h} → {out / 'masks.png'}, {out / 'masks.txt'}")

if __name__ == "__main__":
    main()
