"""顔のモデルに、外装・頭部パーツ・アクセサリーの候補を足す。

  blender --background --factory-startup --python make_parts.py -- <出力 .blend> [画像のフォルダー]

候補は 1 つずつコレクションに分けてあり、アウトライナーのチェックで出し入れする。
座標は face3d.cpp と同じ（右・下・手前が正、単位は画素）。顔は face_design.py の案を使う。出力がすでにあれば上書きしない。
"""
import math
import os
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cloth_paint  # noqa: E402
import face_design  # noqa: E402
import make_face as mf  # noqa: E402

face_design.use()
A, B, C = mf.A, mf.B, mf.C
TINTS = {"shade": ((10, 6, 34), 0.90), "monitor": ((40, 255, 120), 0.55)}   # 半透明の色と、一番濃いところの濃さ
mf.RAMPS.update({
    "hoodie": [(0, 5, 6, 12), (90, 17, 19, 31), (190, 52, 58, 82), (255, 92, 102, 134)],
    "hoodie_rim": [(0, 12, 14, 24), (110, 36, 40, 58), (190, 60, 66, 90), (255, 88, 98, 128)],
    "lash": [(0, 22, 16, 44), (255, 22, 16, 44)],   # 閉じた目と同じ色
    "lining": [(0, 7, 5, 14), (150, 18, 14, 32), (255, 30, 24, 50)],
    "led": [(0, 18, 82, 70), (110, 58, 160, 84), (190, 138, 216, 98), (255, 236, 255, 190)],
    "neon": [(0, 16, 110, 60), (140, 70, 235, 120), (255, 222, 255, 228)],
    # 金属は、途中に暗い帯をはさんで映り込みらしく見せる
    "steel": [(0, 40, 44, 78), (85, 104, 112, 150), (135, 196, 206, 226), (165, 132, 142, 176), (205, 214, 224, 240), (255, 255, 255, 255)],
    "brass": [(0, 84, 44, 34), (85, 168, 100, 40), (135, 246, 196, 92), (165, 206, 138, 54), (205, 255, 220, 124), (255, 255, 252, 226)],
    # 電池の帯（58〜60 番）。赤（26 番）は、電池切れの警告に見えるので置き換える
    "gold": [(0, 92, 52, 20), (85, 176, 118, 30), (135, 255, 214, 92), (165, 204, 146, 44), (205, 255, 232, 140), (255, 255, 254, 232)],
    "bronze": [(0, 58, 30, 18), (85, 128, 78, 34), (135, 222, 164, 92), (165, 146, 94, 46), (205, 238, 192, 126), (255, 255, 246, 218)],
    "umber": [(0, 44, 24, 18), (85, 96, 60, 38), (135, 186, 132, 86), (165, 110, 70, 44), (205, 204, 156, 110), (255, 255, 238, 208)],
    "teal": [(0, 12, 66, 92), (110, 28, 150, 164), (190, 84, 210, 206), (255, 220, 255, 246)],
    "dark": [(0, 22, 18, 42), (130, 62, 58, 96), (200, 110, 108, 152), (255, 220, 224, 246)],
    "brown": [(0, 66, 36, 46), (110, 142, 88, 70), (190, 196, 138, 100), (255, 248, 216, 170)],
    "pink": [(0, 140, 48, 96), (110, 232, 108, 142), (190, 255, 160, 178), (255, 255, 232, 236)],
    "green": [(0, 18, 82, 70), (110, 58, 160, 84), (190, 138, 216, 98), (255, 236, 255, 190)],
    "ivory": [(0, 120, 84, 92), (110, 214, 178, 140), (190, 250, 232, 190), (255, 255, 254, 240)],
    "red": [(0, 92, 18, 52), (110, 196, 44, 70), (190, 240, 92, 92), (255, 255, 214, 200)],
})


# ---------- 形の道具（どれも頂点と面を返す） ----------
def loft(sections, segs, closed=False):
    """断面（中心, 横の向きと半径, 縦の向きと半径）を順につなぐ。閉じないときは両端をふさぐ。"""
    verts = []
    for c, u, v in sections:
        for j in range(segs):
            a = 2 * math.pi * j / segs
            verts.append(Vector(c) + Vector(u) * math.cos(a) + Vector(v) * math.sin(a))
    n = len(sections)
    faces = [(i * segs + j, i * segs + (j + 1) % segs, (i + 1) % n * segs + (j + 1) % segs, (i + 1) % n * segs + j)
             for i in range(n if closed else n - 1) for j in range(segs)]
    if not closed:
        faces += [tuple(range(segs)), tuple(range((n - 1) * segs, n * segs))]
    return verts, faces


def tube(points, radius, segs=6, closed=False):
    """折れ線に沿った管。radius は数か、点ごとの並び。"""
    pts, out, n = [Vector(p) for p in points], [], len(points)
    side = None
    for i, p in enumerate(pts):
        ahead = pts[(i + 1) % n] if closed or i + 1 < n else p
        behind = pts[i - 1] if closed or i > 0 else p
        d = (ahead - behind).normalized()
        ref = side if side is not None else (Vector((0, 0, 1)) if abs(d.z) < 0.8 else Vector((1, 0, 0)))
        side = (ref - d * ref.dot(d)).normalized()   # 前の断面の向きを引き継ぎ、ねじれを防ぐ
        r = radius if isinstance(radius, (int, float)) else radius[i]
        out.append((p, side * r, d.cross(side) * r))
    return loft(out, segs, closed)


def blob(at, size, roll=0.0, rings=6, segs=12):
    """楕円球。roll は画面の中での回転（度、時計回りが正）。"""
    m = Matrix.Rotation(math.radians(roll), 3, "Z")
    sec = []
    for i in range(rings + 1):
        p = math.pi * (0.04 + 0.92 * i / rings)
        r = math.sin(p)
        sec.append((Vector(at) + m @ Vector((0, -math.cos(p) * size[1], 0)),
                    m @ Vector((r * size[0], 0, 0)), Vector((0, 0, r * size[2]))))
    return loft(sec, segs)


def turned(profile, segs, frame):
    """(軸の上の位置, 半径) の並びを軸のまわりに回した形。segs が 6 なら六角。frame は位置と向き。"""
    o, axis, u, v = frame
    return loft([(o + axis * h, u * r, v * r) for h, r in profile], segs)


def frame(at, axis):
    """at を通り axis に向かう軸。u と v は、それに垂直な 2 方向。"""
    axis = Vector(axis).normalized()
    u = (Vector((0, 0, 1)) - axis * axis.z).normalized()
    return Vector(at), axis, u, axis.cross(u)


def leaf(path, widths, depths, segs=10):
    """正面から見て幅のある、平たい形。path は中心線、widths は正面での半分の幅、depths は奥行きの半分。"""
    pts, out = [Vector(p) for p in path], []
    for i, p in enumerate(pts):
        d = pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]
        out.append((p, Vector((-d.y, d.x, 0)).normalized() * widths[i], Vector((0, 0, depths[i]))))
    return loft(out, segs)


