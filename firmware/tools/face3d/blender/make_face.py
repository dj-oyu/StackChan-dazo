"""顔（agent/components/face3d/face3d.cpp）を、Blender で編集できるモデルにする。

  blender --background --factory-startup --python make_face.py -- <出力 .blend> [確認用の画像を書き出すフォルダー]

形・色・光の式は face3d.cpp と同じ。1 単位 = 100 画素、正面は -Y（テンキーの 1）。
すでにある .blend は、編集した内容を消さないように上書きしない。
"""
import math
import os
import sys

import bpy
from mathutils import Vector

A, B, C = 112, 84, 78          # 頭の大きさ（face3d.cpp の kA, kB, kC）
RINGS, SEGS, COLS = 15, 36, 12
EYE_DIST, CY = 620, 134        # カメラまでの距離と、頭の中心の画面での行
UNIT = 0.01
POSE_KEYS = "top bottom slant brow_y brow_tilt smile mouth_w mouth_x blush tilt asym".split()
POSES = {n: dict(zip(POSE_KEYS, v)) for n, v in {
    "neutral": (1.00, 1.00, 0, 0, 0.5, 5, 21, 0, 0.45, 0, 0),
    "happy": (0.80, -0.66, 0, -5, -1, 11, 26, 0, 1.0, 0.05, 0),
    "angry": (0.72, 0.92, 9, 8, 7, -6, 19, 0, 0.25, 0, 0),
    "sad": (0.70, 0.96, -7, 2, -6, -8, 16, 0, 0.35, -0.06, 0),
    "doubt": (0.80, 0.85, 0, -1, 1, -2, 14, 8, 0.35, 0.09, 1),
    "sleepy": (0.02, 0.80, -2, 4, -2, 2, 12, 0, 0.6, 0.10, 0)}.items()}
EMOTIONS = [n for n in POSES if n != "neutral"]
CONTROLS = EMOTIONS + ["blink", "mouth", "gaze_x", "gaze_y"]
SMILES = ["happy"]   # 目を閉じて口を開ける表情
EXTRA = {}           # 追加のスライダーと、1 のときに decals() へ渡す値（face_design.py で使う）
PAIRS = []           # 2 つのスライダーを同時に上げたときの形も、decals() の計算に合わせる組（同上）

RAMPS = {
    "skin": [(0, 92, 70, 128), (70, 176, 132, 168), (130, 240, 196, 178), (190, 255, 232, 205), (255, 255, 255, 250)],
    "pod": [(0, 96, 30, 46), (110, 226, 92, 52), (190, 255, 154, 78), (255, 255, 236, 196)],
    "stem": [(0, 50, 44, 82), (150, 138, 130, 176), (255, 240, 240, 255)],
    "glow": [(0, 45, 100, 127), (150, 90, 200, 255), (255, 255, 255, 255)],
    "eye": [(0, 22, 16, 44), (110, 34, 28, 78), (190, 58, 86, 168), (255, 112, 190, 236)],
    "mouth": [(0, 52, 34, 62), (128, 84, 20, 48), (255, 150, 44, 66)],
    "tongue": [(0, 236, 104, 112), (255, 255, 156, 150)],
    "line": [(0, 52, 34, 62), (255, 52, 34, 62)],
    "shine": [(0, 255, 255, 255), (255, 255, 255, 255)],
    "bg": [(0, 38, 46, 92), (130, 78, 84, 150), (200, 142, 118, 176), (255, 192, 146, 178)],
}


def clamp(v, lo=0.0, hi=1.0):
    return max(lo, min(hi, v))


def conv(p):   # 顔の座標（右・下・手前が正）から Blender へ
    return (p[0] * UNIT, -p[2] * UNIT, -p[1] * UNIT)


def linear(c):
    c /= 255
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


# ---------- 形（face3d.cpp と同じ式） ----------
def on_face(x, y, lift):
    k = 1 - (abs(x) / A) ** 3 - (abs(y) / B) ** 3
    return (x, y, (C * math.sqrt(k) if k > 0 else 0) + lift)


