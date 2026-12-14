"""ゴールデンの .blend から、実機用のデータ agent/components/face3d/face3d_data.cpp を作る（.blend は保存しない）。

  blender --background --factory-startup --python export_face.py -- <.blend> <blender フォルダー（make_parts.py など）> <出力 .cpp> <結果のテキスト>

座標は頭が基準（右・下・手前が正、単位は画素）。フードの柄の絵は 1 画素 8 bit で、上の 4 bit が色の番号、
下の 4 bit が、粗い形では出せないしわの明暗の差。右半分だけを持ち、左右どちらの頂点も「軸からの距離」で引く。
軸は頭頂から画面の左へ 16 ずらしてある（1 周 512）。頂点の列の間隔も 16 なので、軸をまたぐ三角形はない。
"""
import math
import os
import sys
import traceback

import bpy
import numpy as np

ARGS = sys.argv[sys.argv.index("--") + 1:]
sys.dont_write_bytecode = True
sys.path.insert(0, ARGS[1])

SEGS, ROWS = 96, 36                                        # フードの外側の元の分割（横まわり × 縁から後ろ）
COLS, KEEP, AROUND = 32, [5, 9, 12, 15, 18, 21, 25, 30], 4   # 実機で残す横の分割、行、縁の管の断面の点
TW, AXIS = 512, 512 * 3 // 4 - 16
TH = {"shell": 128, "rim": 16}
OCT = 255                                                  # 法線の細かさ（face3d_data.h の kOct）
DELTA = 6.0                                                # しわの明暗の差の 1 段（raster.cpp と合わせる）
RIM_COLOR = 8                                              # 縁の布の色の番号（0 はフードの布、1〜7 は柄）
RAMPS = "skin lining ivory bronze steel led eye mouth tongue lash line shine".split()   # face3d_data.h の Mat と同じ並び
POSES = "neutral wide2 angry sad doubt sleepy smirk_l smirk_r pout_l pout_r grin_l grin_r".split()   # FaceEmotion と同じ並び
LIGHT = np.array([-0.45, -0.72, 0.62]) / np.linalg.norm([-0.45, -0.72, 0.62])
HALF = (LIGHT + [0, 0, 1]) / np.linalg.norm(LIGHT + [0, 0, 1])
BAYER = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]])


def face_space(a):   # Blender の座標から、顔の座標へ
    return np.stack([a[:, 0], -a[:, 2], -a[:, 1]], 1)


def shade(n):
    d, s = n @ LIGHT, np.maximum(0, n @ HALF)
    return 34 + np.clip(d * 0.62 + 0.38, 0, 1) * 168 + s ** 16 * 50 + np.clip(-d, 0, 1) * 22


def normals(p, f):   # 面の大きさで重みを付けた頂点の法線
    n = np.zeros_like(p)
    c = np.cross(p[f[:, 1]] - p[f[:, 0]], p[f[:, 2]] - p[f[:, 0]])
    for k in range(3):
        np.add.at(n, f[:, k], c)
    return n / np.maximum(1e-9, np.linalg.norm(n, axis=1, keepdims=True))


def unfold_normal(q):   # raster.cpp の normal と同じ
    z = OCT - np.abs(q).sum(-1)
    t = np.maximum(-z, 0)[..., None]
    n = np.concatenate([q + np.where(q < 0, t, -t), z[..., None]], -1).astype(float)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)


def fold_normal(n):   # 法線を八面体に移して広げ、近い 4 つの格子点から、向きが一番合うものを選ぶ
    n = n / np.abs(n).sum(1, keepdims=True)
    q = np.where(n[:, 2:] < 0, (1 - np.abs(n[:, 1::-1])) * np.where(n[:, :2] < 0, -1, 1), n[:, :2])
    q = np.floor(q * OCT).astype(int)
    q = np.clip(np.stack([q + [i, j] for i in (0, 1) for j in (0, 1)], 1), -OCT, OCT)
    return q[np.arange(len(q)), np.argmax((unfold_normal(q) * n[:, None]).sum(-1), 1)]