def rbox(at, a, b, c, segs=12):
    """角の丸い箱。a, b, c は 3 方向の半分の大きさ。"""
    def corner(v):
        return math.copysign(abs(v) ** 0.45, v)
    verts = []
    for h, k in ((-1, 0.82), (-0.8, 1), (0.8, 1), (1, 0.82)):
        for j in range(segs):
            t = 2 * math.pi * j / segs
            verts.append(Vector(at) + a * h + b * (k * corner(math.cos(t))) + c * (k * corner(math.sin(t))))
    faces = [(i * segs + j, i * segs + (j + 1) % segs, (i + 1) * segs + (j + 1) % segs, (i + 1) * segs + j)
             for i in range(3) for j in range(segs)]
    return verts, faces + [tuple(range(segs)), tuple(range(3 * segs, 4 * segs))]


def on_head(a, psi, scale=1.0):
    """頭の表面の点。psi は正面からの角度、a は画面の中での角度。scale で外へ広げる。"""
    cx, cy = math.cos(a), math.sin(a)
    q = math.sin(psi) ** (2 / 3) / (abs(cx) ** 3 + abs(cy) ** 3) ** (1 / 3)
    return (cx * q * A * scale, cy * q * B * scale, math.cos(psi) * C * scale)


def cover(window, scale, lip, rings=7):
    """頭の外側を包む殻。window より正面側は開ける（数が大きいほど広く開く）。"""
    psi0 = math.asin(window ** 1.5)
    steps = [(psi0, 1.005), (psi0, scale * 0.985), (psi0 + lip, scale)]
    steps += [(psi0 + lip + (math.pi * 0.74 - psi0 - lip) * i / rings, scale) for i in range(1, rings + 1)]
    segs = mf.SEGS
    verts = [on_head(2 * math.pi * j / segs, p, s) for p, s in steps for j in range(segs)]
    faces = [(i * segs + j, i * segs + (j + 1) % segs, (i + 1) * segs + (j + 1) % segs, (i + 1) * segs + j)
             for i in range(len(steps) - 1) for j in range(segs)]
    return verts, faces


def ring(window, scale, radius, segs=6):
    psi = math.asin(window ** 1.5)
    n = mf.SEGS
    return tube([on_head(2 * math.pi * j / n, psi, scale) for j in range(n)], radius, segs, True)


# ---------- 候補。(部品の名前, 材質, 形) の並び ----------
def both(fn):
    return [item for side in (-1, 1) for item in fn(side, "L" if side < 0 else "R")]


def panels():
    def arc(a, p0, p1):
        return [on_head(a, p0 + (p1 - p0) * i / 7, 1.008) for i in range(8)]
    psi = math.asin(0.91 ** 1.5)
    out = [("SeamRing", "dark", ring(0.91, 1.006, 1.3, 4))]
    for n, deg in enumerate((-90, -35, 35, 145, 215)):
        out.append((f"Seam{n + 1}", "dark", tube(arc(math.radians(deg), psi, psi + 0.75), 1.3, 4)))
    for n, deg in enumerate((-135, -45, 45, 135)):   # 顔の四隅の内側
        out.append((f"Bolt{n + 1}", "stem", blob(on_head(math.radians(deg), math.asin(0.82 ** 1.5), 1.01), (3.6, 3.6, 2.6), rings=4, segs=8)))
    return out


def bat_dip(p):
    """電池の下だけ 1 に近づく。フードをへこませて、電池を見せる。"""
    w = min(1, max(0, (70 - abs(p[0])) / 30)) if p[1] < 0 and p[2] > -32 else 0
    return w * w * (3 - 2 * w)


def hood_shell(window, scale, lip, rim_scale, rim_r, dip, rim_dip):
    verts, faces = cover(window, scale, lip)
    psi, n = math.asin((window + 0.005) ** 1.5), mf.SEGS
    rim = [Vector(on_head(2 * math.pi * j / n, psi, rim_scale)) for j in range(n)]
    return ([Vector(v) * (1 - dip * bat_dip(v)) for v in verts], faces), tube(
        [p * (1 - rim_dip * bat_dip(p)) for p in rim], [rim_r + (2 - rim_r) * bat_dip(p) for p in rim], 6, True)


def hood():
    shell, rim = hood_shell(0.91, 1.075, 0.06, 1.05, 5.5, 0.055, 0.035)
    return [("Hood", "brown", shell), ("HoodRim", "ivory", rim)] + both(lambda s, t: [
        (f"HoodEar.{t}", "brown", blob((s * 70, -88, 2), (20, 19, 10), s * 20)),
        (f"HoodEarIn.{t}", "ivory", blob((s * 70, -88, 8), (12, 11, 6), s * 20, 5, 10))])


def tint(lift, strength):
    """顔の表面に重ねる半透明の色。strength(x, y) が濃さ（0〜1）。"""
    verts, faces = mf.head()
    verts = [Vector(v) * lift for v in verts[:1 + 11 * mf.SEGS]]
    return verts, [f for f in faces if max(f) < len(verts)], [min(1, max(0, strength(v.x, v.y))) for v in verts]


# フーディーの 5 案。hood のスライダーで選ぶ。採用は 4（47 番）。左右が非対称なところを残す。
# w, top, low: 外側の半分の幅・頂点の高さ・下の高さ / q: 小さいほど頂点がとがる / ow, otop: 開いた所の半分の幅・高さ
# lean: 頂点を横へ倒す長さ / droop: 倒した先を下げる長さ
HOODS = {
    1: dict(name="とんがりローブ", w=134, top=178, q=1.12, ow=100, otop=142),
    2: dict(name="ゆったりパーカー", w=142, top=156, q=1.55, ow=103, otop=134),
    3: dict(name="細く高い尖塔", w=138, top=186, q=0.9, ow=104, otop=154),
    4: dict(name="先が横にたれる", w=136, top=190, q=1.1, ow=102, otop=142, lean=62, droop=30),
    5: dict(name="コブラ", w=156, top=166, q=1.25, ow=102, otop=138),
}


def skin(loops, cap=False):
    """同じ数の点の輪を、順に面でつなぐ。"""
    n = len(loops[0])
    faces = [(i * n + j, i * n + (j + 1) % n, (i + 1) * n + (j + 1) % n, (i + 1) * n + j)
             for i in range(len(loops) - 1) for j in range(n)]
    return [p for lp in loops for p in lp], faces + ([tuple(range((len(loops) - 1) * n, len(loops) * n))] if cap else [])