def head():
    verts = [(0, 0, C)]
    for i in range(RINGS):
        psi = math.pi * 0.72 * (i + 1) / RINGS
        k, z = math.sin(psi) ** (2 / 3), math.cos(psi)
        for j in range(SEGS):
            a = 2 * math.pi * j / SEGS
            cx, cy = math.cos(a), math.sin(a)
            q = k / (abs(cx) ** 3 + abs(cy) ** 3) ** (1 / 3)
            verts.append((cx * q * A, cy * q * B, z * C))
    faces = [(0, 1 + (j + 1) % SEGS, 1 + j) for j in range(SEGS)]
    for i in range(RINGS - 1):
        for j in range(SEGS):
            a, b = 1 + i * SEGS + j, 1 + i * SEGS + (j + 1) % SEGS
            faces.append((a, b, b + SEGS, a + SEGS))
    return verts, faces


def shape(cx, cy, hw, top, bottom, thick, lift, dome=0.0, cols=COLS):
    """上下の曲線で囲んだ形。縦に 3 点ずつ並べる。"""
    out = []
    for i in range(cols + 1):
        t, r = -math.cos(math.pi * i / cols), max(0.0, math.sin(math.pi * i / cols))
        y0 = top[0] * r + top[1] * t + top[2]
        y1 = bottom[0] * r + bottom[1] * t + bottom[2]
        want = thick * (0.25 + 0.75 * math.sqrt(r))
        if y1 - y0 < want:
            m = (y0 + y1) / 2
            y0, y1 = m - want / 2, m + want / 2
        for j in range(3):
            out.append(on_face(cx + hw * t, cy + y0 + (y1 - y0) * j / 2, lift + (dome * r if j == 1 else 0)))
    return out


def grid_faces(cols):
    return [(i * 3 + j, i * 3 + j + 1, i * 3 + j + 4, i * 3 + j + 3) for i in range(cols) for j in range(2)]


def decals(p, blink=0.0, mouth=0.0, gx=0.0, gy=0.0):
    """顔に貼る部品の頂点。値が変わっても、頂点の数と並びは同じ（シェイプキーにするため）。"""
    out = {}
    for side, tag in ((-1, "L"), (1, "R")):   # 画面の左が L
        k = 1 - p["asym"] * 0.32 if side > 0 else 1 + p["asym"] * 0.1
        is_open, ry, slant = 1 - blink, 27 * k, -p["slant"] * side
        top = -ry * p["top"] * is_open + 9 * (1 - is_open)
        bottom = ry * p["bottom"] * is_open + 12 * (1 - is_open)
        ex, ey, height = side * 47 + gx * 11, -2 + gy * 8, bottom - top
        out["Eye." + tag] = shape(ex, ey, 21, (top, slant, 0), (bottom, slant * 0.2, 0), 5.5, 3, 5)

        amount = clamp((9 - height) / 5)
        arch, tilt = (top + bottom) / 2, slant * 0.6
        up = clamp(-arch / 8, -1, 1)
        for n, (at, half_len, sl, base0) in enumerate(((0.60, 2.6, 1.75, 7.0), (0.82, 4.2, 0.95, 5.4), (0.97, 6.2, 0.35, 4.6))):
            half, base, s0 = half_len * amount, base0 * (0.4 + 0.6 * amount), -sl * up
            x = ex + side * (21 * at + half)
            y = ey + arch * math.sqrt(1 - at * at) + tilt * side * at + s0 * half
            s, taper, bend = side * s0 * half, side * base * 0.25, 1.6 * up * amount
            # 目が開いている間は長さ 0（見えない）
            out[f"Lash{n + 1}.{tag}"] = shape(x, y, half, (bend, s + taper, -base / 4), (bend, s - taper, base / 4),
                                              3.2, 3.2, cols=6)

        g = clamp((height - 9) / 26)
        px, py, hy = -gx * 2.5, -gy * 2, ey + (top + bottom) / 2
        out["ShineBig." + tag] = shape(ex - 7 + px, hy - 9 * g + py, 6.5 * g, (-7.5 * g, 0, 0), (7.5 * g, 0, 0), 0, 9.5, cols=6)
        out["ShineSmall." + tag] = shape(ex + 8 + px, hy + 9 * g + py, 3 * g, (-3 * g, 0, 0), (3 * g, 0, 0), 0, 9.5, cols=6)

        brow = p["brow_y"] - (p["asym"] * 8 if side < 0 else 0)
        bt = -p["brow_tilt"] * side
        out["Brow." + tag] = shape(side * 47 + gx * 5.5, -41 + brow + gy * 3.2, 16, (-5, bt, 0), (-1, bt, 0), 4, 2.5, 1)

        blush = []   # 全体がぼけた形: 真ん中が濃く、外へ向かって透明になる
        for i in range(COLS + 1):
            t, r = -math.cos(math.pi * i / COLS), math.sin(math.pi * i / COLS)
            x0, y0 = side * 76 + gx * 5, 28 + gy * 3
            for dy in (-14 * r, 0, 14 * r):
                blush.append(on_face(x0 + (0.5 if dy == 0 and 0 < i < COLS else 16.5) * t, y0 + dy, 2))
        out["Blush." + tag] = blush

    w = p["mouth_w"] * (1 - 0.22 * mouth)
    opening = 20 * mouth + (max(0, p["smile"] - 8) * 3.2 * (1 - 0.6 * mouth))
    cx, my = p["mouth_x"] + gx * 5, 37 + gy * 4 - p["smile"] / 2
    low = p["smile"] + opening
    out["Mouth"] = shape(cx, my, w, (p["smile"] * (1 - 0.6 * mouth), 0, 0), (low, 0, 0), 3.6, 3)
    h = max(0, opening - 4) / 2
    k = clamp(h / 4)
    out["Tongue"] = shape(cx, my + low * 0.75 - 2, w * 0.6 * k, (-h, 0, 0), (low * 0.22 * k, 0, 0), 0, 5, 2)
    return out