def faces(first, rows, cols, flip=0):   # つながり（face3d_data.h の Block）の三角形。raster.cpp の raster_tris と同じ
    if rows < 2:
        j = np.arange(cols - 1 + rows)
        f = np.stack([0 * j, 1 + j, 1 + (j + 1) % cols], 1)
    else:
        i, j = np.meshgrid(np.arange(rows - 1), np.arange(cols), indexing="ij")
        a, b = (i * cols + j).ravel(), (i * cols + (j + 1) % cols).ravel()
        f = np.concatenate([np.stack([a, b, b + cols], 1), np.stack([a, b + cols, a + cols], 1)])
    return first + (f[:, ::-1] if flip else f)


def inward(p, f, ref):   # 外向きの ref に対して、三角形が裏向きか
    return np.sum(np.cross(p[f[:, 1]] - p[f[:, 0]], p[f[:, 2]] - p[f[:, 0]]) * ref[f[:, 0]]) < 0


def block(p, ref, first, rows, cols):   # 外向きの ref に向きを合わせた、つながり
    return first, rows, cols, inward(p, faces(first, rows, cols), ref)


def bilinear(grid, h, w):
    """横がつながった格子 (行, 列, 値) を、h×w に引き伸ばす。"""
    r, c = (np.arange(h) + 0.5) / h * (grid.shape[0] - 1), (np.arange(w) + 0.5) / w * grid.shape[1]
    r0, c0 = np.minimum(r.astype(int), grid.shape[0] - 2), c.astype(int)
    fr, fc = (r - r0)[:, None, None], (c - c0)[None, :, None]
    c1, c0 = (c0 + 1) % grid.shape[1], c0 % grid.shape[1]
    top = grid[r0][:, c0] * (1 - fc) + grid[r0][:, c1] * fc
    low = grid[r0 + 1][:, c0] * (1 - fc) + grid[r0 + 1][:, c1] * fc
    return top * (1 - fr) + low * fr


def to_linear(x):
    return np.where(x <= 10.31475, x / 255 / 12.92, ((x / 255 + 0.055) / 1.055) ** 2.4)


def to_srgb(x):
    x = np.clip(x, 0, 1)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055) * 255


class Mesh:
    """p と n は、base（頭。肩と胸では世界）を基準にした位置と法線。local は部品そのものの座標。"""

    def __init__(self, ob, dg, base):
        ev = ob.evaluated_get(dg)
        me = ev.to_mesh()
        n = len(me.vertices)
        co, no = np.empty(n * 3, np.float32), np.empty(n * 3, np.float32)
        me.vertices.foreach_get("co", co)
        me.vertex_normals.foreach_get("vector", no)
        m = np.array(base @ ev.matrix_world)
        co, no = co.reshape(-1, 3), no.reshape(-1, 3) @ m[:3, :3].T
        self.local = face_space(co) * SCALE
        self.p = face_space(co @ m[:3, :3].T + m[:3, 3]) * SCALE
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


# ---------- C++ の書き出し ----------
def numbers(a, per=64):
    a = [str(int(v)) for v in np.asarray(a).ravel()]
    return ",\n".join(",".join(a[i:i + per]) for i in range(0, len(a), per))