def hoodie(no, w, top, q, ow, otop, lean=0, droop=0, **_):
    def loop(hw, up, low, z, n=mf.SEGS):
        out = []
        for j in range(n):
            c, d = math.cos(2 * math.pi * j / n), math.sin(2 * math.pi * j / n)
            if d > 0:   # 下側は頭と同じ角の丸い四角
                k = (abs(c) ** 3 + d ** 3) ** (1 / 3)
                x, y = c / k * hw, d / k * low
            else:       # 上側は真ん中がとがった山
                x, y = c * hw, -up * max(0, 1 - abs(c) ** q) ** 0.62
            tip = max(0, (-y - 70) / (top - 70)) ** 2   # 上へ行くほど大きく倒す
            out.append((x + lean * tip, y + droop * tip, z))
        return out
    low, olow, zf = 102, 73, 48
    shell = [(ow, otop, olow, zf), (ow + 5, otop + 6, olow + 5, zf + 6), (ow + 12, otop + 13, olow + 12, zf + 2),
             ((ow + w) / 2 + 8, (otop + top) / 2 + 8, low - 5, 28), (w, top, low, -4), (w * 0.97, top * 0.95, low, -36),
             (w * 0.8, top * 0.76, low * 0.85, -74), (w * 0.4, top * 0.4, low * 0.4, -98)]
    inside = [loop(ow, otop, olow, zf - 1), loop(120, otop + 2, 90, 6), loop(120, otop, 90, -40), loop(60, 70, 50, -84)]
    segs, steps = 96, 5
    fine = [loop(*lp, segs) for lp in shell]
    field = fold_field(HOOD_FOLDS, math.radians(1) * 130, 27)
    columns = [smooth_path([lp[j] for lp in fine], steps) for j in range(segs)]
    verts, dark = [], []
    for i in range(len(columns[0])):
        for j in range(segs):
            p = Vector(columns[j][i])
            h, d = field(360 * j / segs, i / steps)
            out = Vector((p.x, p.y, 0)).normalized()
            verts.append(p + out * h)
            dark.append(d)
    verts, dark = relax(verts, dark, segs, 2)
    faces = [(i * segs + j, i * segs + (j + 1) % segs, (i + 1) * segs + (j + 1) % segs, (i + 1) * segs + j)
             for i in range(len(columns[0]) - 1) for j in range(segs)] + [tuple(range(len(verts) - segs, len(verts)))]
    hem = [Vector(p) for p in fine[1]]   # 厚手の縁。太さを少し不ぞろいにする
    hem_r = [6.6 + 0.8 * math.sin(3 * 2 * math.pi * j / segs + 0.6) + 0.5 * math.sin(7 * 2 * math.pi * j / segs) for j in range(segs)]
    return [(f"Hood{no}Shell", "hoodie", (verts, faces, dark)), (f"Hood{no}Inside", "lining", skin(inside, True)),
            (f"Hood{no}Rim", "hoodie_rim", tube(hem, hem_r, RIM_SEGS, True))]


def curve_at(keys, y):
    for (y0, *v0), (y1, *v1) in zip(keys, keys[1:]):
        if y <= y1:
            f = (y - y0) / (y1 - y0)
            return [p + (q - p) * f for p, q in zip(v0, v1)]


def smooth_path(pts, steps=5):
    """点の間をなめらかにつなぐ（Catmull-Rom）。"""
    out = []
    for i in range(len(pts) - 1):
        p = [pts[max(0, min(len(pts) - 1, i + k))] for k in (-1, 0, 1, 2)]
        for j in range(steps):
            u = j / steps
            out.append([0.5 * (2 * q + (r - o) * u + (2 * o - 5 * q + 4 * r - w) * u * u + (3 * q - o - 3 * r + w) * u ** 3)
                        for o, q, r, w in zip(*p)])
    return out + [list(pts[-1])]


def fold_field(folds, across, along):
    """しわの高さの関数を作る。folds は (角度と位置の並び, 半分の幅, 高さ)。across と along は、角度（度）と位置を長さに直す倍率。
    しわは始まりの点で細く、終わりへ向かって広がる。厚手の布なので、1 本ずつの幅を広くし、山は丸く、山どうしの谷は鈍い角度にする。"""
    paths = [(smooth_path(pts), width, height) for pts, width, height in folds]

    def height_at(deg, at):
        total = 0.0
        for path, width, height in paths:
            best = (1e9, 0.0)
            for i, (p, q) in enumerate(zip(path, path[1:])):
                ax, ay = ((deg - p[0] + 180) % 360 - 180) * across, (at - p[1]) * along
                dx, dy = (q[0] - p[0]) * across, (q[1] - p[1]) * along
                f = min(1, max(0, (ax * dx + ay * dy) / (dx * dx + dy * dy)))
                best = min(best, (math.hypot(ax - f * dx, ay - f * dy), (i + f) / (len(path) - 1)))
            dist, f = best
            taper = math.sqrt(max(0.0, math.sin(math.pi * min(1, max(0, f)))))   # 両端は布に溶け込む
            wide = width * (0.6 + 0.6 * min(1, max(0, f)))
            if dist < wide:
                total += (height * taper * (1 - (dist / wide) ** 2) ** 1.4) ** 3
        return total ** (1 / 3)

    def sample(deg, at):
        """高さと、谷の影の濃さ（まわりよりどれだけへこんでいるか）。"""
        h = height_at(deg, at)
        ring = [height_at(deg + 13 * math.cos(k * math.pi / 4) / across, at + 13 * math.sin(k * math.pi / 4) / along) for k in range(8)]
        return h, min(1, max(0, (sum(ring) / 8 - h) / 6))
    return sample


# 布は、頭と両肩の先の 3 点から吊られたヴェールのように垂れる。しわは吊られた所から始まり、縦か斜めに流れ、下ほど広がる。
# 角度は 0 が画面の右、90 が手前、180 が左。2 つめは高さ（下が正）。肩の先は、0 と 180 の y 122 のあたり
TORSO_FOLDS = [
    ([(6, 120), (28, 108), (48, 94)], 13, 5),                             # 右の肩先と頭の間に張る
    ([(174, 118), (150, 106), (130, 92)], 14, 6),                         # 左の肩先と頭の間に張る
    ([(10, 121), (32, 133), (49, 154), (58, 200)], 14, 8),                # 右の肩先から胸へ
    ([(170, 119), (147, 131), (128, 156), (116, 200)], 15, 9),            # 左の肩先から胸へ
    ([(2, 125), (6, 146), (10, 172), (12, 205)], 12, 4),                  # 肩先からまっすぐ落ちる
    ([(178, 122), (174, 144), (170, 170), (168, 205)], 12, 4),
    ([(76, 94), (82, 116), (86, 146), (88, 200)], 12, 6),                 # あごの下（真ん中から少しずらす）
]
# 角度は 0 が画面の右、90 が下、180 が左、270 が上。2 つめは縁（0）から後ろ（7）への位置
HOOD_FOLDS = [   # たれた先から、左右へ斜めに流れ落ちる。長さと角度をそろえず、途中で合流させる
    ([(274, 2.9), (244, 3.6), (212, 4.6), (184, 5.9)], 16, 10),
    ([(258, 2.3), (232, 2.7), (200, 3.4), (168, 4.4), (144, 5.6)], 17, 12),
    ([(214, 2.2), (186, 2.5), (160, 3.1), (136, 3.9)], 15, 11),
    ([(236, 5.6), (200, 6.0)], 14, 5),
    ([(290, 3.0), (312, 3.8), (334, 4.9), (350, 6.0)], 16, 8),
    ([(306, 2.3), (336, 2.8), (6, 3.7), (30, 4.8)], 17, 13),
    ([(356, 2.3), (20, 2.6), (46, 3.4)], 15, 9),
]


def relax(verts, dark, segs, times):
    """輪を重ねた面の形と影をならす。斜めのしわが、面の段差でぎざぎざに見えるのを防ぐ。"""
    rows = len(verts) // segs
    for _ in range(times):
        v2, d2 = list(verts), list(dark)
        for i in range(1, rows - 1):
            for j in range(segs):
                k = i * segs + j
                near = (k - segs, k + segs, i * segs + (j + 1) % segs, i * segs + (j - 1) % segs)
                v2[k] = (verts[k] + sum((verts[m] for m in near), Vector()) / 4) / 2
                d2[k] = (dark[k] + sum(dark[m] for m in near) / 4) / 2
        verts, dark = v2, d2
    return verts, dark