# ---------- 材質 ----------
class Nodes:
    def __init__(self, tree):
        self.t = tree
        tree.nodes.clear()

    def add(self, kind, **props):
        n = self.t.nodes.new(kind)
        for k, v in props.items():
            setattr(n, k, v)
        return n

    def link(self, a, b):
        self.t.links.new(a, b)

    def math(self, op, a, b=None, clamp_=False):
        n = self.add("ShaderNodeMath", operation=op, use_clamp=clamp_)
        for i, v in enumerate((a, b)):
            if isinstance(v, (int, float)):
                n.inputs[i].default_value = v
            elif v is not None:
                self.link(v, n.inputs[i])
        return n.outputs[0]

    def ramp(self, name, value):
        """sRGB で補間する色の表。Blender は線形で補間するので、細かく区切って合わせる。"""
        n, stops = self.add("ShaderNodeValToRGB"), RAMPS[name]
        ats = sorted({round(i * 255 / 24) for i in range(25)} | {s[0] for s in stops})
        el = n.color_ramp.elements
        while len(el) < len(ats):
            el.new(0.5)
        for e, at in zip(el, ats):
            lo, hi = next((a, b) for a, b in zip(stops, stops[1:]) if at <= b[0])
            f = (at - lo[0]) / (hi[0] - lo[0])
            e.position = at / 255
            e.color = [linear(lo[c] + (hi[c] - lo[c]) * f) for c in (1, 2, 3)] + [1]
        self.link(value, n.inputs[0])
        return n.outputs[0]


def new_material(name):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    return m, Nodes(m.node_tree)


def finish(n, color):
    e, o = n.add("ShaderNodeEmission"), n.add("ShaderNodeOutputMaterial")
    n.link(color, e.inputs["Color"])
    n.link(e.outputs[0], o.inputs["Surface"])
    return e, o


