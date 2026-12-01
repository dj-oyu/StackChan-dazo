"""counts_*.txt から、実機での描画の時間を見積もる（実測ではない）。

係数は、服なしの試作の実測 21.6 ms（そのうち頂点 4.1 ms は別の回の測定）を、設計書の内訳で割り振ったもの。
絵を読む分などは、命令数とメモリの速さからの推定。
"""
import glob
import os

# (低, 中, 高)
VERT, FILL, ROW, PIXEL, FIXED = 2.14, 2.27, 0.395, 0.122, 1600   # µs。5 つを足すと、基準の 21.6 ms になる
REJECT = (0.04, 0.06, 0.122)      # z の比較だけで終わる画素
TEX_PIXEL, TEX_FILL, TEX_ROW = (0.04, 0.07, 0.11), (0.3, 0.5, 0.8), (0.05, 0.08, 0.12)
FACE_PIXEL = (0.02, 0.04, 0.06)
MISS = (1.1, 1.1, 2.0)            # PSRAM は約 1.1、flash は約 2.0（低は 32 KB 全部、中と高は 16 KB を絵に使えるとき）
SPRITE = 7676, (0.03, 0.05, 0.08), 350   # 肩の絵: 画素、1 画素の時間、ミスの回数（11 KB ÷ 32）
FIX = (5.9, 4.7, 3.5)             # 設計書の対策 2（服なしの基準で）。準備と画素に比例させる
WIDE = 0.3                        # 係数そのものの幅


def estimate(r, k):
    name, view, verts, tris, _, fills, tex_fills, rows, tex_rows, drawn, reject, blend, tex, face, miss32, _, _, _, miss16 = r
    raster = fills * FILL + rows * ROW + (drawn + blend) * PIXEL + reject * REJECT[k]
    extra = (tex * TEX_PIXEL[k] + face * FACE_PIXEL[k] + tex_fills * TEX_FILL[k] + tex_rows * TEX_ROW[k]
             + (miss32 if k == 0 else miss16) * MISS[k] + SPRITE[0] * SPRITE[1][k] + SPRITE[2] * MISS[k])
    scale = (1 - WIDE, 1, 1 + WIDE)[k]
    base = verts * VERT + raster + FIXED
    return base / 1000, extra / 1000, (base * scale + extra) / 1000, raster / (2337 * FILL + 13421 * ROW + 43710 * PIXEL) * FIX[k]


assert abs((1912 * VERT + 2337 * FILL + 13421 * ROW + (39843 + 1467 + 2400) * PIXEL + FIXED) / 1000 - 21.6) < 0.1

rows = []
for path in sorted(glob.glob(os.path.join(os.path.dirname(os.path.abspath(__file__)), "counts_*.txt"))):
    for line in open(path, encoding="utf-8"):
        w = line.split()
        rows.append(w[:2] + [int(x) for x in w[2:]])
print("段階 | 頂点(最大) | 三角形(最大) | 塗り | 行 | 元の塗り方の分 | 絵などで増える分 | 合計 中(低〜高) | 対策 2 のあと 中(低〜高)")
for lod in ("full", "A", "B", "C", "D", "E", "F"):
    mine = [r for r in rows if r[0] == lod]
    est = [[estimate(r, k) for k in range(3)] for r in mine]
    worst = max(est, key=lambda e: e[1][2])
    lo, mid, hi = worst
    print(f"{lod:4} | {max(r[2] for r in mine)} | {max(r[3] for r in mine)} | {max(r[5] for r in mine)} | {max(r[7] for r in mine)}"
          f" | {mid[0]:.1f} | {mid[1]:.1f} | {mid[2]:.1f} ({lo[2]:.1f}〜{hi[2]:.1f}) | {mid[2] - mid[3]:.1f} ({lo[2] - lo[3]:.1f}〜{hi[2] - hi[3]:.1f})")


def pick(lod):
    return max((r for r in rows if r[0] == lod), key=lambda r: estimate(r, 1)[2])


print()
for a, b, what in (("B", "E", "顔と電池の小さい三角形"), ("E", "F", "フードと縁の大きい三角形")):
    x, y = pick(a), pick(b)
    dt = estimate(x, 1)[2] - estimate(y, 1)[2]
    print(f"{what}: 三角形 {x[3] - y[3]} 枚で {dt:.2f} ms（1 枚 {dt * 1000 / (x[3] - y[3]):.1f} µs、頂点や行の分も含む）")

r = pick("E")
miss = r[18] * MISS[1]
print("E の内訳（ms、中の値）:", ", ".join(f"{k} {v / 1000:.1f}" for k, v in (
    ("固定", FIXED), ("頂点", r[2] * VERT), ("三角形の準備", r[5] * FILL), ("行の準備", r[7] * ROW), ("塗る画素", (r[9] + r[11]) * PIXEL),
    ("捨てる画素", r[10] * REJECT[1]), ("絵と顔の表の計算", r[12] * TEX_PIXEL[1] + r[13] * FACE_PIXEL[1] + r[6] * TEX_FILL[1] + r[8] * TEX_ROW[1]),
    ("絵のミス", miss), ("肩の絵", SPRITE[0] * SPRITE[1][1] + SPRITE[2] * MISS[1]))))