def hood_common():
    """どのフードでも使う部品。肩（Body）は頭と一緒には回らない。"""
    # デフォルメした体型なので、肩幅は頭の横幅（半分で約 112）より狭くする
    keys = [(24, 50, 8), (72, 58, 14), (86, 66, 20), (98, 78, 31), (108, 88, 45), (116, 94, 54), (124, 97, 58),
            (134, 98, 61), (150, 99, 64), (200, 102, 70)]
    field, segs = fold_field(TORSO_FOLDS, math.radians(1) * 90, 1.0), 120
    rows = [24 + 3 * i for i in range(47)] + [172, 186, 200]

    def torso_at(y, deg):
        (hw, d), (h, dark) = curve_at(keys, y), field(deg, y)
        t = math.radians(deg)
        return ((hw + h) * math.cos(t), y, -14 + (d + h) * math.sin(t)), dark
    grid = [torso_at(y, 360 * j / segs) for y in rows for j in range(segs)]
    verts, dark = relax([Vector(p) for p, _ in grid], [d for _, d in grid], segs, 3)
    faces = skin([verts[i:i + segs] for i in range(0, len(verts), segs)])[1]

    def cord(s, end):   # 長さは左右で違う
        return [Vector(torso_at(113 + (end - 113) * i / 7, 90 - s * (17 - 0.3 * i))[0]) + Vector((0, 0, 3)) for i in range(8)]
    cords = {-1: cord(-1, 136), 1: cord(1, 147)}

    def eyelet(p):
        return tube([p + Vector((5.2 * math.cos(k * math.pi / 5), 5.2 * math.sin(k * math.pi / 5), 0)) for k in range(10)], 1.7, 6, True)
    return [("HoodShade", "shade", tint(1.008, lambda x, y: (20 - y) / 78)),
            ("HoodGlow", "monitor", tint(1.012, lambda x, y: (y - 20) / 50)),
            ("BodyTorso", "hoodie", (verts, faces, dark))] + both(lambda s, t: [
                (f"BodyCord.{t}", "neon", tube(cords[s], 3.2)), (f"BodyEyelet.{t}", "steel", eyelet(cords[s][0])),
                (f"BodyCordEnd.{t}", "steel", tube([cords[s][-1], cords[s][-1] + Vector((0, 8, 0))], 4.2))])


def all_hoods():
    return hood_common() + [part for no, shape in HOODS.items() for part in hoodie(no, **shape)]


def wind_key(fr, tag=""):
    """ぜんまいのねじ。KeyBow と KeyStem は wind のスライダーで回る。"""
    o, axis, u, v = fr
    loops = []
    for side in (-1, 1):
        n = 14
        rim = [o + axis * (27 + 10.5 * math.sin(2 * math.pi * i / n)) + v * (side * (14 + 11.5 * math.cos(2 * math.pi * i / n)))
               for i in range(n)]
        loops.append((f"KeyBow{tag}.{'L' if side < 0 else 'R'}", "brass", tube(rim, 3.3, 6, True)))
    return [(f"KeyCollar{tag}", "steel", turned([(-6, 11), (3, 11), (5, 8.5)], 12, fr)),
            (f"KeyStem{tag}", "brass", turned([(0, 4), (21, 4), (22, 5.5), (32, 5.5), (33, 3)], 8, fr))] + loops


TOP_KEY = frame((79, -71.5, 0), (0.66, -0.75, 0))


def top_key():   # まん中には電池があるので、右上へ斜めに出す
    return wind_key(TOP_KEY)


def bolt(fr, name, size):
    """頭にねじ込んだ六角ボルト。"""
    thread = [(h * size, (7.6 if i % 2 else 6.2) * size) for i, h in enumerate((-8, -2, 1, 4, 7, 10, 13))]
    return [(name + "Thread", "steel", turned(thread, 10, fr)),
            (name + "Head", "steel", turned([(13 * size, 14 * size), (14 * size, 15.5 * size), (23 * size, 15.5 * size),
                                             (26 * size, 12.5 * size)], 6, fr))]


def top_bolt():
    return bolt(frame((68, -72, 0), (0.5, -1, 0)), "TopBolt", 1.2)


def two_bolts():
    return both(lambda s, t: bolt(frame((s * 64, -73, 0), (s * 0.5, -1, 0)), f"SideBolt.{t}.", 1.0))


def waves():
    """頭の横に浮かぶ音波。聞いている・話していることを表す。"""
    def one(s, t):
        out = []
        for n, (r, w) in enumerate(((25, 2.8), (34, 2.5), (43, 2.2))):
            arc = [math.radians(a) for a in range(-40, 41, 10)]
            out.append((f"Wave{n + 1}.{t}", "teal", tube(
                [(s * (98 + r * math.cos(a)), 4 + r * math.sin(a), 0) for a in arc],
                [w * (0.55 if i in (0, len(arc) - 1) else 1) for i in range(len(arc))])))
        return out
    return both(one)


def headset():
    """片耳のヘッドセット。口元までマイクが伸びる（画面の左側）。"""
    n, s = 14, -1

    def arch(a):
        k = (abs(math.cos(a)) ** 3 + abs(math.sin(a)) ** 3) ** (1 / 3)
        return (math.cos(a) * 117 / k, math.sin(a) * 88 / k, -4)
    band = [arch(math.pi + math.pi * i / n) for i in range(n + 1)]
    boom = [(s * 119, 16, 6), (s * 114, 33, 30), mf.on_face(s * 92, 45, 14), mf.on_face(s * 70, 50, 13), mf.on_face(s * 55, 50, 12)]
    return [("SetBand", "dark", tube(band, 2.8)), ("SetEar", "dark", blob((s * 117, 6, -2), (8, 17, 17))),
            ("SetEarDot", "teal", blob((s * 122, 6, -2), (5, 9, 9), rings=5, segs=10)),
            ("SetEnd", "dark", blob((-s * 115, 4, -4), (4, 9, 8), rings=5, segs=10)),
            ("SetBoom", "dark", tube(boom, 1.9)),
            ("SetMic", "teal", blob(mf.on_face(s * 49, 50, 13), (7.5, 5.5, 5.5), rings=5, segs=10))]


def fins():   # 先がとがると刃物に見えるので、短くして丸める
    return both(lambda s, t: [(f"Fin.{t}", "teal", leaf(
        [(s * 106, 22, -8), (s * 114, 10, -8), (s * 121, -4, -9), (s * 126, -16, -10), (s * 129.5, -24, -10),
         (s * 131.5, -29, -10), (s * 132.5, -31.5, -10)],
        [13, 14.5, 13.5, 11.5, 8.5, 5, 1.5], [9, 10, 9, 8, 6, 4, 1.5]))])


def floppy():
    n, keys = 11, [(76, -70, 6, 5), (100, -69, 13, 8), (119, -52, 16, 9), (127, -24, 18, 9), (128, 2, 15, 8), (126, 17, 3, 3)]

    def at(f):   # 通る点の間をなめらかにつなぐ（Catmull-Rom）
        f *= len(keys) - 1
        i = min(int(f), len(keys) - 2)
        u = f - i
        a, b, c, d = (keys[max(0, min(len(keys) - 1, i + k))] for k in (-1, 0, 1, 2))
        return [0.5 * (2 * q + (r - p) * u + (2 * p - 5 * q + 4 * r - w) * u * u + (3 * q - p - 3 * r + w) * u ** 3)
                for p, q, r, w in zip(a, b, c, d)]
    k = [at(i / (n - 1)) for i in range(n)]
    return both(lambda s, t: [(f"Floppy.{t}", "brown", leaf(
        [(s * x, y, 4) for x, y, _, _ in k], [w for _, _, w, _ in k], [d for _, _, _, d in k], 12))])


