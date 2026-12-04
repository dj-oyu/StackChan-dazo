# 部品どうしの重なりと、ピンの差し込み式の溝の動きを確かめる（CadQuery）。
#   uv run --no-project --python 3.12 --with cadquery python hardware/charlcd/tools/check.py
# 重なってよいのは backpack × dupont（ピンソケットが 4 ピンに挿さっている分）だけ。
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import charlcd_case as c  # noqa: E402

P = c.P
lcd_body, glass = c.lcd()
body, core = c.head_proxy()
parts = {
    "saddle": c.saddle(), "case_front": c.case_front(), "case_back": c.case_back(),
    "lcd": c.to_head(lcd_body), "backpack": c.to_head(c.backpack()), "dupont": c.to_head(c.dupont()),
    "head": body, "cores3": core, "pins": c.technic_pins(),
}
names = list(parts)
for i, a in enumerate(names):
    for b in names[i + 1:]:
        v = parts[a].intersect(parts[b]).val().Volume()
        if v > 0.01:
            print(f"OVERLAP {a} x {b}: {v:.2f} mm3")
print("window covers glass:", parts["case_front"].intersect(c.to_head(glass)).val().Volume() < 0.01)
for k in ("saddle", "case_front", "case_back"):
    print(k, "valid:", parts[k].val().isValid(), "solids:", len(parts[k].solids().vals()))
print("pin valid:", c.pin().val().isValid())


# ピンを回した角度ごとに、台との重なりを見る（dx はピンを外へ引いた量）
def pins_at(deg, dx=0.0):
    out = None
    for side in (-1, 1):
        for i in P["pins_used"]:
            q = c.place_pin(c.spin(c.pin(), deg).translate((dx, 0, 0)), side, P["pin_y"][i])
            out = q if out is None else out.union(q)
    return round(parts["saddle"].intersect(out).val().Volume(), 3)


a, t = P["bay_in"], P["bay_turn"]
print(f"pin x saddle: 差し込む向き {a:.0f}° = {pins_at(a)}（0 なら通る）、止めた向き {a + t:.0f}° = {pins_at(a + t)}（0 なら当たらない）")
print(f"  止めた向きで 2 mm 引く = {pins_at(a + t, -2.0)}（0 より大なら抜けない）")
print(f"  途中 {a + t - 15:.0f}° = {pins_at(a + t - 15)}（少し当たればカチッ）、{a + t + 25:.0f}° = {pins_at(a + t + 25)}（0 より大なら行き過ぎない）")