class Out:
    def __init__(self):
        self.text, self.log = [], []
        self.vertices = {}

    def entry(self, part):
        name, src, fields = part
        indices = ""
        if src != name:
            # 座標・法線が量子化後に完全に一致する頂点だけを共有する。
            index = {tuple(v): j for j, v in enumerate(self.vertices[src])}
            ids = [index[tuple(v)] for v in self.vertices[name]]
            if ids != list(range(len(ids))):
                self.text.append(f"static const uint16_t i_{name}[] = {{\n{numbers(ids)}}};")
                indices = f", i_{name}"
        return f"{{v_{src}, {fields}{indices}}}"

    def part(self, name, p, n, blocks, mat, st=None, flat=0):
        """部品を 1 つ書き、部品の表に入れる情報を返す。flat が 0 でなければ、明るさはその値で一定。"""
        row = np.round(np.concatenate([p * 64, np.zeros((len(p), 2)) if n is None else fold_normal(n)], 1))
        f = np.concatenate([faces(*b) for b in blocks])
        assert np.abs(row).max() < 32768 and np.abs(row[:, 2]).max() < 8192 and f.max() < len(p) and max(max(b[1:3]) for b in blocks) < 256, name
        self.vertices[name] = row
        src = {"head_hood": "head_bare", "hood_ivory": "bare_ivory", "hood_bronze": "bare_bronze",
               "hood_steel": "bare_steel"}.get(name, name)
        if src == name:
            self.text.append(f"static const RigidVert v_{name}[] = {{\n" +
                             ",\n".join("{" + numbers(r) + "}" for r in row) + "};")
        if st is not None:
            self.text.append(f"static const TexPos p_{name}[] = {{\n{numbers(np.round(st * 64), 60)}}};")
        self.text.append(f"static const Block b_{name}[] = {{" + ", ".join("{%d, %d, %d, %d}" % b for b in blocks) + "};")
        self.log.append(f"{name}: 頂点 {len(p)} 三角形 {len(f)}")
        return name, src, f"{f'p_{name}' if st is not None else 'nullptr'}, b_{name}, {len(p)}, {len(blocks)}, {mat}, {flat}"


def head_part(out, name, m, rings, step, mat):
    idx = np.concatenate([[0]] + [1 + r * 36 + np.arange(0, 36, step) for r in rings])
    k = 36 // step
    p, n = m.p[idx], m.n[idx]
    blocks = [block(p, n, 0, 1, k), block(p, n, 1, len(rings), k)]
    if mat == "SKIN":
        # face3d_update で省く輪は、傾きによらず全三角形が裏向きであること。
        # 量子化後の面で、カメラ方向と面法線の内積の上限から面までの距離 / 焦点距離を引く。
        # 呼吸による移動（1.8 / 620）と投影の丸めに余裕を残す。
        assert len(rings) == 11 and k == 36 and blocks[1][3]
        grid = np.round(p * 64) / 64
        for row, z in enumerate((0.999, 0.98, 0.95, 0.91), 7):
            a, b, c = grid[faces(1 + (row - 1) * k, 2, k, 1)].transpose(1, 0, 2)
            normal = np.cross(b - a, c - a)
            normal /= np.linalg.norm(normal, axis=1, keepdims=True)
            assert np.all(normal[:, 2] < 0)
            upper = z * normal[:, 2] + math.sqrt(1 - z * z) * np.linalg.norm(normal[:, :2], axis=1)
            assert np.max(upper - (a * normal).sum(1) / EYE) < -0.04
    st = None
    if mat == "HOOD_FACE":
        st = np.stack([np.clip((m.local[idx, 1] + 96) / 6, 0, 31), np.zeros(len(idx))], 1)   # 顔の色の表の、高さの段
    return out.part(name, p, n, blocks, mat, st)