BANDS = ("red", "gold", "bronze", "umber")   # 帯の色（band のスライダー）
BAT_AT, BAT_SIZE = (0, -97, 0), 1.15   # 頭に少し埋める


def battery():
    """基本のデザイン。まん中が少しふくらんだ樽型の乾電池。BatLevel1〜4 は battery のスライダーで消える。"""
    o, k = Vector(BAT_AT), BAT_SIZE
    x, y, z = Vector((1, 0, 0)), Vector((0, 1, 0)), Vector((0, 0, 1))   # x が＋極の向き
    fr = frame(o, x)

    def r(h):   # 樽型の半径
        return 10 + 3.2 * (1 - (h / 26) ** 2)

    def can(*profile):
        return turned([(h * k, q * k) for h, q in profile], 14, fr)
    out = [("BatBody", "ivory", can((-27.5, 8), (-26.8, 9.5), (-25, r(-25)), *((h, r(h)) for h in (-16, -6, 4, 13)))),
           *((f"BatBand{n}", mat, can((13, r(13)), (19, r(19)), (25, r(25)), (26.8, 9.5), (27.5, 8))) for n, mat in enumerate(BANDS)),
           ("BatNub", "steel", can((27, 4.6), (29.4, 4.6), (30, 3.9)))]
    for n in range(4):
        h = -19 + 8.6 * n
        out.append((f"BatLevel{n + 1}", "led", rbox(o + (x * h + z * (r(h) - 0.5)) * k, x * 3 * k, y * 5.5 * k, z * 1.8 * k, 8)))
    return out


def side_key():
    return wind_key(frame((110, 0, 0), (1, 0, 0)), "Side")


def onigiri(at, half_w, height, tip_r, depth, roll):
    """おにぎりのような、角の丸い三角。at は底辺の真ん中、tip_r はてっぺんの丸みの半径、roll は傾き（度）。"""
    m = Matrix.Rotation(math.radians(roll), 3, "Z")
    c = height - tip_r   # てっぺんの丸の中心の高さ。底の角から引いた接線が、横の辺になる
    side = math.atan2(half_w, c) - math.asin(tip_r / math.hypot(half_w, c))
    turn = math.pi / 2 - side
    x1, h1 = tip_r * math.sin(turn), c + tip_r * math.cos(turn)
    line = [(half_w + (x1 - half_w) * f + 2.0 * math.sin(math.pi * f), h1 * f) for f in (0, 0.33, 0.67)]   # 横の辺も少しふくらませる
    cap = [(tip_r * math.sin(turn * f), c + tip_r * math.cos(turn * f)) for f in (1, 0.75, 0.5, 0.28, 0.1)]
    return loft([(Vector(at) + m @ Vector((0, -h, 0)), m @ Vector((w, 0, 0)), (0, 0, depth * math.sqrt(w / half_w)))
                 for w, h in line + cap], 12)


def cat_ears():
    return both(lambda s, t: [
        (f"CatEar.{t}", "skin", onigiri((s * 69, -62, 0), 35, 52, 15, 13, s * 15)),
        (f"CatEarIn.{t}", "pink", onigiri((s * 70.5, -68, 8), 22, 36, 10, 8, s * 15))])


def sprout():
    x0, y0 = 72, 10   # 右上へずらす
    stem = [(x0 + x, y0 + y, 0) for x, y in ((-2, -80), (0, -90), (-1, -98), (0, -105))]
    return [("SproutStem", "green", tube(stem, [2.6, 2.4, 2.2, 2.0]))] + both(
        lambda s, t: [(f"Leaf.{t}", "green", loft([
            ((x0 + s * x * 0.88, y0 - 104 - 13 * math.sin(math.pi * min(1, x / 34) * 0.62), 0), (-s * r * 0.35, -r, 0), (0, 0, r * 0.45))
            for x, r in ((0, 1.5), (7, 6), (15, 8.5), (24, 7), (33, 1))], 8))])


def horns():
    return both(lambda s, t: [(f"Horn.{t}", "ivory", tube(
        [(s * 58, -71, 4), (s * 66, -85, 4), (s * 70, -97, 4), (s * 67, -108, 4)], [11, 8.5, 5.5, 1], 10))])


def glasses():
    def lens(s, t):
        n = 24
        rim = [mf.on_face(s * 47 + 31 * math.cos(2 * math.pi * i / n), -2 + 31 * math.sin(2 * math.pi * i / n), 11) for i in range(n)]
        arm = [mf.on_face(s * x, -6, lift) for x, lift in ((77, 11), (90, 9), (102, 7), (111, 5))]
        return [(f"Lens.{t}", "red", tube(rim, 2.2, 6, True)), (f"Arm.{t}", "red", tube(arm, 2.0))]
    bridge = [mf.on_face(x, -6 - 3 * math.cos(x / 16 * math.pi / 2), 11) for x in (-16, -8, 0, 8, 16)]
    return both(lens) + [("Bridge", "red", tube(bridge, 2.2))]


def headphones():
    n = 16
    band = [(math.cos(a) * 122 / (abs(math.cos(a)) ** 3 + abs(math.sin(a)) ** 3) ** (1 / 3),
             math.sin(a) * 93 / (abs(math.cos(a)) ** 3 + abs(math.sin(a)) ** 3) ** (1 / 3), -2)
            for a in (math.pi + math.pi * i / n for i in range(n + 1))]
    return [("Band", "dark", tube(band, 5))] + both(lambda s, t: [
        (f"Cup.{t}", "teal", blob((s * 121, 4, -2), (12, 29, 29))),
        (f"Pad.{t}", "dark", blob((s * 113, 4, -2), (9, 32, 32)))])


def beret():   # 電池が隠れないように、小さくして右上に斜めにのせる
    return [("Beret", "red", blob((77, -75, 0), (43, 17, 44), 33, 7, 18)),
            ("BeretTip", "red", tube([(84, -87, 0), (88, -95, 0), (93, -99, 0)], [3, 2.6, 2.2]))]


# 青い玉のアンテナとオレンジの耳は、代わりの部品を「頭頂」「横」に作ったので、このファイルには入れない
BASE = "基本 乾電池"   # いつも出す。ほかの部品は、これが見えるように置く
HOOD = "衣装 フーディー"   # いつも出しておき、hood のスライダーで選ぶ。頭頂・横・外装・小物は付けない
PARTS = {
    BASE: battery,
    HOOD: all_hoods,
    "頭頂 1 ぜんまい": top_key,
    "頭頂 2 ボルト": top_bolt,
    "頭頂 3 ボルト2本": two_bolts,
    "頭頂 4 ねこ耳": cat_ears,
    "頭頂 5 ふたば": sprout,
    "頭頂 6 つの": horns,
    "横 1 音波マーク": waves,        # 横の候補を全部外すと、何も付かない
    "横 2 ヘッドセット": headset,
    "横 3 フィン": fins,
    "横 4 たれ耳": floppy,
    "横 5 横ぜんまい": side_key,       # 画面の右側だけ
    "外装 1 パネルライン": panels,
    "外装 2 くまフード": hood,       # 横には何も付けない
    "小物 1 丸めがね": glasses,
    "小物 2 ヘッドホン": headphones,  # 横には何も付けない
    "小物 3 ミニベレー帽": beret,    # 頭頂は付けない
}
HARD = ("TopBolt", "SideBolt", "KeyCollar", "BatBody", "BatBand", "BatNub")   # 角を立てる部品
DEFAULT = ()   # 電池だけ
SHOTS = {
    "base": DEFAULT,
    "top1": ("頭頂 1 ぜんまい",), "top2": ("頭頂 2 ボルト",), "top3": ("頭頂 3 ボルト2本",),
    "top4": ("頭頂 4 ねこ耳",), "top5": ("頭頂 5 ふたば",), "top6": ("頭頂 6 つの",), "cap": ("小物 3 ミニベレー帽",),
    "side1": ("横 1 音波マーク",), "side2": ("横 2 ヘッドセット",), "side3": ("横 3 フィン",), "side4": ("横 4 たれ耳",),
    "side5": ("横 5 横ぜんまい",), "phones": ("小物 2 ヘッドホン",), "hood": ("外装 2 くまフード",),
    "combo": ("頭頂 4 ねこ耳", "横 5 横ぜんまい", "外装 1 パネルライン"),
}


