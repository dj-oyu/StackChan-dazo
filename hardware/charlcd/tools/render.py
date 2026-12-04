# README の図を描く（Blender）。先に asm_stl.py と meshcheck.py を実行しておく（頭は meshcheck.py が書く公式の形。なければ簡単な箱）。
#   blender --background --python hardware/charlcd/tools/render.py
# Store 版の Blender は blender-launcher.exe を使う。終わると work/render.log に done と書く。
import math
import pathlib
import traceback

import bpy

HERE = pathlib.Path(__file__).resolve().parents[1]
ASM, IMG = HERE / "work" / "asm", HERE / "img"
log = open(HERE / "work" / "render.log", "w")


def scene(w, h):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE"
    sc.render.resolution_x, sc.render.resolution_y = w, h
    world = bpy.data.worlds.new("w")
    sc.world = world
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0.92, 0.93, 0.95, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = 0.8
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
    sc.collection.objects.link(sun)
    sun.data.energy = 3.0
    sun.rotation_euler = (math.radians(50), math.radians(10), math.radians(30))
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.type = "ORTHO"
    target = bpy.data.objects.new("t", None)
    sc.collection.objects.link(target)
    tc = cam.constraints.new("TRACK_TO")
    tc.target, tc.track_axis, tc.up_axis = target, "TRACK_NEGATIVE_Z", "UP_Y"
    return sc, cam, target


def load(path, color):
    bpy.ops.wm.stl_import(filepath=str(path))
    o = bpy.context.selected_objects[0]
    m = bpy.data.materials.new(path.stem)
    m.use_nodes = True
    bsdf = m.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = color
    bsdf.inputs["Roughness"].default_value = 0.6
    o.data.materials.append(m)
    return o


try:
    sc, cam, target = scene(1200, 900)
    target.location = (12, 25, 5)
    head = "head" if (ASM / "head.stl").exists() else "head_proxy"
    cols = {"saddle": (0.95, 0.55, 0.1, 1), "case_front": (0.93, 0.93, 0.93, 1), "case_back": (0.8, 0.8, 0.8, 1),
            "lcd": (0.1, 0.4, 0.15, 1), "glass": (0.15, 0.4, 0.95, 1), "backpack": (0.1, 0.2, 0.7, 1),
            "dupont": (0.05, 0.05, 0.05, 1), head: (0.97, 0.96, 0.92, 1), "cores3": (0.25, 0.25, 0.25, 1), "pins": (0.15, 0.15, 0.15, 1)}
    objs = {k: load(ASM / f"{k}.stl", c) for k, c in cols.items()}
    views = {   # 名前: (カメラの位置, 写す幅, 隠すもの)
        "front_3q": ((150, 220, 120), 170, ()),
        "back_3q": ((-140, -200, 110), 170, ()),
        "front": ((12, 400, 5), 150, ()),
        "side": ((400, 25, 5), 130, ()),
        "lcd_back": ((60, -250, 140), 120, ("case_front", "case_back")),
    }
    for name, (loc, scale, hide) in views.items():
        for k, o in objs.items():
            o.hide_render = k in hide
        cam.location, cam.data.ortho_scale = loc, scale
        sc.render.filepath = str(IMG / f"view_{name}.png")
        bpy.ops.render.render(write_still=True)
        log.write(f"wrote {name}\n")
    # ピンだけ
    sc, cam, target = scene(900, 500)
    load(HERE / "out" / "pin.stl", (0.95, 0.55, 0.1, 1))
    target.location = (6, 0, 2.2)
    cam.location, cam.data.ortho_scale = (-30, -35, 25), 22
    sc.render.filepath = str(IMG / "view_pin.png")
    bpy.ops.render.render(write_still=True)
    log.write("wrote pin\n")
except Exception:
    log.write(traceback.format_exc())
log.write("done\n")
log.close()