def lit_material(name):
    """face3d.cpp の shade() と同じ光。光は画面に固定なので、頭を回すと当たり方が変わる。"""
    m, n = new_material(name)
    light = Vector((-0.45, -0.72, 0.62)).normalized()
    half = Vector((light.x, light.y, light.z + 1)).normalized()
    geo = n.add("ShaderNodeNewGeometry")

    def dot(v):
        d = n.add("ShaderNodeVectorMath", operation="DOT_PRODUCT")
        n.link(geo.outputs["Normal"], d.inputs[0])
        d.inputs[1].default_value = (v.x, -v.z, -v.y)
        return d.outputs["Value"]
    d, s = dot(light), dot(half)
    wrap = n.math("ADD", n.math("MULTIPLY", d, 0.62), 0.38, True)
    spec = n.math("POWER", n.math("MAXIMUM", s, 0), 16)
    back = n.math("MULTIPLY", d, -1, True)
    v = n.math("ADD", n.math("MULTIPLY", wrap, 168), n.math("MULTIPLY", spec, 50))
    v = n.math("ADD", n.math("ADD", v, n.math("MULTIPLY", back, 22)), 34)
    finish(n, n.ramp(name, n.math("DIVIDE", v, 255)))
    return m


def decal_material(name, u0=0, u1=0):
    """形の上から下へ、色の表の u0→u1 を使う。amount が 0 のときは、目なら u0、口なら 0 の 1 色になる。"""
    m, n = new_material(name)
    attr = n.add("ShaderNodeAttribute", attribute_name="v")
    amount = n.add("ShaderNodeValue", name="amount", label="amount")
    amount.outputs[0].default_value = 1
    if name == "mouth":
        u = n.math("MULTIPLY", n.math("ADD", n.math("MULTIPLY", attr.outputs["Fac"], u1 - u0), u0), amount.outputs[0])
    else:
        u = n.math("ADD", n.math("MULTIPLY", n.math("MULTIPLY", attr.outputs["Fac"], u1 - u0), amount.outputs[0]), u0)
    finish(n, n.ramp(name, n.math("DIVIDE", u, 255)))
    return m


def blush_material():
    m, n = new_material("blush")
    m.surface_render_method = "BLENDED"
    attr = n.add("ShaderNodeAttribute", attribute_name="v")
    amount = n.add("ShaderNodeValue", name="amount", label="amount")
    amount.outputs[0].default_value = POSES["neutral"]["blush"]
    e, o = n.add("ShaderNodeEmission"), n.add("ShaderNodeOutputMaterial")
    e.inputs["Color"].default_value = (linear(255), linear(110), linear(120), 1)
    mix, clear = n.add("ShaderNodeMixShader"), n.add("ShaderNodeBsdfTransparent")
    n.link(n.math("MULTIPLY", n.math("MULTIPLY", attr.outputs["Fac"], 190 / 255), amount.outputs[0]), mix.inputs[0])
    n.link(clear.outputs[0], mix.inputs[1])
    n.link(e.outputs[0], mix.inputs[2])
    n.link(mix.outputs[0], o.inputs["Surface"])
    return m


# ---------- 組み立て ----------
def add_object(name, verts, faces, material, parent, v_attr=None):
    me = bpy.data.meshes.new(name)
    me.from_pydata([conv(p) for p in verts], [], faces)
    me.polygons.foreach_set("use_smooth", [True] * len(me.polygons))
    if v_attr:
        me.attributes.new("v", "FLOAT", "POINT").data.foreach_set("value", v_attr)
    me.materials.append(material)
    me.update()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.parent = parent
    return ob


def drive(owner, path, control, expression, names, index=-1):
    """式は Python の実行許可が要らない簡単なものだけにする。"""
    d = owner.driver_add(path, index).driver if index >= 0 else owner.driver_add(path).driver
    d.type = "SCRIPTED"
    for n in names:
        var = d.variables.new()
        var.name = n
        var.targets[0].id = control
        var.targets[0].data_path = f'["{n}"]'
    d.expression = expression


def weighted(key):   # 表情ごとの差を足し合わせる式
    base = POSES["neutral"][key]
    return f"{base}" + "".join(f"+{n}*({POSES[n][key] - base:.4g})" for n in EMOTIONS if POSES[n][key] != base)