GLOW = ("led", "neon", "shine")
FACES = {   # 表情の一覧
    "neutral": {}, "blink": {"blink": 1}, "talk": {"mouth": 1}, "angry": {"angry": 1},
    "sad": {"sad": 1}, "doubt": {"doubt": 1}, "sleepy": {"sleepy": 1}, "laugh": {"happy": 1, "mouth": 1},
    **{f"lash{n}": {"happy": 1, "lash": n} for n in range(1, 10)},
    **{f"open{n}": {"lash": n} for n in (7, 8, 9)}, "blink8": {"blink": 1, "lash": 8}, "closed8": {"blink": 1},
    **{f"stroke{n}_{e}": {e: 1, "lash": n} for n in face_design.STROKES for e in ("wide2", "blink", "grin_r")},
    **{f"stroke{n}_open": {"lash": n} for n in face_design.STROKES},
    **{n: {n: 1} for n in ("smirk_l", "smirk_r", "pout_l", "pout_r", "grin_l", "grin_r")},
    "side_l": {"mouth_l": 1}, "side_r": {"mouth_r": 1},
    **{f"hood{n}": {"hood": n, "smirk_r": 1} for n in HOODS},
}


def paintable(mat, control, images):
    """布の材質に柄を重ねる。塗料はしわの明暗を受けるが、蛍光なので暗くなりすぎない。シルエットでは塗料だけが光って残る。"""
    n, link = mat.node_tree.nodes, mat.node_tree.links.new
    ramp, base, output = (next(x for x in n if x.type == t) for t in ("VALTORGB", "EMISSION", "OUTPUT_MATERIAL"))
    uv = n.new("ShaderNodeUVMap")
    uv.uv_map = "paint"

    def node(kind, operation, *inputs):
        made = n.new(kind)
        made.operation = operation
        for at, value in inputs:
            if isinstance(value, (int, float)):
                made.inputs[at].default_value = value
            else:
                link(value, made.inputs[at])
        return made.outputs[0]

    def calc(operation, a, b):
        return node("ShaderNodeMath", operation, (0, a), (1, b))

    def scaled(color, by):
        return node("ShaderNodeVectorMath", "SCALE", (0, color), ("Scale", by))
    color = mask = None
    for no, image in images.items():
        tex, pick = n.new("ShaderNodeTexImage"), n.new("ShaderNodeValue")
        tex.image = image
        link(uv.outputs[0], tex.inputs[0])
        mf.drive(pick.outputs[0], "default_value", control, f"cloth == {no}", ["cloth"])
        m = calc("MULTIPLY", tex.outputs["Alpha"], pick.outputs[0])
        part = scaled(tex.outputs["Color"], m)
        color = part if color is None else node("ShaderNodeVectorMath", "ADD", (0, color), (1, part))
        mask = m if mask is None else calc("ADD", mask, m)
    light = calc("ADD", calc("MULTIPLY", ramp.inputs[0].links[0].from_socket, 0.6), 0.42)
    glow, mix = n.new("ShaderNodeEmission"), n.new("ShaderNodeAddShader")
    glow.name = glow.label = "Glow"
    link(scaled(color, light), glow.inputs["Color"])
    link(scaled(ramp.outputs[0], calc("SUBTRACT", 1, mask)), base.inputs["Color"])
    link(base.outputs[0], mix.inputs[0])
    link(glow.outputs[0], mix.inputs[1])
    link(mix.outputs[0], output.inputs["Surface"])


RIM_SEGS = 8


def add_paint_uv(me, verts, torso, rim):
    centers = [None] * len(verts)
    if rim:
        centers = [tuple(sum((Vector(p) for p in verts[i:i + RIM_SEGS]), Vector()) / RIM_SEGS)
                   for i in range(0, len(verts), RIM_SEGS) for _ in range(RIM_SEGS)]
    at = [cloth_paint.uv(*v, torso, c) for v, c in zip(verts, centers)]
    layer = me.uv_layers.new(name="paint")
    for poly in me.polygons:
        us = [at[i][0] for i in poly.vertices]
        seam = max(us) - min(us) > 0.5   # 画面の右（0 度）で、絵の端をまたぐ面
        for k, i in zip(poly.loop_indices, poly.vertices):
            u, v = at[i]
            layer.data[k].uv = (u + 1 if seam and u < 0.5 else u, v)


def tint_material(name):
    """頂点の v で濃さが変わる半透明の色（実機のほおと同じ描き方）。"""
    rgb, most = TINTS[name]
    m, n = mf.new_material(name)
    m.surface_render_method = "BLENDED"
    attr = n.add("ShaderNodeAttribute", attribute_name="v")
    e, o = n.add("ShaderNodeEmission"), n.add("ShaderNodeOutputMaterial")
    e.inputs["Color"].default_value = [mf.linear(c) for c in rgb] + [1]
    mix, clear = n.add("ShaderNodeMixShader"), n.add("ShaderNodeBsdfTransparent")
    n.link(n.math("MULTIPLY", attr.outputs["Fac"], most), mix.inputs[0])
    n.link(clear.outputs[0], mix.inputs[1])
    n.link(e.outputs[0], mix.inputs[2])
    n.link(mix.outputs[0], o.inputs["Surface"])
    return m


