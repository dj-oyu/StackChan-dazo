# 組んだ位置（頭の座標）の STL を書く。meshcheck.py と render.py が使う。
#   uv run --no-project --python 3.12 --with cadquery python hardware/charlcd/tools/asm_stl.py [書く先。既定は work/asm]
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE))
import cadquery as cq  # noqa: E402
import charlcd_case as c  # noqa: E402

out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "work" / "asm"
out.mkdir(parents=True, exist_ok=True)
lcd_body, glass = c.lcd()
body, core = c.head_proxy()
for k, v in {"saddle": c.saddle(), "case_front": c.case_front(), "case_back": c.case_back(), "lcd": c.to_head(lcd_body),
             "glass": c.to_head(glass), "backpack": c.to_head(c.backpack()), "dupont": c.to_head(c.dupont()),
             "head_proxy": body, "cores3": core, "pins": c.technic_pins()}.items():
    cq.exporters.export(v, str(out / f"{k}.stl"), tolerance=0.05, angularTolerance=0.2)
print("wrote", out)