def build():
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob)
    scene = bpy.context.scene

    control = bpy.data.objects.new("FaceControl", None)   # 表情のスライダーと、頭の向き（回転）
    tilt = bpy.data.objects.new("FaceTilt", None)         # 表情による頭の傾き
    for ob, size in ((control, 1.5), (tilt, 0.2)):
        ob.empty_display_size = size
        scene.collection.objects.link(ob)
    control.empty_display_type = "CIRCLE"
    tilt.parent = control
    for n in CONTROLS:
        control[n] = 0.0
        low = -1.0 if n.startswith("gaze") else 0.0
        control.id_properties_ui(n).update(min=low, max=1.0, soft_min=low, soft_max=1.0)
    drive(tilt, "rotation_euler", control, weighted("tilt"), EMOTIONS, 1)

    lit = {n: lit_material(n) for n in ("skin", "pod", "stem", "glow")}
    mats = {"Eye": decal_material("eye", 10, 225), "Mouth": decal_material("mouth", 128, 255),
            "Tongue": decal_material("tongue", 0, 255), "Blush": blush_material()}
    line, shine = decal_material("line"), decal_material("shine")
    drive(mats["Eye"].node_tree.nodes["amount"].outputs[0], "default_value", control, f"max(0, 1 - {' - '.join(SMILES)} - blink)", SMILES + ["blink"])
    drive(mats["Mouth"].node_tree.nodes["amount"].outputs[0], "default_value", control, f"min(1, {' + '.join(SMILES)} + mouth * 2.5)", SMILES + ["mouth"])
    drive(mats["Blush"].node_tree.nodes["amount"].outputs[0], "default_value", control, weighted("blush"), EMOTIONS)

    add_object("Head", *head(), lit["skin"], tilt)

    def ball(name, at, size, material, rings=8, segs=14):
        verts = [(at[0] + math.sin(math.pi * i / rings) * math.cos(2 * math.pi * j / segs) * size[0],
                  at[1] - math.cos(math.pi * i / rings) * size[1],
                  at[2] - math.sin(math.pi * i / rings) * math.sin(2 * math.pi * j / segs) * size[2])
                 for i in range(1, rings) for j in range(segs)]
        top, bot = len(verts), len(verts) + 1
        verts += [(at[0], at[1] - size[1], at[2]), (at[0], at[1] + size[1], at[2])]
        faces = [(i * segs + j, (i + 1) * segs + j, (i + 1) * segs + (j + 1) % segs, i * segs + (j + 1) % segs)
                 for i in range(rings - 2) for j in range(segs)]
        last = (rings - 2) * segs
        faces += [(top, j, (j + 1) % segs) for j in range(segs)]
        faces += [(bot, last + (j + 1) % segs, last + j) for j in range(segs)]
        add_object(name, verts, faces, material, tilt)
    ball("Ear.L", (-(A + 1), 2, -8), (13, 27, 27), lit["pod"])
    ball("Ear.R", (A + 1, 2, -8), (13, 27, 27), lit["pod"])
    for i in range(3):
        ball(f"AntennaStem{i + 1}", (0, -B - 1 - i / 2 * 13, 0), (3.6, 8, 3.6), lit["stem"])
    ball("AntennaBall", (0, -B - 24, 0), (10.5, 10.5, 10.5), lit["glow"])

    base = decals(POSES["neutral"])
    keys = {n: decals(POSES[n]) for n in EMOTIONS}
    keys["blink"] = decals(POSES["neutral"], blink=1)
    keys["mouth"] = decals(POSES["neutral"], mouth=1)
    keys["gaze_x"] = decals(POSES["neutral"], gx=1)
    keys["gaze_y"] = decals(POSES["neutral"], gy=1)
    keys.update({n: decals(POSES["neutral"], **args) for n, args in EXTRA.items()})
    pairs = {(a, b): decals(POSES[a], **{b: 1}) for a, b in PAIRS}
    for name, verts in base.items():
        part = name.split(".")[0]
        mat = mats.get(part) or (shine if part.startswith("Shine") else line)
        cols = len(verts) // 3 - 1
        if part == "Blush":
            v = [1.0 if j == 1 and 0 < i < cols else 0.0 for i in range(cols + 1) for j in range(3)]
        else:
            v = [j / 2 for _ in range(cols + 1) for j in range(3)]
        ob = add_object(name, verts, grid_faces(cols), mat, tilt, v)
        ob.shape_key_add(name="Basis")
        for key, shapes in keys.items():
            if max(abs(a - b) for p, q in zip(verts, shapes[name]) for a, b in zip(p, q)) < 1e-4:
                continue   # 動かない部品には作らない
            kb = ob.shape_key_add(name=key, from_mix=False)
            kb.slider_min = -1 if key.startswith("gaze") else 0
            for i, p in enumerate(shapes[name]):
                kb.data[i].co = conv(p)
            drive(kb, "value", control, key, [key])
        for a, b in PAIRS:   # 2 つの差を足しただけの形との違いを、もう 1 つのシェイプキーで補う
            both = pairs[a, b][name]
            fix = [[w - u - v + 2 * p for p, u, v, w in zip(*c)] for c in zip(verts, keys[a][name], keys[b][name], both)]
            if max(abs(p - q) for c, d in zip(verts, fix) for p, q in zip(c, d)) < 1e-4:
                continue
            kb = ob.shape_key_add(name=f"{a}+{b}", from_mix=False)
            for i, p in enumerate(fix):
                kb.data[i].co = conv(p)
            drive(kb, "value", control, f"{a} * {b}", [a, b])

    # 実機と同じ見え方のカメラと背景
    cam = bpy.data.objects.new("DeviceCamera", bpy.data.cameras.new("DeviceCamera"))
    scene.collection.objects.link(cam)
    cam.location, cam.rotation_euler = (0, -EYE_DIST * UNIT, 0), (math.pi / 2, 0, 0)
    cam.data.sensor_width, cam.data.lens = 36, 36 * EYE_DIST / 320
    cam.data.shift_y = (CY - 120) / 320
    scene.camera = cam
    world = bpy.data.worlds.new("DeviceBackground")
    world.use_nodes = True
    n = Nodes(world.node_tree)
    tc, sep = n.add("ShaderNodeTexCoord"), n.add("ShaderNodeSeparateXYZ")
    n.link(tc.outputs["Window"], sep.inputs[0])
    bg, out = n.add("ShaderNodeBackground"), n.add("ShaderNodeOutputWorld")
    n.link(n.ramp("bg", n.math("SUBTRACT", 1, sep.outputs["Y"])), bg.inputs["Color"])
    n.link(bg.outputs[0], out.inputs["Surface"])
    scene.world = world
    r = scene.render
    r.engine = "BLENDER_EEVEE"
    r.resolution_x, r.resolution_y, r.resolution_percentage = 320, 240, 300
    r.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "Standard"   # 色を変えずに出す
    bpy.context.view_layer.objects.active = control
    control.select_set(True)
    return control


def show_camera_view():
    """開いたときに、実機と同じカメラ・色で見えるようにする。"""
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                area.spaces[0].shading.type = "RENDERED"
                area.spaces[0].region_3d.view_perspective = "CAMERA"


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    target = os.path.abspath(args[0])
    if os.path.exists(target):
        raise SystemExit(f"{target} はすでにある。編集した内容を消さないように、上書きしない")
    control = build()
    show_camera_view()
    bpy.ops.wm.save_as_mainfile(filepath=target)
    if len(args) > 1:   # 保存したあとに書き出すので、スライダーは .blend に残らない
        for name in ["neutral"] + CONTROLS + ["turn"]:
            for n in CONTROLS:
                control[n] = 1.0 if n == name else 0.0
            control.rotation_euler = (0, 0, 0.5 if name == "turn" else 0)
            control.update_tag()
            bpy.context.view_layer.update()
            bpy.context.scene.render.filepath = os.path.join(os.path.abspath(args[1]), name + ".png")
            bpy.ops.render.render(write_still=True)


if __name__ == "__main__":
    main()