def add_numbers(scene, control, coll):
    """使っている表情・まつ毛・部品の通し番号を、画面の角に出す。左上は表情とまつ毛、右上は部品。"""
    mats = {}
    for name, rgb in (("number_face", (255, 226, 92)), ("number_lash", (255, 150, 196)), ("number_part", (150, 240, 255))):
        mats[name], n = mf.new_material(name)
        rgb_node = n.add("ShaderNodeRGB")
        rgb_node.outputs[0].default_value = [mf.linear(c) for c in rgb] + [1]
        mf.finish(n, rgb_node.outputs[0])
    px = 1 / mf.EYE_DIST   # カメラから 1 の距離での、1 画素の大きさ

    def label(key, x, y, kind, target, align="LEFT"):
        cu = bpy.data.curves.new(f"No.{face_design.NUMBERS[key]}", "FONT")
        cu.body, cu.size, cu.align_x = str(face_design.NUMBERS[key]), 17 * px, align
        cu.materials.append(mats[kind])
        ob = bpy.data.objects.new(f"No.{face_design.NUMBERS[key]} {key}", cu)
        target.objects.link(ob)
        ob.parent = scene.camera
        ob.location = ((x - 160) * px, (mf.CY - y) * px, -1)
        ob.hide_select = True
        return ob

    def show_if(ob, test, names):
        for i in range(3):
            mf.drive(ob, "scale", control, test, names, i)

    faces = mf.EMOTIONS + ["blink", "mouth", "mouth_l", "mouth_r"]
    show_if(label("neutral", 5, 17, "number_face", coll), f"{'+'.join(faces)} < 0.01", faces)
    for i, n in enumerate(faces):   # 2 つ以上使うときは、右へ順に並べる
        ob = label(n, 5, 17, "number_face", coll)
        show_if(ob, f"{n} > 0.01", [n])
        if i:
            mf.drive(ob, "location", control, f"{ob.location.x:.4f}+{24 * px:.4f}*({'+'.join(f'({m}>.01)' for m in faces[:i])})", faces[:i], 0)
    for n in range(1, face_design.LASH_COUNT + 1):
        show_if(label(f"lash{n}", 5, 35, "number_lash", coll), f"lash == {n}", ["lash"])
    for n in HOODS:
        show_if(label(f"hood{n}", 315, 17, "number_part", coll, "RIGHT"), f"hood == {n}", ["hood"])
    for n in cloth_paint.PATTERNS:
        show_if(label(f"cloth{n}", 315, 53, "number_part", coll, "RIGHT"), f"(cloth == {n}) * (hood > 0)", ["cloth", "hood"])
    for n in range(1, len(BANDS)):
        show_if(label(f"band{n}", 315, 71, "number_part", coll, "RIGHT"), f"band == {n}", ["band"])
    show_if(label("shadow", 315, 35, "number_part", coll, "RIGHT"), "shadow > 0.01", ["shadow"])
    rows = {"頭頂": 0, "横": 1, "外装": 2, "小物": 3}
    for name in PARTS:   # 部品の番号は、その部品のコレクションに入れて一緒に出し入れする
        if name not in (BASE, HOOD):
            kind, at = name.split()[:2]
            x, y = (315, 17 + 18 * rows[kind]) if kind != "小物" else (315 - 26 * (int(at) - 1), 234)
            label(name, x, y, "number_part", bpy.data.collections[name], "RIGHT")


def layer_collection(name):
    def find(lc):
        if lc.name == name:
            return lc
        return next((r for r in map(find, lc.children) if r), None)
    return find(bpy.context.view_layer.layer_collection)


def show(names):
    for n in PARTS:
        layer_collection(n).exclude = n not in (BASE, HOOD, *names)


def device_cost(me):
    """実機用の頂点と三角形の数の目安。角を立てた辺では、法線ごとに頂点を分ける。"""
    corners = {(lp.vertex_index, tuple(round(c, 2) for c in me.corner_normals[lp.index].vector)) for lp in me.loops}
    return len(corners), sum(len(p.vertices) - 2 for p in me.polygons)


