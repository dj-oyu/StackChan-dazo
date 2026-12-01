"""ゴールデンから、実機と同じ描き方で試すためのデータを書き出す（.blend は保存しない）。
引数: -- <.blend> <スクリプトのフォルダー> <出力フォルダー> [表情] [柄。1〜3 は 55〜57 番。初期値は 1]

座標は face3d.cpp と同じ（右・下・手前が正、単位は画素）。頂点は (x, y, z, u, s, t)。
u は明るさ（半透明なら濃さ）0〜255。(s, t) は、絵の中の位置（画素）か、顔では (高さの段, 0)。
絵の 1 画素は、上の 4 ビットが色の番号、下の 4 ビットが、粗い形では出せないしわの明暗の差。
"""
import copy
import os
import struct
import sys
import traceback

import bpy
import numpy as np

ARGS = sys.argv[sys.argv.index("--") + 1:]
OUT = ARGS[2]
POSE = ARGS[3] if len(ARGS) > 3 else "smirk_r"
CLOTH = int(ARGS[4]) if len(ARGS) > 4 else 1
LOG = os.path.join(OUT, "result_export.txt")
sys.dont_write_bytecode = True
sys.path.insert(0, ARGS[1])

SEGS, ROWS = 96, 36          # フードの外側の元の分割（横まわり × 縁から後ろ）
LODS = {                     # フードの横の分割、残す行、縁の管の断面の点、顔を軽くするか
    "full": (96, list(range(36)), 8, False),
    "A": (48, [5, 8, 10, 12, 14, 16, 18, 20, 23, 26, 30], 8, True),
    "B": (32, [5, 9, 12, 15, 18, 21, 25, 30], 4, True),
    "C": (24, [5, 10, 15, 20, 25, 30], 4, True),
    "D": (16, [5, 12, 20, 28], 4, True),
    "E": (32, [5, 9, 12, 15, 18, 21, 25, 30], 4, 2),   # B の服のまま、顔の線と電池も減らす
    "F": (24, [5, 10, 15, 20, 25, 30], 4, 2),          # C の服のまま、同じように減らす
}
VIEWS = {"front": (0, 0, 0), "left": (0.1, 0, -0.45), "right": (0.1, 0, 0.45)}
TEX = {"shell": (512, 128), "rim": (512, 16)}
LIGHT = np.array([-0.45, -0.72, 0.62]) / np.linalg.norm([-0.45, -0.72, 0.62])
HALF = (LIGHT + [0, 0, 1]) / np.linalg.norm(LIGHT + [0, 0, 1])
DELTA = 6.0                  # しわの明暗の差の 1 段


def face_space(a):           # Blender の座標から、顔の座標へ
    return np.stack([a[:, 0], -a[:, 2], -a[:, 1]], 1)


def shade(n):
    d, s = n @ LIGHT, np.maximum(0, n @ HALF)
    return 34 + np.clip(d * 0.62 + 0.38, 0, 1) * 168 + s ** 16 * 50 + np.clip(-d, 0, 1) * 22


def normals(p, f):           # 面の大きさで重みを付けた頂点の法線
    n = np.zeros_like(p)
    c = np.cross(p[f[:, 1]] - p[f[:, 0]], p[f[:, 2]] - p[f[:, 0]])
    for k in range(3):
        np.add.at(n, f[:, k], c)
    return n / np.maximum(1e-9, np.linalg.norm(n, axis=1, keepdims=True))


def wrap_grid(rows, cols):   # 横がつながった格子の三角形
    i, j = np.meshgrid(np.arange(rows - 1), np.arange(cols), indexing="ij")
    a, b = (i * cols + j).ravel(), (i * cols + (j + 1) % cols).ravel()
    return np.concatenate([np.stack([a, b, b + cols], 1), np.stack([a, b + cols, a + cols], 1)])