def tube_part(out, name, m, mat, step):   # 断面が 14 角形の、電池の部品
    k = 14 // step
    p, n = (a.reshape(-1, 14, 3)[:, ::step].reshape(-1, 3) for a in (m.p, m.n))
    blocks = [block(p, n, 0, len(p) // k, k)]
    for end in (0, len(p) - k):   # 両端のふた
        blocks.append(block(p, np.tile(p[end:end + k].mean(0) - p.mean(0), (len(p), 1)), end, 0, k - 1))
    return out.part(name, p, n, blocks, mat)


def level_part(out, name, m):   # 電池の目盛りは、四角形 1 つ
    lo, hi = m.local.min(0), m.local.max(0)
    pick = [int(np.argmin(np.abs(m.local - [x, y, hi[2]]).sum(1))) for x, y in ((lo[0], lo[1]), (hi[0], lo[1]), (hi[0], hi[1]), (lo[0], hi[1]))]
    return out.part(name, m.p[pick] + [0, 0, 0.8], None, [(0, 0, 3, 0)], "LED", flat=170)


def inside_part(out, m, rim):
    cols = np.arange(1, 36, 2)   # 頭頂のとがり（27 列目）を残す
    g = m.p.reshape(4, 36, 3)[[0, 2, 3]][:, cols].copy()   # 色が一定で、ほとんど顔に隠れるので、輪は 3 つで足りる。奥はふさがない
    center = rim.p.reshape(SEGS, 8, 3).mean(1)   # 一番前の輪は、縁の管の中心に合わせる（横から見てもすき間ができない）
    g[0] = center[np.round(cols * SEGS / 36).astype(int)]
    p = g.reshape(-1, 3)
    blocks = [(0, 3, 18, 0)]   # LINING は raster_tris で両面を描く
    return out.part("inside", p, None, blocks, "LINING", flat=40)


def fold(cols):   # 列ごとの、折り返す軸からの距離
    s = np.arange(cols) * TW / cols
    e = np.abs((s - AXIS + TW / 2) % TW - TW / 2)
    step = TW / cols
    assert AXIS % step == 0 and np.all(np.abs(np.diff(np.append(e, e[0]))) == step), "三角形が軸をまたぐ"
    return e


def cloth_parts(out, shell, rim, index_of):
    """フードと縁。形と、半分に折った柄の絵。"""
    grid = shell.p.reshape(ROWS, SEGS, 3)[KEEP][:, :: SEGS // COLS]
    p = grid.reshape(-1, 3)
    b = block(p, shell.n.reshape(ROWS, SEGS, 3)[KEEP][:, :: SEGS // COLS].reshape(-1, 3), 0, len(KEEP), COLS)
    n = normals(p, faces(*b))
    rr, cc = np.meshgrid(KEEP, fold(COLS), indexing="ij")
    parts = [out.part("shell", p, n, [b], "SHELL", np.stack([cc.ravel(), rr.ravel() * TH["shell"] / (ROWS - 1)], 1))]
    # しわ: 元の形の明るさから、粗い形の明るさ（残した行の間は補間）を引いた差
    low = shade(n).reshape(len(KEEP), COLS)
    t = (np.arange(TH["shell"]) + 0.5) / TH["shell"] * (ROWS - 1)
    low = np.stack([np.interp(t, KEEP, low[:, j]) for j in range(COLS)], 1)
    x = (np.arange(TW) + 0.5) / TW * COLS
    i, fx = x.astype(int), x - x.astype(int)
    low = low[:, i % COLS] * (1 - fx) + low[:, (i + 1) % COLS] * fx
    high = bilinear((shade(shell.n) - 0.42 * 255 * shell.v).reshape(ROWS, SEGS, 1), TH["shell"], TW)[..., 0]
    color = index_of(bilinear(shell.local.reshape(ROWS, SEGS, 3), TH["shell"], TW), None)
    half_of = (AXIS + np.arange(TW // 2)) % TW

    def texture(name, color, delta):
        d = (np.clip(np.round(delta / DELTA), -8, 7) + 8).astype(int)
        out.text.append(f"const uint8_t kTex{name}[] = {{\n{numbers((color * 16 + d)[:, half_of], 200)}}};")
    texture("Shell", color, high - low)

    # 縁の管は、断面の 1 周目と最後で絵の位置が違うので、頂点を分けて法線だけそろえる
    g = rim.p.reshape(SEGS, 8, 3).transpose(1, 0, 2)[:: 8 // AROUND][:, :: SEGS // COLS]
    p = np.concatenate([g, g[:1]]).reshape(-1, 3)
    b = block(p, p - np.tile(g.mean(0), (AROUND + 1, 1)), 0, AROUND + 1, COLS)
    n = normals(p, faces(*b)).reshape(AROUND + 1, COLS, 3)
    n[0] = n[-1] = (n[0] + n[-1]) / np.linalg.norm(n[0] + n[-1], axis=1, keepdims=True)
    n = n.reshape(-1, 3)
    rr, cc = np.meshgrid(np.arange(AROUND + 1), fold(COLS), indexing="ij")
    parts.append(out.part("rim", p, n, [b], "RIM", np.stack([cc.ravel(), rr.ravel() * TH["rim"] / AROUND], 1)))
    low = bilinear(shade(n).reshape(AROUND + 1, COLS, 1), TH["rim"], TW)[..., 0]
    u = shade(rim.n).reshape(SEGS, 8, 1).transpose(1, 0, 2)
    high = bilinear(np.concatenate([u, u[:1]]), TH["rim"], TW)[..., 0]
    ring = rim.local.reshape(SEGS, 8, 3).transpose(1, 0, 2)
    center = np.repeat(ring.mean(0, keepdims=True), 9, 0)
    color = index_of(bilinear(np.concatenate([ring, ring[:1]]), TH["rim"], TW), bilinear(center, TH["rim"], TW))
    color[color == 0] = RIM_COLOR
    texture("Rim", color, high - low)
    return parts


def body_sprite(out, meshes, color_at, cloth, ramp, glow):
    """肩と胸を、正面から 1 枚の絵にし、行ごとに透明でない区間だけを書く。色は最大 255 色（番号は 1 から）。glow の色は、暗くなるエモートでも光って残る。"""
    zb, key = np.full((240, 320), -1e9), np.full((240, 320), -1)
    table, ids = [], {}
    for m in meshes:
        k = EYE / (EYE - m.p[:, 2])
        x, y = 160 + m.p[:, 0] * k, CY + m.p[:, 1] * k
        u = shade(m.n) - 0.42 * 255 * m.v
        for t in m.f:
            (x0, x1, x2), (y0, y1, y2) = x[t], y[t]
            area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
            if area <= 1e-6:
                continue
            xs = np.arange(max(0, math.ceil(min(x[t]) - 0.5)), min(320, math.ceil(max(x[t]) - 0.5)))
            ys = np.arange(max(0, math.ceil(min(y[t]) - 0.5)), min(240, math.ceil(max(y[t]) - 0.5)))
            for py in ys:
                for px in xs:
                    w1 = ((px + 0.5 - x0) * (y2 - y0) - (py + 0.5 - y0) * (x2 - x0)) / area
                    w2 = ((x1 - x0) * (py + 0.5 - y0) - (y1 - y0) * (px + 0.5 - x0)) / area
                    w = np.array([1 - w1 - w2, w1, w2])
                    if w.min() < -1e-6 or w @ m.p[t, 2] <= zb[py, px]:
                        continue
                    zb[py, px] = w @ m.p[t, 2]
                    level = int(np.clip(int(w @ u[t]) + (BAYER[py & 3, px & 3] >> 1) - 4, 0, 255)) >> 3
                    entry = (m.mat, color_at(w @ m.local[t]) if m.mat == "hoodie" else 0, level)
                    if entry not in ids:
                        ids[entry] = len(table) + 1
                        mat, c, lv = entry
                        rgb = cloth[c, lv] if mat == "hoodie" else ramp(mat)[min(255, lv * 8 + 4)]
                        table.append([*np.round(rgb), int(c > 0 if mat == "hoodie" else mat in glow)])
                    key[py, px] = ids[entry]
    assert len(table) < 256, len(table)
    yy, xx = np.nonzero(key > 0)
    y0, y1, x0, x1 = yy.min(), yy.max() + 1, xx.min(), xx.max() + 1
    out.text.append(f"const uint8_t kBodyColors[][4] = {{\n{numbers(table, 60)}}};\nconst int kBodyColorCount = {len(table)};")
    spans, pixels = [], []
    for row in key[y0:y1]:
        x = np.nonzero(row > 0)[0]
        assert len(x) and len(x) == x[-1] - x[0] + 1 and x[-1] < 256, "肩と胸の行が、1 続きでない"
        spans.append((len(pixels), x[0], len(x)))
        pixels.extend(row[x])
    out.text.append(f"const Span kBodySpans[] = {{\n{numbers(spans, 60)}}};")
    out.text.append(f"const uint8_t kBodyPixels[] = {{\n{numbers(pixels, 200)}}};")
    out.text.append(f"const int kBodyTop = {y0}, kBodyRows = {y1 - y0};")
    out.log.append(f"肩と胸: {x1 - x0}×{y1 - y0}、{len(table)} 色、左上 ({x0}, {y0})")


def main():
    global SCALE, EYE, CY
    bpy.ops.wm.open_mainfile(filepath=ARGS[0])
    import cloth_paint
    import face_design
    import make_parts
    mf = make_parts.mf
    SCALE, EYE, CY = 1 / mf.UNIT, mf.EYE_DIST, mf.CY
    c = bpy.data.objects["FaceControl"]
    c["hood"], c["cloth"] = 4, 1
    c.rotation_euler = (0, 0, 0)
    c.update_tag()
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    to_head = bpy.data.objects["Head"].evaluated_get(dg).matrix_world.inverted()
    world = type(to_head).Identity(4)
    band = make_parts.BANDS[c["band"]]

    def get(name, base=to_head):
        return Mesh(bpy.data.objects[name], dg, base)

    out = Out()
    glow = set(make_parts.GLOW)

    # ---------- 色（暗くなる前。raster.cpp が shadow に合わせて暗くする） ----------
    def ramp(name):
        stops = mf.RAMPS[name]
        return np.stack([np.interp(np.arange(256), [s[0] for s in stops], [s[k] for s in stops]) for k in (1, 2, 3)], 1)

    assert band == RAMPS[3], "帯の色が変わったら、RAMPS と Mat も変える"
    out.text.append("const Ramp kRamps[RAMPS] = {\n" + ",\n".join(
        f"{{{int(n in glow)}, {{" + ", ".join("{%d, %d, %d, %d}" % s for s in mf.RAMPS[n]) + f"}}}}  /* {n} */" for n in RAMPS) + "};")
    colors = np.array([(0, 0, 0), cloth_paint.PINK, (214, 0, 122), (255, 226, 244), cloth_paint.MINT, (0, 190, 148),
                       (238, 255, 248), cloth_paint.INK], float)
    u = np.minimum(255, np.arange(32) * 8.0 + 4)
    cloth = np.zeros((9, 32, 3))
    cloth[0], cloth[RIM_COLOR] = ramp("hoodie")[u.astype(int)], ramp("hoodie_rim")[u.astype(int)]
    for k in range(1, 8):
        cloth[k] = to_srgb(to_linear(colors[k])[None] * (u / 255 * 0.6 + 0.42)[:, None])
    out.text.append(f"const uint8_t kCloth[9][32][3] = {{\n{numbers(np.round(cloth), 96)}}};")
    y = np.arange(32) * 6.0 - 96 + 3   # フードの中の顔: [高さの段][明るさ]。肌に、上の影と下の緑の光を混ぜておく
    face = np.repeat(to_linear(ramp("skin")[u.astype(int)])[None], 32, 0)
    for name, a in (("shade", np.clip((20 - y) / 78, 0, 1)), ("monitor", np.clip((y - 20) / 50, 0, 1))):
        rgb, most = make_parts.TINTS[name]
        a = (a * most)[:, None, None]
        face = face * (1 - a) + to_linear(np.array(rgb, float)) * a
    out.text.append(f"const uint8_t kHoodFace[32][32][3] = {{\n{numbers(np.round(to_srgb(face)), 96)}}};")

    # ---------- 柄 ----------
    paint = next(i for i in bpy.data.images if i.name.startswith("柄 1"))
    px = np.empty(paint.size[0] * paint.size[1] * 4, np.float32)
    paint.pixels.foreach_get(px)
    px = px.reshape(paint.size[1], paint.size[0], 4)

    def color_at(pos, torso=True, center=None):
        s, t = cloth_paint.uv(*map(float, pos), torso, center)
        q = px[min(px.shape[0] - 1, int(t * px.shape[0])), int(s % 1 * px.shape[1]) % px.shape[1]]
        return 1 + int(np.argmin(((colors[1:] - q[:3] * 255) ** 2).sum(1))) if q[3] > 0.5 else 0

    def index_of(pos, center):
        return np.array([[color_at(pos[i, j], False, tuple(map(float, center[i, j])) if center is not None else None)
                          for j in range(pos.shape[1])] for i in range(pos.shape[0])])

    # ---------- 形 ----------
    head, tubes = get("Head"), [("BatBody", "IVORY"), (f"BatBand{c['band']}", "BRONZE"), ("BatNub", "STEEL")]
    hood = cloth_parts(out, get("Hood4Shell"), get("Hood4Rim"), index_of)
    hood.append(head_part(out, "head_hood", head, [1, 3, 5, 7, 9, 10], 2, "HOOD_FACE"))
    hood += [tube_part(out, f"hood_{mat.lower()}", get(n), mat, 2) for n, mat in tubes]
    hood.append(inside_part(out, get("Hood4Inside"), get("Hood4Rim")))
    bare = [head_part(out, "head_bare", head, [1, 3] + list(range(5, 14)), 1, "SKIN")]   # 正面側は 1 つおき、最後の輪は ±25 度の範囲では裏側
    bare += [tube_part(out, f"bare_{mat.lower()}", get(n), mat, 2 if mat == "STEEL" else 1) for n, mat in tubes]   # 先の金具は半径 5 画素
    levels = [level_part(out, f"level{k}", get(f"BatLevel{k}")) for k in range(1, 5)]
    for name, parts in (("Hood", hood), ("Bare", bare), ("Level", levels)):
        out.text.append(f"const Part k{name}Parts[] = {{\n" + ",\n".join(map(out.entry, parts)) + f"}};\nconst int k{name}PartCount = {len(parts)};")
    bodies = [get(o.name, world) for o in bpy.data.objects if o.name.startswith("Body") and o.type == "MESH"]
    for m in bodies:   # 肩と胸は外向きにそろえる
        if m.mat == "hoodie":
            ref = m.p - m.p.mean(0)
            m.f = m.f[:, ::-1] if inward(m.p, m.f, ref) else m.f
            m.n = -m.n if np.sum(m.n * ref) < 0 else m.n
    body_sprite(out, bodies, color_at, cloth, ramp, glow)
    m = c.evaluated_get(dg).matrix_world
    out.text.append(f"const float kHoodScale = {m.to_scale()[0]:.4f}f, kHoodY = {-m.translation[2] * SCALE:.3f}f;")

    # ---------- 表情 ----------
    out.text.append("const Pose kPoses[FACE_EMOTIONS] = {\n" + ",\n".join(
        "{" + ", ".join(f"{float(face_design.POSES[n][k])!r}f" for k in face_design.KEYS) + f"}}  /* {n} */" for n in POSES) + "};")

    with open(ARGS[2], "w", encoding="utf-8", newline="\n") as fp:
        fp.write("// tools/face3d/export_face.py が作るファイル。手で直さない\n#include \"face3d_data.h\"\n\n" + "\n".join(out.text) + "\n")
    return "OK\n" + "\n".join(out.log)


try:
    msg = main()
except BaseException:
    msg = "NG\n" + traceback.format_exc()
open(ARGS[3] + ".tmp", "w", encoding="utf-8").write(msg)
os.replace(ARGS[3] + ".tmp", ARGS[3])
