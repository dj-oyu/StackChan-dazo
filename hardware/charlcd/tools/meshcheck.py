# 公式の StackChan-MainBody.stl を頭の座標に置き、台・ケース・ピンがめり込まないか、穴の軸が合うかを見る。
# 頭の座標に置いた MainBody を <asm>/head.stl に書く（render.py が使う）。
#   uv run --no-project --python 3.12 --with trimesh --with manifold3d --with rtree \
#     python hardware/charlcd/tools/meshcheck.py <StackChan-MainBody.stl のあるフォルダー> [asm。既定は work/asm]
# MainBody.stl: https://github.com/m5stack/M5_Hardware/tree/master/Products/K151_StackChan/Structures
import os
import pathlib
import sys

import numpy as np
import trimesh

HERE = pathlib.Path(__file__).resolve().parents[1]
dl = sys.argv[1]
asm = sys.argv[2] if len(sys.argv) > 2 else str(HERE / "work" / "asm")
mb = trimesh.load(os.path.join(dl, "StackChan-MainBody.stl"))
mb.apply_translation(-mb.bounds[0])
# MainBody: X 0..54（幅）、Y 0（前 = CoreS3 の側）..46.7（後ろ。44.7 が胴の後ろの面、その先 2 mm は上の板の張り出し）、Z 0..54（54 が上）
# 頭の座標: x = 27 - X、y = 44.7 - Y、z = Z - 54（Z 軸まわりの 180° と平行移動なので、鏡にはならない）
T = np.array([[-1, 0, 0, 27], [0, -1, 0, 44.7], [0, 0, 1, -54], [0, 0, 0, 1]], float)
mb.apply_transform(T)
mb.export(os.path.join(asm, "head.stl"))
print("MainBody in head coords:", mb.bounds.round(2).tolist())
for k in ("saddle", "case_front", "case_back", "pins"):
    part = trimesh.load(os.path.join(asm, f"{k}.stl"))
    inter = trimesh.boolean.intersection([mb, part], engine="manifold")
    print(f"{k} ∩ MainBody: {inter.volume:.2f} mm3")
saddle = trimesh.load(os.path.join(asm, "saddle.stl"))
# 横の穴の軸に沿って光線を通す。台にも胴にも当たらなければ、軸がそろっている
both = trimesh.util.concatenate([mb, saddle])
for y in (16.9, 24.9, 32.9):
    for x0, d in ((-40, 1), (40, -1)):
        loc, _, _ = both.ray.intersects_location([[x0, y, -10]], [[d, 0, 0]])
        print(f"hole y={y} from {'left' if d > 0 else 'right'}: hits {len(loc)}")
# 頭の上の面と台の底のすき間（真上から光線）
top, _, _ = mb.ray.intersects_location([[0, 20, 10]], [[0, 0, -1]])
sad, _, _ = saddle.ray.intersects_location([[0, 20, 10]], [[0, 0, -1]])
print("head top:", round(max(top[:, 2]), 2), " saddle bottom:", round(min(sad[:, 2]), 2))