def bilinear(grid, h, w):
    """横がつながった格子 (行, 列, 値) を、h×w に引き伸ばす。"""
    r = (np.arange(h) + 0.5) / h * (grid.shape[0] - 1)
    c = (np.arange(w) + 0.5) / w * grid.shape[1]
    r0, c0 = np.minimum(r.astype(int), grid.shape[0] - 2), c.astype(int)
    fr, fc = (r - r0)[:, None, None], (c - c0)[None, :, None]
    c1, c0 = (c0 + 1) % grid.shape[1], c0 % grid.shape[1]
    top = grid[r0][:, c0] * (1 - fc) + grid[r0][:, c1] * fc
    low = grid[r0 + 1][:, c0] * (1 - fc) + grid[r0 + 1][:, c1] * fc
    return top * (1 - fr) + low * fr


class Mesh:
    def __init__(self, ob, dg):
        ev = ob.evaluated_get(dg)
        me = ev.to_mesh()
        n = len(me.vertices)
        co, no = np.empty(n * 3, np.float32), np.empty(n * 3, np.float32)
        me.vertices.foreach_get("co", co)
        me.vertex_normals.foreach_get("vector", no)
        m = np.array(ev.matrix_world)
        self.size = float(max(abs(s) for s in ev.matrix_world.to_scale()))
        self.local = face_space(co.reshape(-1, 3)) * SCALE
        self.p = face_space(co.reshape(-1, 3) @ m[:3, :3].T + m[:3, 3]) * SCALE
        no = no.reshape(-1, 3) @ m[:3, :3].T
        self.n = face_space(no / np.maximum(1e-9, np.linalg.norm(no, axis=1, keepdims=True)))
        me.calc_loop_triangles()
        f = np.empty(len(me.loop_triangles) * 3, np.int32)
        me.loop_triangles.foreach_get("vertices", f)
        self.f = f.reshape(-1, 3)[:, ::-1]   # 座標の変換で鏡写しになるので、表裏を戻す
        self.v = np.zeros(n, np.float32)
        if "v" in me.attributes:
            me.attributes["v"].data.foreach_get("value", self.v)
        self.mat = me.materials[0].name
        ev.to_mesh_clear()


