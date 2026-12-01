"""フーディーの柄。布に重ねる絵（色と、塗った所が 1 の透明度）を計算で作る。

絵は、体のまわりに円筒形に巻き付ける。横は向き（0 度が画面の右、90 度が手前）、縦は高さなので、塗料は真下へ垂れる。
上の段がフード、下の段が肩と胸。make_parts.py が .blend に埋め込む。
"""
import math

import numpy as np

W, HOOD_TOP, HOOD_H, TORSO_TOP, H = 690, -205, 320, 85, 440   # 単位は画素。絵は 1 画素あたり SCALE 点
SCALE, AXIS_Z = 3, -14
PINK, MINT, INK = (255, 44, 158), (70, 255, 186), (24, 12, 48)


def uv(x, y, z, torso, center=None):
    """顔の座標（右・下・手前が正）から、絵の中の位置。

    フードの縁の管は、細くて柄が横に伸びるので、center（管の中心）から横へ等倍で測る。
    """
    if center:
        u, v = uv(center[0], y, center[2], torso)
        return u - (x - center[0]) / W, v
    row = min(max(y, TORSO_TOP + 2), 205) - TORSO_TOP + HOOD_H if torso else min(max(y - HOOD_TOP, 0), HOOD_H - 2)
    return math.atan2(z - AXIS_Z, x) / (2 * math.pi) % 1, 1 - row / H


def wrap(dx):   # 左右の端をつなげる
    return (dx + W / 2) % W - W / 2


def smin(a, b, k):   # 2 つの形を、液体のようになめらかにつなぐ
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0, 1)
    return b + (a - b) * h - k * h * (1 - h)


def deg(a):
    return a / 360 * W


class Canvas:
    def __init__(self, back):
        self.x, self.y = np.meshgrid((np.arange(W * SCALE) + 0.5) / SCALE, (np.arange(H * SCALE) + 0.5) / SCALE)
        self.rgb = np.ones(self.x.shape + (3,)) * np.array(back) / 255
        self.a = np.zeros(self.x.shape)

    def fill(self, d, color, where=1.0):
        """d（形の縁までの距離。内側が負）の内側を塗る。"""
        m = np.clip(0.5 - d * SCALE, 0, 1) * where
        self.rgb += (np.array(color) / 255 - self.rgb) * m[..., None]
        self.a = np.maximum(self.a, m)

    def capsule(self, p, q, r):
        (x0, y0), (x1, y1) = p, q
        px, py, dx, dy = wrap(self.x - x0), self.y - y0, x1 - x0, y1 - y0
        f = np.clip((px * dx + py * dy) / max(1e-6, dx * dx + dy * dy), 0, 1)
        return np.hypot(px - f * dx, py - f * dy) - r

    def dots(self, pitch, radius):
        """1 列おきに半分ずらして並べた網点。radius は場所ごとの半径。"""
        pitch = W / round(W / pitch)   # 左右の端でずれないようにする
        grids = [np.hypot((self.x + s) % pitch - pitch / 2, (self.y + s) % pitch - pitch / 2) for s in (0, pitch / 2)]
        return np.minimum(*grids) - radius

    def pixels(self):
        return np.dstack([self.rgb, self.a])[::-1].astype(np.float32)   # Blender の絵は下の行から始まる


