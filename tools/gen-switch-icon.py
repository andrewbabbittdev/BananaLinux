# gen-switch-icon.py <out.png>: the Nintendo Switch's shelf icon, 64x64, in the 3/4 view of the other consoles': handheld
# mode with its neon blue and red Joy-Con, each pixel read back from a flat drawing of the face
import struct
import sys
import zlib

W, H, DEPTH = 58, 28, 4
# the face's top left corner, then how far one of its pixels moves right and down on the icon. The GBA icon's angle:
# level edges drop 1 in 5 (XY / XX), upright ones lean 1 in 6 (YX / YY)
X0, Y0, XX, XY, YX, YY = 8.0, 11.0, 0.90, 0.18, -0.157, 0.94
BLUE, RED, BODY, KEY = (0, 186, 224), (255, 88, 88), (58, 62, 70), (28, 30, 36)
OUTLINE = (26, 28, 44, 255)  # the other icons'


def near(u, v, x, y, r):
    return (u - x) ** 2 + (v - y) ** 2 <= r * r


def face(u, v):
    """The colour of the flat face at u, v, or None outside it."""
    if not (0 <= u < W and 0 <= v < H):
        return None
    side = min(u, W - u)  # from the nearer end
    if side < 13:
        r = 9
        if side < r and (v < r or v > H - r) and not near(side, v, r, r if v < r else H - r, r):
            return None
        stick_y, keys_y = (8, 19) if u < W / 2 else (19, 8)
        if near(side, v, 6.5, stick_y, 2.2):
            return (96, 102, 112)
        if near(side, v, 6.5, stick_y, 3.6) or any(near(side, v, 6.5 + x, keys_y + y, 1.4)
                                                   for x, y in ((0, -3), (-3, 0), (3, 0), (0, 3))):
            return KEY
        return BLUE if u < W / 2 else RED
    if side < 14:
        return KEY
    if side < 16 or v < 3 or v >= H - 3:
        return BODY
    return (140, 194, 226) if u + v < 34 else (92, 148, 190)


def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))


def main(out):
    det = XX * YY - YX * XY
    front = {}
    for y in range(64):
        for x in range(64):
            hits = []
            for i in range(16):  # one sample a pixel left the tilted edges and buttons ragged
                px, py = x + (i % 4 + 0.5) / 4 - X0, y + (i // 4 + 0.5) / 4 - Y0
                c = face((px * YY - py * YX) / det, (py * XX - px * XY) / det)
                if c:
                    hits.append(c)
            if len(hits) >= 8:
                front[x, y] = tuple(sum(n) // len(hits) for n in zip(*hits))
    pixels = {}
    for k in range(DEPTH, 0, -1):  # the side, darker, under the face
        for (x, y), c in front.items():
            pixels[x, y + k] = tuple(n * (50 if k > 1 else 70) // 100 for n in c)
    pixels.update(front)
    rgba = {xy: c + (255,) for xy, c in pixels.items()}
    for x, y in pixels:
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            rgba.setdefault((x + dx, y + dy), OUTLINE)
    rows = b''.join(b'\0' + bytes(n for x in range(64) for n in rgba.get((x, y), (0, 0, 0, 0))) for y in range(64))
    with open(out, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 64, 64, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


main(sys.argv[1])