def main():
    global SCALE
    bpy.ops.wm.open_mainfile(filepath=ARGS[0])
    import cloth_paint
    import make_parts
    mf = make_parts.mf
    SCALE = 1 / abs(mf.conv((1, 0, 0))[0])
    assert np.allclose(face_space(np.array([mf.conv((1, 2, 3))])) * SCALE, [[1, 2, 3]])
    vl, c = bpy.context.view_layer, bpy.data.objects["FaceControl"]
    c["hood"], c["cloth"], c[POSE] = 4, CLOTH, 1.0

    # ---------- 色 ----------
    names = [n for n in mf.RAMPS]
    flats = {"b_line": (34, 24, 56), "b_shine": (255, 255, 255), "b_blush": (255, 110, 120), "b_shade": (10, 6, 34), "b_monitor": (40, 255, 120)}
    mats = {n: i for i, n in enumerate(names + list(flats))}
    glow = set(make_parts.GLOW) | {"b_shine"}

    def to_linear(x):
        return np.where(x <= 10.31475, x / 255 / 12.92, ((x / 255 + 0.055) / 1.055) ** 2.4)

    def to_srgb(x):
        x = np.clip(x, 0, 1)
        return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055) * 255

    def ramp(name):
        stops = mf.RAMPS[name]
        return np.stack([np.interp(np.arange(256), [s[0] for s in stops], [s[k] for s in stops]) for k in (1, 2, 3)], 1)

    pink, mint = cloth_paint.PINK, cloth_paint.MINT
    used = {1: [pink, (214, 0, 122), (255, 226, 244), mint, (0, 190, 148), (238, 255, 248), cloth_paint.INK],
            2: [(255, 214, 40), (40, 214, 255), cloth_paint.INK], 3: [(60, 255, 140), (214, 255, 232)]}[CLOTH]
    colors = np.array([(0, 0, 0)] + used + used[-1:] * (7 - len(used)), float)   # 余った番号は最後の色で埋める
    for tag, s in (("day", 0.0), ("dark", 1.0)):
        dim, lit = (1 - s) ** 2, 1 - 0.25 * s
        with open(os.path.join(OUT, f"mats_{tag}.bin"), "wb") as f:
            f.write(struct.pack("<ii", len(mats), len(names)))
            for n in mats:
                table = ramp(n) if n in mf.RAMPS else np.repeat([flats[n]], 256, 0).astype(float)
                f.write(np.round(to_srgb(to_linear(table) * (lit if n in glow else dim))).astype(np.uint8).tobytes())
            # 布と柄: [色の番号 16][明るさ 32]。0 はフード、15 は縁の布
            u = np.minimum(255, np.arange(32) * 8.0 + 4)
            lut = np.zeros((16, 32, 3))
            for k, name in ((0, "hoodie"), (15, "hoodie_rim")):
                lut[k] = to_linear(ramp(name))[u.astype(int)] * dim
            for k in range(1, 8):
                lut[k] = to_linear(colors[k])[None] * (u / 255 * 0.6 + 0.42)[:, None] * lit
            f.write(np.round(to_srgb(lut)).astype(np.uint8).tobytes())
            # 顔: [高さの段 32][明るさ 32]。肌に、上の影と下の緑の光を混ぜておく
            y = np.arange(32) * 6.0 - 96 + 3
            face = np.repeat(to_linear(ramp("skin")[u.astype(int)])[None], 32, 0)
            for name, a in (("shade", np.clip((20 - y) / 78, 0, 1)), ("monitor", np.clip((y - 20) / 50, 0, 1))):
                rgb, most = make_parts.TINTS[name]
                a = (a * most)[:, None, None]
                face = face * (1 - a) + to_linear(np.array(rgb, float)) * a
            f.write(np.round(to_srgb(face * dim)).astype(np.uint8).tobytes())

    paint = next(i for i in bpy.data.images if i.name.startswith(f"柄 {CLOTH}"))
    px = np.empty(paint.size[0] * paint.size[1] * 4, np.float32)
    paint.pixels.foreach_get(px)
    px = px.reshape(paint.size[1], paint.size[0], 4)

    def color_index(pos, center=None):
        """フードの元の座標（h, w, 3）から、柄の色の番号。"""
        h, w = pos.shape[:2]
        out = np.zeros((h, w), np.uint8)
        for i in range(h):
            for j in range(w):
                u, v = cloth_paint.uv(*map(float, pos[i, j]), False, tuple(map(float, center[i, j])) if center is not None else None)
                q = px[min(px.shape[0] - 1, int(v * px.shape[0])), int(u % 1 * px.shape[1]) % px.shape[1]]
                if q[3] > 0.5:
                    out[i, j] = 1 + np.argmin(((colors[1:] - q[:3] * 255) ** 2).sum(1))
        return out

    c.rotation_euler = (0, 0, 0)
    c.update_tag()
    vl.update()
    dg = bpy.context.evaluated_depsgraph_get()
    shell, rim = (Mesh(bpy.data.objects[n], dg) for n in ("Hood4Shell", "Hood4Rim"))
    assert len(shell.p) == SEGS * ROWS and len(rim.p) == SEGS * 8, (len(shell.p), len(rim.p))
    high = {"shell": (shade(shell.n) - 0.42 * 255 * shell.v).reshape(ROWS, SEGS, 1), "rim": shade(rim.n).reshape(SEGS, 8, 1).transpose(1, 0, 2)}
    tw, th = TEX["shell"]
    shell_color = color_index(bilinear(shell.local.reshape(ROWS, SEGS, 3), th, tw))
    # 縁の管は、断面もつながっている。絵の縦は断面の 1 周
    ring = rim.local.reshape(SEGS, 8, 3).transpose(1, 0, 2)
    closed = np.concatenate([ring, ring[:1]])
    center = np.repeat(ring.mean(0, keepdims=True), 9, 0)
    rw, rh = TEX["rim"]
    rim_color = color_index(bilinear(closed, rh, rw), bilinear(center, rh, rw))
    rim_color[rim_color == 0] = 15

    def shell_lod(m, cols, rows):
        step = SEGS // cols
        return m.p.reshape(ROWS, SEGS, 3)[rows][:, ::step].reshape(-1, 3), wrap_grid(len(rows), cols)

    def rim_lod(m, cols, around):   # (断面, まわり)。断面の 1 周目と最後は、絵の位置が違うので分ける
        g = m.p.reshape(SEGS, 8, 3).transpose(1, 0, 2)[:: 8 // around][:, :: SEGS // cols]
        return g, wrap_grid(around + 1, cols)

    def orient(p, f, n_ref):   # 外向きの法線に合わせて、三角形の向きをそろえる
        if np.sum(np.cross(p[f[:, 1]] - p[f[:, 0]], p[f[:, 2]] - p[f[:, 0]]) * n_ref[f[:, 0]]) < 0:
            f = f[:, ::-1]
        return f

    def rim_parts(m, cols, around):
        g, f = rim_lod(m, cols, around)
        p = np.concatenate([g, g[:1]]).reshape(-1, 3)
        ref = p - np.tile(g.mean(0), (around + 1, 1))
        f = orient(p, f, ref)
        n = normals(p, f).reshape(around + 1, cols, 3)   # 重ねた列の法線をそろえる
        n[0] = n[-1] = (n[0] + n[-1]) / np.linalg.norm(n[0] + n[-1], axis=1, keepdims=True)
        return p, f, n.reshape(-1, 3)

    def shell_parts(m, cols, rows):
        p, f = shell_lod(m, cols, rows)
        f = orient(p, f, m.n.reshape(ROWS, SEGS, 3)[rows][:, :: SEGS // cols].reshape(-1, 3))
        return p, f, normals(p, f)

    for lod, (cols, rows, around, _) in LODS.items():
        def delta(name, low):
            d = np.round((bilinear(high[name] if name == "shell" else np.concatenate([high[name], high[name][:1]]), *low.shape[:2]) - low)[..., 0] / DELTA)
            return (np.clip(d, -8, 7) + 8).astype(np.uint8)
        p, f, n = shell_parts(shell, cols, rows)
        lowu = shade(n).reshape(len(rows), cols, 1)
        t = (np.arange(th) + 0.5) / th * (ROWS - 1)   # 残した行の間を、元の行の位置で補間する
        full = np.stack([np.stack([np.interp(t, rows, lowu[:, j, 0]) for j in range(cols)], 1)], 2)
        cc = (np.arange(tw) + 0.5) / tw * cols
        c0 = cc.astype(int)
        fc = (cc - c0)[None, :, None]
        low = full[:, c0 % cols] * (1 - fc) + full[:, (c0 + 1) % cols] * fc
        (shell_color * 16 + delta("shell", low)).astype(np.uint8).tofile(os.path.join(OUT, f"tex_{lod}_shell.bin"))
        p, f, n = rim_parts(rim, cols, around)
        low = bilinear(shade(n).reshape(around + 1, cols, 1), rh, rw)
        (rim_color * 16 + delta("rim", low)).astype(np.uint8).tofile(os.path.join(OUT, f"tex_{lod}_rim.bin"))

    # ---------- 形 ----------
    def seam(p, f, u, st, cols, width):
        """絵の左右の端をまたぐ面のために、端の列の頂点を足す。"""
        first = np.arange(0, len(p), cols)
        extra = {int(k): len(p) + i for i, k in enumerate(first)}
        f = f.copy()
        for t in f:
            cs = t % cols
            if cs.max() == cols - 1 and cs.min() == 0:
                for k in range(3):
                    if cs[k] == 0:
                        t[k] = extra[int(t[k])]
        return np.concatenate([p, p[first]]), f, np.concatenate([u, u[first]]), np.concatenate([st, st[first] + [width, 0]])

    counts = []
    for view, rot in VIEWS.items():
        c.rotation_euler = rot
        c.update_tag()
        vl.update()
        dg = bpy.context.evaluated_depsgraph_get()
        parts = {}
        for ob in vl.objects:
            if ob.type == "MESH" and ob.visible_get():
                m = Mesh(ob, dg)
                if m.size > 1e-4:
                    parts[ob.name] = m
        for lod, (cols, rows, around, lite) in LODS.items():
            V, F = [], []
            base = 0
            by_part = {}

            def add(p, f, u, st, mat, mode=0, body=0):
                """mode は 0 = 普通、1 = フードの絵、2 = 縁の絵、3 = 顔の表。body は肩と胸。"""
                nonlocal base
                st = np.zeros((len(p), 2)) if st is None else st
                V.append(np.concatenate([p, np.clip(u, 0, 255)[:, None], st], 1))
                F.append(np.concatenate([f + base, np.tile([mat, mode, body], (len(f), 1))], 1))
                base += len(p)
                by_part[body] = by_part.get(body, 0) + len(p)

            def edge(m, k, width, color):   # 実機の shape() と同じ、上下の縁のぼかし
                g = m.p.reshape(-1, 3, 3)
                for j, sign in ((0, -1), (2, 1)):
                    out = g[:, j] + [0, sign * width, 0]
                    p = np.concatenate([out, g[:, j]])
                    i, n = np.arange(k - 1), k
                    f = np.concatenate([np.stack([i, i + 1, i + 1 + n], 1), np.stack([i, i + 1 + n, i + n], 1)])
                    if sign > 0:
                        f = f[:, ::-1]
                    add(p, f, np.concatenate([np.zeros(n), np.full(n, 255.0)]), None, mats[color], 0, 3)

            for name, m in parts.items():
                if name in ("Hood4Shell", "Hood4Rim"):
                    continue
                m = copy.copy(m)   # 下で形を差し替えるので、次の段階に残さない
                body = int(name.startswith("Body"))
                if m.mat in ("eye", "mouth", "tongue", "line", "lash", "shine", "blush", "shade", "monitor"):
                    q = m.p[m.f]
                    back = np.cross(q[:, 1] - q[:, 0], q[:, 2] - q[:, 0])[:, 2] < 0
                    m.f = np.where(back[:, None], m.f[:, ::-1], m.f)
                if name == "BodyTorso":
                    ref = m.p - m.p.mean(0)
                    m.f = orient(m.p, m.f, ref)
                    if np.sum(m.n * ref) < 0:
                        m.n = -m.n
                if lite and name in ("HoodShade", "HoodGlow"):
                    continue   # 顔の色の表に入れてある
                if lite == 2 and m.mat in ("lash", "line", "blush", "mouth"):   # 列を半分にする
                    g = m.p.reshape(-1, 3, 3)
                    g, vv = g[::2], m.v.reshape(-1, 3)[::2] if len(m.v) else None
                    k = len(g)
                    i, j = np.meshgrid(np.arange(k - 1), np.arange(2), indexing="ij")
                    q = (i * 3 + j).ravel()
                    m.p, m.v = g.reshape(-1, 3), vv.ravel()
                    m.f = np.concatenate([np.stack([q, q + 3, q + 4], 1), np.stack([q, q + 4, q + 1], 1)])
                if lite == 2 and name.startswith(("BatBody", "BatBand", "BatNub")):   # 断面を 14 角形から 7 角形にする
                    ring = m.p.reshape(-1, 14, 3)[:, ::2]
                    rn = m.n.reshape(-1, 14, 3)[:, ::2].reshape(-1, 3)
                    p = ring.reshape(-1, 3)
                    f, last = wrap_grid(len(ring), 7), len(p) - 7
                    f = orient(p, f, rn)
                    cap = np.array([[last, last + a, last + a + 1] for a in range(1, 6)])
                    f = np.concatenate([f, cap, cap[:, ::-1]])
                    add(p, f, shade(rn), None, mats[m.mat], 0, 4)
                    continue
                if name == "Head":
                    keep = list(range(15)) if not lite else list(range(11)) if lod == "A" else [1, 3, 5, 7, 9, 10]
                    step = 1 if not lite or lod == "A" else 2
                    idx = np.concatenate([[0]] + [1 + r * 36 + np.arange(0, 36, step) for r in keep])
                    k = 36 // step
                    j = np.arange(k)
                    f = np.concatenate([np.stack([np.zeros(k, int), 1 + j, 1 + (j + 1) % k], 1), wrap_grid(len(keep), k) + 1])
                    p = m.p[idx]
                    f = np.concatenate([orient(p, f[:k], m.n[idx]), orient(p, f[k:], m.n[idx])])
                    st = np.stack([np.clip((m.local[idx, 1] + 96) / 6, 0, 31), np.zeros(len(idx))], 1)
                    add(p, f, shade(m.n[idx]), st, mats["skin"], 3 if lite else 0, 2)
                    continue
                if lite and name == "Hood4Inside":
                    g = m.p.reshape(4, 36, 3)[:, 1::2].copy()   # 頂点の尖り（27 列目）を残す
                    wide = int(np.argmax(np.ptp(g[:, :, 0], axis=1)))   # 一番広い輪を、縁の管の中まで広げる
                    g[wide] = g[wide].mean(0) + (g[wide] - g[wide].mean(0)) * 1.05
                    p = g.reshape(-1, 3)
                    f = orient(p, wrap_grid(4, 18), m.n.reshape(4, 36, 3)[:, 1::2].reshape(-1, 3))
                    f = np.concatenate([f, np.stack([np.full(16, 54), 55 + np.arange(16), 56 + np.arange(16)], 1)])
                    add(p, np.concatenate([f, f[:, ::-1]]), np.full(len(p), 40.0), None, mats["lining"], 0, 7)   # 内側から見る
                    continue
                if lite and name.startswith("BatLevel"):   # 目盛りは四角形 1 つにする
                    lo, hi = m.local.min(0), m.local.max(0)
                    pick = [int(np.argmin(np.abs(m.local - [x, y, hi[2]]).sum(1))) for x, y in ((lo[0], lo[1]), (hi[0], lo[1]), (hi[0], hi[1]), (lo[0], hi[1]))]
                    add(m.p[pick] + [0, 0, 0.6], np.array([[0, 1, 2], [0, 2, 3]]), 170 * np.ones(4), None, mats["led"], 0, 4)
                    continue
                if m.mat in ("shade", "monitor"):
                    add(m.p, m.f, m.v * make_parts.TINTS[m.mat][1] * 255, None, mats["b_" + m.mat], 0, 8)
                elif m.mat == "blush":
                    add(m.p, m.f, m.v * 190 * mf.POSES[POSE]["blush"], None, mats["b_blush"], 0, 3)
                elif m.mat in ("eye", "mouth", "tongue", "line", "lash", "shine"):
                    u = 10 + m.v * 215 if m.mat == "eye" else np.zeros(len(m.p))
                    if m.mat != "tongue" or POSE != "smirk_r":   # 口を閉じていると、舌は出ない
                        add(m.p, m.f, u, None, mats[m.mat], 0, 3)
                        if lite:
                            edge(m, len(m.p) // 3, 0.9, "b_shine" if m.mat == "shine" else "b_line")
                else:
                    u = shade(m.n) - 0.42 * 255 * m.v
                    if name == "BodyTorso":
                        s = np.array([cloth_paint.uv(*map(float, q), True) for q in m.local])
                        # 肩と胸は 1 枚の絵にする前提なので、元の形と柄でそのまま描く（s, t は元の柄の絵の位置）
                        f = m.f.copy()
                        st = np.stack([s[:, 0] * px.shape[1], s[:, 1] * px.shape[0]], 1)
                        tri = st[f][:, :, 0]
                        cut = tri.max(1) - tri.min(1) > px.shape[1] / 2   # 端をまたぐ面は、頂点を足してつなぐ
                        p2, st2, u2 = [m.p], [st], [u]
                        n2 = len(m.p)
                        for t in np.nonzero(cut)[0]:
                            for k in range(3):
                                i = f[t, k]
                                if st[i, 0] < px.shape[1] / 2:
                                    p2.append(m.p[i:i + 1]); u2.append(u[i:i + 1]); st2.append(st[i:i + 1] + [px.shape[1], 0])
                                    f[t, k] = n2
                                    n2 += 1
                        add(np.concatenate(p2), f, np.concatenate(u2), np.concatenate(st2), mats["hoodie"], 4, 1)
                    else:
                        both = m.mat == "lining"
                        add(m.p, np.concatenate([m.f, m.f[:, ::-1]]) if both else m.f, u, None, mats[m.mat], 0, body or (7 if both else 4 if name.startswith("Bat") else 0))
            m = parts["Hood4Shell"]
            p, f, n = shell_parts(m, cols, rows)
            rr, cc = np.meshgrid(rows, np.arange(cols), indexing="ij")
            st = np.stack([cc.ravel() * tw / cols, rr.ravel() * th / (ROWS - 1)], 1)
            p, f, u, st = seam(p, f, shade(n), st, cols, tw)
            add(p, f, u, st, mats["hoodie"], 1, 5)
            p, f, n = rim_parts(parts["Hood4Rim"], cols, around)
            rr, cc = np.meshgrid(np.arange(around + 1), np.arange(cols), indexing="ij")
            st = np.stack([cc.ravel() * rw / cols, rr.ravel() * rh / around], 1)
            p, f, u, st = seam(p, f, shade(n), st, cols, rw)
            add(p, f, u, st, mats["hoodie_rim"], 2, 6)
            V, F = np.concatenate(V).astype("<f4"), np.concatenate(F).astype("<i4")
            with open(os.path.join(OUT, f"mesh_{lod}_{view}.bin"), "wb") as fp:
                fp.write(struct.pack("<ii", len(V), len(F)) + V.tobytes() + F.tobytes())
            if view == "front":
                counts.append(f"{lod}: 頂点 {len(V)} 三角形 {len(F)} 部品ごとの頂点 {dict(sorted(by_part.items()))}")
    # 肩と胸を描くための、元の柄の絵（色の番号）
    idx = np.zeros(px.shape[:2], np.uint8)
    flat = px[..., :3][px[..., 3] > 0.5] * 255
    best, pick = np.full(len(flat), 1e18), np.zeros(len(flat), np.uint8)
    for k in range(1, 8):
        d = ((flat - colors[k]) ** 2).sum(1)
        pick, best = np.where(d < best, k, pick).astype(np.uint8), np.minimum(d, best)
    idx[px[..., 3] > 0.5] = pick
    with open(os.path.join(OUT, "torso.bin"), "wb") as f:
        f.write(struct.pack("<ii", px.shape[1], px.shape[0]) + idx.tobytes())
    return "OK\n" + "\n".join(counts) + f"\n縁の色: {np.bincount(rim_color.ravel()).tolist()} フードの色: {np.bincount(shell_color.ravel()).tolist()}"


try:
    msg = main()
except BaseException:
    msg = "NG\n" + traceback.format_exc()
open(LOG + ".tmp", "w", encoding="utf-8").write(msg)
os.replace(LOG + ".tmp", LOG)