def drip():
    """ピンクとミントグリーンの蛍光塗料を上から垂らした、ポップアート風の柄。"""
    c = Canvas(MINT)

    def pour(top, base, wave, drips, part):
        """base は塗料の縁の高さ、drips は (向き, 先の高さ, 太さ)。先はしずくのようにふくらむ。"""
        t = 2 * math.pi * c.x / W
        edge = base - top + wave * (0.6 * np.sin(5 * t + base) + 0.4 * np.sin(11 * t + 2))
        d = c.y - edge
        for a, end, r in drips:
            end -= top
            grow = np.clip((c.y - edge) / np.maximum(8, end - edge), 0, 1)
            d = smin(d, np.hypot(wrap(c.x - deg(a)), np.maximum(0, c.y - end)) - r * (0.62 + 0.38 * grow ** 2), 6)
        return np.where(part, d, 99), c.y - edge

    def paint(d, depth, color, dark, shine, drips, top):
        c.fill(d - 1.6, INK, c.a > 0.5)   # 下の塗料との境目だけ、こい線を引く
        c.fill(d, dark)
        c.fill(d + 1.5, color)
        # 網点は上の広い塗りだけに付け、縁に近いほど大きくする。しずくには付けない
        c.fill(np.maximum(c.dots(9, 3.0 * np.clip(1 + depth / 34, 0, 1) - 0.5), np.maximum(d + 3, depth + 3)), dark)
        for a, end, r in drips:   # しずくのつや
            x, y = deg(a) - 0.36 * r, end - top
            c.fill(np.maximum(c.capsule((x, y - 1.5 * r), (x, y - 0.2 * r), 0.17 * r + 0.4), d + 1.5), shine)

    def blots(spots, color, dark, top, part):   # 飛び散ったしずく
        for a, y, r in spots:
            d = np.where(part, c.capsule((deg(a), y - top), (deg(a), y - top + 0.4 * r), r), 99)
            c.fill(d, dark)
            c.fill(d + 1.1, color)

    def around(start, step, count, y, swing, r):   # 背中側
        return [(start + step * i, y + swing * math.sin(2.2 * i), r + i % 2) for i in range(count)]

    pink, mint = (PINK, (214, 0, 122), (255, 226, 244)), (MINT, (0, 190, 148), (238, 255, 248))
    hood = (HOOD_TOP, c.y < HOOD_H, 12)
    body = (TORSO_TOP - HOOD_H, c.y >= HOOD_H, 3)
    layers = (
        (hood, -58, mint, [(5, 58, 7), (17, 30, 6), (26, 74, 8), (41, 6, 6), (56, -38, 6), (122, -46, 6), (137, -2, 7),
                           (151, 44, 7), (161, 84, 8), (174, 36, 7)] + around(188, 14, 12, 10, 50, 7)),
        (hood, -88, pink, [(11, 22, 8), (22, -14, 6), (33, 34, 7), (48, -34, 6), (66, -74, 5), (112, -78, 5), (130, -20, 6),
                           (144, 10, 8), (156, -18, 6), (168, 50, 8), (179, -10, 7)] + around(194, 15, 11, -14, 38, 7)),
        (body, 113, mint, [(8, 136, 5), (24, 146, 6), (41, 131, 4.5), (58, 151, 6), (84, 137, 5), (97, 128, 4), (119, 144, 6),
                           (134, 130, 4.5), (149, 154, 6), (165, 138, 5)] + around(184, 17, 10, 136, 10, 5)),
        (body, 107, pink, [(16, 128, 5), (33, 139, 6), (50, 124, 4.5), (66, 133, 5), (90, 124, 5), (113, 126, 4.5), (127, 138, 6),
                           (142, 124, 4.5), (157, 132, 5.5), (173, 126, 5)] + around(190, 17, 10, 124, 8, 5)))
    for (top, part, wave), base, colors, drips in layers:
        paint(*pour(top, base, wave, drips, part), *colors, drips, top)
    for (top, part, _), (color, dark, _), spots in (
            (hood, pink, [(13, 50, 4), (21, 62, 2.4), (33, 62, 3.6), (8, 84, 3), (146, 70, 3.4), (168, 74, 4.2), (154, 98, 2.6)]),
            (hood, mint, [(40, 46, 3), (19, 92, 3), (142, 58, 2.6), (176, 62, 3)]),
            (body, pink, [(45, 146, 2.6), (72, 147, 2.2), (104, 143, 2.6), (140, 148, 3), (17, 150, 2.4)]),
            (body, mint, [(34, 152, 2), (92, 150, 2.4), (128, 154, 2.4)])):
        blots(spots, color, dark, top, part)
    return c.pixels()


def halftone():
    """下へ行くほど大きくなる黄色い網点と、水色のギザギザの帯。"""
    yellow, cyan = (255, 214, 40), (40, 214, 255)
    c = Canvas(yellow)
    grow = np.where(c.y < HOOD_H, (c.y - 70) / 250, (c.y - HOOD_H - 12) / 60)
    c.fill(c.dots(15, 5 * np.clip(grow, 0, 1) - 0.6), yellow)
    saw = 4 * np.abs((c.x * 15 / W) % 1 - 0.5) - 1   # -1〜1 のギザギザ
    for level, height, half in ((18 - HOOD_TOP, 12, 8), (132 - TORSO_TOP + HOOD_H, 5, 4.5)):
        d = np.abs(c.y - level - height * saw) - half
        c.fill(d - 2.5, INK)
        c.fill(d, cyan)
    return c.pixels()


def circuit():
    """布に沿って下りる、電子回路の線。"""
    green, pale = (60, 255, 140), (214, 255, 232)
    c, rng = Canvas(green), np.random.default_rng(7)
    for top, bottom, count, r in ((20, HOOD_H - 14, 46, 1.2), (HOOD_H + 14, H - 10, 26, 0.9)):
        for i in range(count):
            x, y = (i + 0.5) * W / count + rng.uniform(-3, 3), top + rng.uniform(0, 0.55) * (bottom - top)
            pads, lines = [(x, y)], []
            for _ in range(rng.integers(1, 4)):   # まっすぐ下り、斜めにずれる
                jog = rng.choice((-1, 1)) * rng.uniform(5, 12)
                for dx, dy in ((0, rng.uniform(0.07, 0.2) * (bottom - top)), (jog, abs(jog))):
                    if y + dy < bottom:
                        lines.append(((x, y), (x + dx, y + dy)))
                        x, y = x + dx, y + dy
            pads.append((x, y))
            for p, q in lines:
                c.fill(c.capsule(p, q, r), green)
            for p in pads:
                c.fill(np.abs(c.capsule(p, p, 2.6 * r)) - 0.9 * r, pale)
    return c.pixels()


PATTERNS = {1: ("蛍光ドリップ", drip), 2: ("ハーフトーン", halftone), 3: ("回路", circuit)}   # cloth のスライダーで選ぶ