def main():
    target, *rest = sys.argv[sys.argv.index("--") + 1:]
    target = os.path.abspath(target)
    if os.path.exists(target):
        raise SystemExit(f"{target} はすでにある。編集した内容を消さないように、上書きしない")
    mf.build()
    mf.show_camera_view()
    scene, tilt = bpy.context.scene, bpy.data.objects["FaceTilt"]

    def collection(name):
        c = bpy.data.collections.new(name)
        scene.collection.children.link(c)
        return c

    def move(ob, coll):
        for c in list(ob.users_collection):
            c.objects.unlink(ob)
        coll.objects.link(ob)

    for ob in [o for o in bpy.data.objects if o.name.startswith(("Ear.", "Antenna"))]:
        bpy.data.objects.remove(ob)
    control = bpy.data.objects["FaceControl"]
    control["wind"] = 0.0   # ぜんまいの回転（1 で 1 回転）
    control.id_properties_ui("wind").update(min=-10.0, max=10.0, soft_min=-1.0, soft_max=1.0)

    control["battery"] = 1.0   # 電池の残量（目盛りが 4 段階で消える）
    control.id_properties_ui("battery").update(min=0.0, max=1.0, soft_min=0.0, soft_max=1.0)

    control["band"] = 2   # 電池の帯の色。0 は赤（26 番のはじめの色）、1〜3 は 58〜60 番。2（59 番）を採用
    control.id_properties_ui("band").update(min=0, max=len(BANDS) - 1)

    control["lash"] = 10   # まつ毛の種類。10 は、笑い目のほかは 8（24 番）と同じ
    control.id_properties_ui("lash").update(min=1, max=face_design.LASH_COUNT)
    lash_color = mf.decal_material("lash")
    control["hood"] = 0   # フーディー（0 はなし）。着ている間は、とがった頭頂部と肩が入るように全体を小さくする
    control.id_properties_ui("hood").update(min=0, max=len(HOODS))
    body = bpy.data.objects.new("BodyRoot", None)
    scene.collection.objects.link(body)
    for root in (control, body):
        for i in range(3):
            mf.drive(root, "scale", control, "1 - 0.28 * min(1, hood)", ["hood"], i)
        mf.drive(root, "location", control, "-0.06 * min(1, hood) + 0.15 * (hood == 4)", ["hood"], 2)   # 47 は頂点が低いので、肩先が入るように上げる
    for ob in [o for o in bpy.data.objects if o.name.startswith("Lash")]:   # 選んでいないものは大きさ 0
        ob.data.materials[0] = lash_color
        for i in range(3):
            mf.drive(ob, "scale", control, f"lash == {int(ob.name[4], 16)}", ["lash"], i)

    cloth = mf.lit_material("hoodie")   # しわの谷を暗くする（頂点の v が影の濃さ）
    n = cloth.node_tree.nodes
    ramp = next(x for x in n if x.type == "VALTORGB")
    light = ramp.inputs[0].links[0].from_socket
    attr, scale, sub = n.new("ShaderNodeAttribute"), n.new("ShaderNodeMath"), n.new("ShaderNodeMath")
    attr.attribute_name = "v"
    scale.operation, scale.inputs[1].default_value = "MULTIPLY", 0.42
    sub.operation, sub.use_clamp = "SUBTRACT", True
    for out, into in ((attr.outputs["Fac"], scale.inputs[0]), (light, sub.inputs[0]), (scale.outputs[0], sub.inputs[1]), (sub.outputs[0], ramp.inputs[0])):
        cloth.node_tree.links.new(out, into)

    control["cloth"] = 0   # フーディーの柄（0 は無地）
    control.id_properties_ui("cloth").update(min=0, max=len(cloth_paint.PATTERNS))
    images = {}
    for no, (title, make) in cloth_paint.PATTERNS.items():
        pixels = make()
        image = bpy.data.images.new(f"柄 {no} {title}", pixels.shape[1], pixels.shape[0], alpha=True)
        image.alpha_mode = "CHANNEL_PACKED"
        image.pixels.foreach_set(pixels.ravel())
        image.pack()
        images[no] = image
    mats, report = {"hoodie": cloth, "hoodie_rim": mf.lit_material("hoodie_rim")}, []
    for m in mats.values():
        paintable(m, control, images)
    for name, fn in PARTS.items():
        coll, count, tris, reach = collection(name), 0, 0, []
        for part, mat, (verts, faces, *strength) in fn():
            if mat not in mats:
                mats[mat] = bpy.data.materials.get(mat) or (tint_material(mat) if mat in TINTS else mf.lit_material(mat))
            ob = mf.add_object(part, verts, faces, mats[mat], body if part.startswith("Body") else tilt, *strength)
            if name == HOOD:
                test = f"hood == {part[4]}" if part[4].isdigit() else "hood > 0"
                for i in range(3):
                    mf.drive(ob, "scale", control, test, ["hood"], i)
            bm = bmesh.new()
            bm.from_mesh(ob.data)
            bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
            bm.to_mesh(ob.data)
            bm.free()
            if part.startswith(HARD):
                ob.data.set_sharp_from_angle(angle=math.radians(38))   # 六角などの角を立てる
            if mat in ("hoodie", "hoodie_rim"):
                add_paint_uv(ob.data, verts, part == "BodyTorso", mat == "hoodie_rim")
            move(ob, coll)
            if part.startswith(("KeyBow", "KeyStem")):
                turn = 0.0   # 横のものは、はじめから原点を通る X が軸
                if "Side" not in part:   # 斜めの軸が、ローカルの X になるように座標を直す
                    rot = Vector(mf.conv(TOP_KEY[1])).to_track_quat("X", "Z").to_euler()
                    at, turn = Vector(mf.conv(TOP_KEY[0])), rot.x
                    ob.data.transform((Matrix.Translation(at) @ rot.to_matrix().to_4x4()).inverted())
                    ob.location, ob.rotation_euler = at, rot
                mf.drive(ob, "rotation_euler", control, f"{turn:.6f} + wind * 6.28319", ["wind"], 0)
            if part.startswith("BatBand"):
                for i in range(3):
                    mf.drive(ob, "scale", control, f"band == {part[7]}", ["band"], i)
            if part.startswith("BatLevel"):   # 消えるときは大きさ 0 になる（頭の中心に縮むので見えない）
                step = f"floor(min(1, max(0, battery * 4 - {int(part[8]) - 1} + 0.99)))"
                for i in range(3):
                    mf.drive(ob, "scale", control, step, ["battery"], i)
            nv, nt = device_cost(ob.data)
            count, tris = count + nv, tris + nt
            for v in verts:   # 正面を向いたときの、実機の画面での位置
                k = mf.EYE_DIST / (mf.EYE_DIST - v[2])
                reach.append((160 + v[0] * k, mf.CY + v[1] * k))
        xs, ys = [p[0] for p in reach], [p[1] for p in reach]
        fits = min(xs) >= 0 and max(xs) < 320 and min(ys) >= 0 and max(ys) < 240
        report.append(f"{name}: 頂点 {count} 三角形 {tris} / 画面 x {min(xs):.0f}..{max(xs):.0f} y {min(ys):.0f}..{max(ys):.0f} {'OK' if fits else 'はみ出す'}")
    control["shadow"] = 0.0   # シルエットのエモート（1 で真っ黒）。GLOW の材質は少し暗くなるだけで、光って残る
    control.id_properties_ui("shadow").update(min=0.0, max=1.0, soft_min=0.0, soft_max=1.0)
    for m in bpy.data.materials:
        for node in (m.node_tree.nodes if m.node_tree else ()):
            if node.type == "EMISSION":
                mf.drive(node.inputs["Strength"], "default_value", control, "1 - 0.25 * shadow" if m.name in GLOW or node.name == "Glow" else "(1 - shadow) * (1 - shadow)", ["shadow"])
    add_numbers(scene, control, collection("番号"))
    show(DEFAULT)
    bpy.ops.wm.save_as_mainfile(filepath=target)
    print("\n".join(report))

    if rest:
        for n in mf.CONTROLS:   # 一覧の画像は、普通の表情で撮る
            control[n] = 0.0
        scene.render.resolution_percentage = 150
        for shot, names in SHOTS.items():
            show(names)
            for view, turn in (("front", 0.0), ("turn", 0.45)):
                control.rotation_euler = (0.1 if turn else 0, 0, turn)
                control.update_tag()
                bpy.context.view_layer.update()
                scene.render.filepath = os.path.join(os.path.abspath(rest[0]), f"{shot}_{view}.png")
                bpy.ops.render.render(write_still=True)
        show(DEFAULT)

        def shoot(name, values, turn=(0, 0, 0)):
            for n in mf.CONTROLS:
                control[n] = float(values.get(n, 0))
            control["lash"], control["hood"] = values.get("lash", 10), values.get("hood", 0)
            control["shadow"], control["cloth"] = float(values.get("shadow", 0)), values.get("cloth", 0)
            control["band"] = values.get("band", 2)
            control.rotation_euler = turn
            control.update_tag()
            bpy.context.view_layer.update()
            scene.render.filepath = os.path.join(os.path.abspath(rest[0]), f"face_{name}.png")
            bpy.ops.render.render(write_still=True)
        for name, values in FACES.items():
            shoot(name, values)
        for n in HOODS:
            shoot(f"hood{n}_turn", {"hood": n, "smirk_r": 1}, (0.1, 0, 0.45))
        for i, v in enumerate((0.5, 0.8, 0.93, 1.0)):
            shoot(f"shadow{i}", {"hood": 4, "smirk_r": 1, "shadow": v})
        black, node = mf.new_material("silhouette")   # 形だけで何か分かるかを見る
        dark = node.add("ShaderNodeRGB").outputs[0]
        dark.default_value = (0, 0, 0, 1)
        mf.finish(node, dark)
        bpy.context.view_layer.material_override = black
        layer_collection("番号").exclude = True
        for n in HOODS:
            shoot(f"hood{n}_black", {"hood": n})
        bpy.context.view_layer.material_override = None
        layer_collection("番号").exclude = False
        scene.render.resolution_percentage = 300
        for n in range(len(BANDS)):
            for tag, more in (("", {}), ("_low", {"battery": 0.25}), ("_hood", {"hood": 4, "cloth": 1, "smirk_r": 1})):
                control["battery"] = more.get("battery", 1.0)
                shoot(f"band{n}{tag}", {"band": n, **more})
                shoot(f"band{n}{tag}_r", {"band": n, **more}, (0.1, 0, 0.45))
        control["battery"] = 1.0
        shoot("smile_big", {"happy": 1})
        shoot("laugh_big", {"happy": 1, "mouth": 1})
        shoot("wide1_big", {"wide1": 1})
        shoot("wide2_big", {"wide2": 1})
        for n in face_design.STROKES:
            shoot(f"stroke{n}_big", {"wide2": 1, "lash": n})
            shoot(f"stroke{n}_big_l", {"wide2": 1, "lash": n}, (0.05, 0, -0.5))
        for n in cloth_paint.PATTERNS:
            for view, turn in (("", (0, 0, 0)), ("_l", (0.1, 0, -0.45)), ("_r", (0.1, 0, 0.45))):
                shoot(f"cloth{n}{view}", {"hood": 4, "smirk_r": 1, "cloth": n}, turn)
            shoot(f"cloth{n}_dark", {"hood": 4, "smirk_r": 1, "cloth": n, "shadow": 1})
        shoot("hood_big", {"hood": 4, "smirk_r": 1})
        shoot("hood_big_l", {"hood": 4, "smirk_r": 1}, (0.1, 0, -0.45))


if __name__ == "__main__":
    main()
