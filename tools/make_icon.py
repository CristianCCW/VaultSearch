"""Draws packaging/vaultsearch.ico. Needs only Python."""
import math, struct, zlib
def pixel(x, y):
    cx, cy = min(max(x, .22), .78), min(max(y, .22), .78)
    if (x - cx) ** 2 + (y - cy) ** 2 > .04: return (0, 0, 0, 0)
    d = math.hypot(x - .45, y - .43)
    u, v = ((x - .62) + (y - .60)) / math.sqrt(2), ((x - .62) - (y - .60)) / math.sqrt(2)
    if .17 <= d <= .27 or (0 <= u <= .26 and abs(v) <= .055): return (255, 255, 255, 255)
    return (111, 207, 178, 255) if d < .17 else (11, 95, 75, 255)
def png(n):
    raw = b""
    for y in range(n):
        raw += b"\0"
        for x in range(n):
            s = [pixel((x + (i + .5) / 4) / n, (y + (j + .5) / 4) / n) for i in range(4) for j in range(4)]
            a = sum(p[3] for p in s)
            raw += bytes([*(round(sum(p[c] * p[3] for p in s) / a) if a else 0 for c in range(3)), round(a / 16)])
    chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
images = [(n, png(n)) for n in (16, 24, 32, 48, 64, 256)]
head, body, start = struct.pack("<HHH", 0, 1, len(images)), b"", 6 + 16 * len(images)
for n, p in images:
    head += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(p), start + len(body))
    body += p
open("packaging/vaultsearch.ico", "wb").write(head + body)
