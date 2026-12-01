"""ゴールデンの部品が、どれだけ左右対称かを測る（保存はしない）。単位は顔の座標（画面の画素に近い）。
引数: -- <.blend> <blender のフォルダー> <出力のテキスト>
"""
import os, sys, traceback
import bpy
import numpy as np
args = sys.argv[sys.argv.index("--") + 1:]
log = args[2]
try:
    sys.dont_write_bytecode = True
    sys.path.insert(0, args[1])
    bpy.ops.wm.open_mainfile(filepath=args[0])
    import make_parts
    k = 1 / abs(make_parts.mf.conv((1, 0, 0))[0])
    vl, c = bpy.context.view_layer, bpy.data.objects["FaceControl"]
    out = []
    for pose in (None, "wide2", "smirk_r"):
        for p in ("wide2", "smirk_r"):
            c[p] = 1.0 if p == pose else 0.0
        c["hood"], c["cloth"] = 4, 1
        c.rotation_euler = (0, 0, 0)
        c.update_tag(); vl.update()
        dg = bpy.context.evaluated_depsgraph_get()
        pts = {}
        for ob in vl.objects:
            if ob.type != "MESH" or not ob.visible_get():
                continue
            ev = ob.evaluated_get(dg)
            if max(abs(s) for s in ev.matrix_world.to_scale()) < 1e-4:
                continue
            me = ev.to_mesh()
            m = np.linalg.inv(np.array(bpy.data.objects["Head"].evaluated_get(dg).matrix_world)) @ np.array(ev.matrix_world)   # 頭の傾きを除く
            a = np.empty(len(me.vertices) * 3, np.float32)
            me.vertices.foreach_get("co", a)
            pts[ob.name] = (a.reshape(-1, 3) @ m[:3, :3].T + m[:3, 3]) * k
            ev.to_mesh_clear()
        every = np.concatenate(list(pts.values()))
        out.append(f"--- {pose}")
        for n, p in pts.items():
            if pose and (n.startswith(("Hood", "Body", "Bat")) or n == "Head"):
                continue
            q = p * [-1, 1, 1]
            # 左右で別の部品になっているもの（目など）は、ほかの部品の点とも比べる
            pool = p if n.startswith(("Hood", "Body", "Bat")) or n == "Head" else np.concatenate([v for w, v in pts.items() if not w.startswith(("Hood", "Body", "Bat")) and w != "Head"])
            q = q[:: max(1, len(q) // 600)]
            d = np.array([np.sqrt(((pool - a) ** 2).sum(1).min()) for a in q])
            out.append(f"{n:16} 頂点 {len(p):5}  鏡に写したときの一番近い点までの距離: 中央値 {np.median(d):6.2f} 最大 {d.max():6.2f}")
    msg = "\n".join(out)
except BaseException:
    msg = "NG\n" + traceback.format_exc()
open(log + ".tmp", "w", encoding="utf-8").write(msg); os.replace(log + ".tmp", log)
