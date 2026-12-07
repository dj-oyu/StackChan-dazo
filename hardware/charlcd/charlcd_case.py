# LCD1602 + I2C の基板（PCF8574, FC-113 型）の形と、StackChan の頭に載せる外装ケース（CadQuery）。
#   uv run --no-project --python 3.12 --with cadquery python hardware/charlcd/charlcd_case.py
# out/ に STEP（CAD 用。部品ごとと、組んだ形）と STL（3D プリント用。印刷する向き）を書く。寸法は P（単位 mm）。
#
# 部品:
#   saddle      頭にまたがる台。左右の腕を、頭の横の LEGO Technic の穴（左右 3 つずつ）にピンで留める。
#               台を頭に載せてから、ピンを外から差す（腕を抜けて頭の穴へ）。腕の穴の差し込み式の溝で、
#               ピンを 90° 回して止める（頭の穴は丸いだけなので、止めるのは腕の側）
#   pin         3D プリントのピン。つば（マイナスドライバーの溝）・軸・出っぱり 2 つ。寝かせて印刷する（平らな面が下）
#               上に六角のポッチ（2 × 6）。台は頭の上の面から saddle_gap だけ浮かせる（上のタッチの面を押さない）
#   case_front  前のケース。表示の窓・液晶を留める 4 本の柱（M2.5）・底にポッチを受ける穴。
#               4 ピンに挿したメスのピンソケット（足にケーブルをはんだ付け）を収める張り出し（conn_bay）があり、その底からケーブルを下へ出す
#   case_back   後ろのふた（M2.5 × 4）。コントラストの半固定抵抗を回す丸い穴
#
# 座標（組んだ形 = 頭の座標）: 原点は StackChan の頭の上の面の、左右の真ん中・頭の胴の後ろの面。
#   X = 左右（+X が StackChan の右 = 正面から見て左）、Y = 前後（+Y が前 = 画面の向き）、Z = 上
# 液晶の座標: 原点は液晶の基板の中心・表の面。+X が正面から見て右、+Y が上（16 ピンの辺）、+Z が表示面の向き
#
# 出典: 液晶は Vishay LCD-016M002B の外形図（https://www.vishay.com/docs/37217/016m002b.pdf）。
#   I2C の基板は公開の図面がなく、販売店の外形（41.5 × 19）と写真からの見積もり。StackChan は公式の寸法図
#   （https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/Model_Size.pdf）と、それを測った値（~）
import math
import pathlib

import cadquery as cq

P = dict(
    # --- StackChan の頭 ---
    head_w=54.0,                      # 左右の幅
    head_body_d=44.7,                 # 胴の奥行き（後ろの面から前の面まで。その前に CoreS3）。上の板は後ろへ 2 mm 張り出す
    pin_y=(16.9, 24.9, 32.9),         # 横の穴の中心（胴の後ろの面から）。Ø4.85、座ぐり Ø6.1 × 約 0.8、胴の中まで貫通
    pin_z=-10.0,                      # 上の面から
    led_slot=(10.0, 40.0, -0.5, -4.5),   # 横の光る帯（Y の始め・終わり、Z の上・下。横の面は上から 5.3 までが光る帯の溝）
    side_keepout_y=36.5,              # 腕の前の端（胴の後ろの面から）
    grove_top_y=(39.0, 44.0),         # 上面の Grove の受け口（~。2 つ。X は -16〜-6 と 6〜16）
    # --- 液晶（LCD1602） ---
    pcb_w=80.0, pcb_h=36.0, pcb_t=1.5,       # 厚さは実測
    hole_dx=75.0, hole_dy=31.0, hole_d=2.5,
    bezel_w=71.2, bezel_h=25.2, bezel_l=4.95, bezel_top=5.2, bezel_t=8.6,   # 枠: 左の辺・上の辺から、高さ（LED の明かり）
    va_w=66.0, va_h=16.0, va_l=7.55, va_top=9.8,                            # 見える範囲
    pin1_x=8.0, pin_row_y=2.5, n_pins=16,                                   # 16 ピン: 1 番の左の辺から、上の辺から
    back_parts=2.4,                                                         # 裏の部品の高さ（最大）
    # --- I2C の基板（PCF8574）。16 ピンの 1 番の側に 4 ピン（GND・VCC・SDA・SCL）があり、横（-X）へ出る ---
    bp_w=41.5, bp_h=19.0, bp_t=1.6, bp_l=6.0, bp_top=0.5,                   # 液晶の左の辺・上の辺からの位置（見積もり）
    bp_spacer=2.5, bp_pot=5.4, bp_parts=2.5,                                # 液晶の裏からの浮き・半固定抵抗と部品の高さ
    pot_a=14.5, pot_b=8.0,                                                  # 半固定抵抗のねじの中心（実測）: 4 ピンの側の辺から・16 ピンの側の辺から
                                                                            # （実測: 液晶の基板の表から半固定抵抗の先まで 11.0 = 1.5 + 2.5 + 1.6 + 5.4）
    pin4_tip=0.3, pin4_z=5.4,                                               # 4 ピンの先が液晶の左の辺から出る長さ（実測: 全長 80.3）・液晶の裏からの高さ
    plug_out=4.6,                                                           # 挿したメスのピンソケットの、足の先が液晶の左の辺から出る長さ（実測: 全長 84.6）
    dupont_len=10.3, dupont_w=10.4, dupont_t=2.6,                           # ピンソケット（4 ピン）。長さ = 6 mm 挿さる + plug_out − pin4_tip
    # --- ケース ---
    wall=2.0, front=1.6, back=2.0, clear=0.4,
    post_d=4.6, screw_d=2.1, screw_depth=6.0,     # M2.5 のタッピンねじ（M2.5 × 6）
    bezel_room=9.0,                   # 液晶の表の面から前の板の裏まで（枠の高さ 7.5〜8.9 に合う）
    win_margin=0.5,                   # 窓は見える範囲より片側これだけ大きく
    back_room=12.0,                   # 液晶の表の面から後ろのふたの内側まで
    conn_bay=12.0,                    # コネクターを収める張り出しの長さ（液晶の左の辺から。0 にすると張り出しなし）
                                      # ソケットの先 4.6 + はんだと熱収縮チューブ 5 + 線を下へ曲げる分 2.4
    cable_hole=(6.0, 6.0),            # 張り出しの底の、ケーブルを出す穴（ふたの柱をよけた所）
    pot_hole=6.0,                     # 半固定抵抗を回す穴の径
    pot_hole_dx=0.5,                  # 穴をねじの中心から 4 ピンと反対の側へずらす量（試し刷りで、外から見て左へ寄せた）
    lid_boss=5.2,
    edge_chamfer=1.0,                 # 台とケースの外の角の面取り（触って痛くないように）。前のケースとふたの合わせ目は落とさない
    saddle_gap=1.0, saddle_t=3.0, arm_t=7.6, arm_y0=7.0, arm_bottom=-15.0,
    technic_d=4.9,                                     # 腕のピンの穴（試し刷りで合わせる）
    # --- 3D プリントのピン。頭の穴は Ø4.85、外の面から 1.0 の座ぐり、壁の内側まで 7.0（MainBody.stl で実測） ---
    # 腕の穴に差し込み式の溝（入口の溝 2 本 + 奥の回る溝）。ピンの出っぱりを入口で合わせて押し込み、90° 回して止める。
    # 角度は穴の軸のまわりで、+Y（前）が 0°、+Z（上）が 90°。入口は 45° と 225°、止まるのは 135° と 315°。
    # 前後・上下に溝を切らないのは、前の穴では腕の前の端まで 3.6 しかないため。そこで前の穴は使わず、後ろと真ん中の穴を使う
    pins_used=(0, 1),                                  # 使う穴（pin_y の番号）。ケースの前後の中心 22.0 をはさむ
    pin_d=4.75, pin_len=14.0, pin_tip=0.5,             # 軸の径・腕の外の面からの長さ（腕 7.6 + 頭の穴 6.4。頭の中へは出ない）・先の面取り
    pin_cap_d=7.0, pin_cap_t=1.6,                      # つば（腕の外に出る）
    pin_slot=(1.0, 0.8),                               # つばのマイナスドライバーの溝（幅・深さ）。出っぱりと同じ向き
    lug=(2.0, 3.2, 2.0, 1.2),                          # 出っぱり: 幅・軸からの半径・腕の外の面からの位置・厚さ
    bay_in=45.0, bay_turn=90.0,                        # 入口の角度・回す角度
    bay_r=3.45, bay_notch_w=2.4,                       # 溝の半径・入口の溝の幅
    bay_groove=(1.8, 3.6),                             # 奥の溝の、腕の外の面からの範囲
    bay_detent=0.2,                                    # 止まる手前の段（出っぱりと重なる量）。カチッと止まる
    pin_flat=4.4,                                      # 寝かせて印刷するため、上下を平らに削った厚さ
    # 台とケースをつなぐ六角のポッチ（対辺の幅）。台もケースもポッチの軸を寝かせて印刷するので、
    # 丸いと下側が垂れる。角を印刷の上下（頭の前後 = Y）に向けた六角なら、張り出しは垂直から 30° で済む
    stud_af=4.4, stud_h=1.7, stud_hole_af=4.6, pitch=8.0, studs=(6, 2),
    case_y=22.0,                      # ケースの前後の中心（胴の後ろの面から）
)


def box(w, h, t, x=0.0, y=0.0, z=0.0):
    """中心 (x, y)、z から上に t の直方体"""
    return cq.Workplane("XY").box(w, h, t, centered=(True, True, False)).translate((x, y, z))


def span(x0, x1, y0, y1, z0, z1):
    return box(x1 - x0, y1 - y0, z1 - z0, (x0 + x1) / 2, (y0 + y1) / 2, z0)


def cyl(d, h, x, y, z):
    return cq.Workplane("XY").circle(d / 2).extrude(h).translate((x, y, z))


def chamfer_except(wp, c, skip):
    """skip(中点) が真でない辺をすべて c だけ面取りする"""
    keep = [e for e in wp.edges().vals() if not skip(e.Center())]
    return wp.newObject(keep).chamfer(c)


def hex_prism(af, h, x, y, z):
    """対辺の幅 af の六角柱。角を ±Y に向ける"""
    return cq.Workplane("XY").polygon(6, af / math.cos(math.radians(30))).extrude(h).rotate((0, 0, 0), (0, 0, 1), 90).translate((x, y, z))


# ---------------- 液晶と I2C の基板（液晶の座標） ----------------
def lcd_x(from_left):
    return -P["pcb_w"] / 2 + from_left


def lcd_y(from_top):
    return P["pcb_h"] / 2 - from_top


def lcd():
    p = P
    pcb = box(p["pcb_w"], p["pcb_h"], p["pcb_t"], z=-p["pcb_t"])
    for sx in (-1, 1):
        for sy in (-1, 1):
            pcb = pcb.cut(cyl(p["hole_d"], 5, sx * p["hole_dx"] / 2, sy * p["hole_dy"] / 2, -3))
    for i in range(p["n_pins"]):
        pcb = pcb.cut(cyl(1.0, 5, lcd_x(p["pin1_x"] + 2.54 * i), lcd_y(p["pin_row_y"]), -3))
    bx, by = lcd_x(p["bezel_l"] + p["bezel_w"] / 2), lcd_y(p["bezel_top"] + p["bezel_h"] / 2)
    bezel = box(p["bezel_w"], p["bezel_h"], p["bezel_t"] - 0.3, bx, by)
    vx, vy = lcd_x(p["va_l"] + p["va_w"] / 2), lcd_y(p["va_top"] + p["va_h"] / 2)
    glass = box(p["va_w"], p["va_h"], 0.3, vx, vy, p["bezel_t"] - 0.3)
    blob = box(30, 14, p["back_parts"], bx + 10, by - 2, -p["pcb_t"] - p["back_parts"])
    return pcb.union(bezel).union(blob), glass


def backpack():
    p = P
    zb = -p["pcb_t"] - p["bp_spacer"]                       # I2C の基板の、液晶に向いた面
    x0, x1 = lcd_x(p["bp_l"]), lcd_x(p["bp_l"] + p["bp_w"])
    y1 = lcd_y(p["bp_top"])
    y0 = y1 - p["bp_h"]
    b = span(x0, x1, y0, y1, zb - p["bp_t"], zb)
    hx0 = lcd_x(p["pin1_x"] - 1.27)
    hdr = span(hx0, hx0 + 2.54 * p["n_pins"], lcd_y(p["pin_row_y"]) - 1.25, lcd_y(p["pin_row_y"]) + 1.25, zb, -p["pcb_t"])   # 16 ピンの台
    chip = box(10, 5, p["bp_parts"], (x0 + x1) / 2, y0 + 6, zb - p["bp_t"] - p["bp_parts"])
    pot = box(7, 7, p["bp_pot"], lcd_x(p["pot_a"]), lcd_y(p["pot_b"]), zb - p["bp_t"] - p["bp_pot"])
    yc, zc = (y0 + y1) / 2, -p["pcb_t"] - p["pin4_z"]
    pins = span(lcd_x(-p["pin4_tip"]), x0 + 3, yc - 5.1, yc + 5.1, zc - 1.25, zc + 1.25)
    return b.union(hdr).union(chip).union(pot).union(pins)


def dupont():
    p = P
    yc = lcd_y(p["bp_top"] + p["bp_h"] / 2)
    zc = -p["pcb_t"] - p["pin4_z"]
    x1 = lcd_x(-p["pin4_tip"]) + 6.0   # 6 mm 挿さる
    return span(x1 - p["dupont_len"], x1, yc - p["dupont_w"] / 2, yc + p["dupont_w"] / 2, zc - p["dupont_t"] / 2, zc + p["dupont_t"] / 2)


# ---------------- ケース（液晶の座標で作る） ----------------
def inner():
    """ケースの内側の範囲 (x0, x1, y0, y1, z0, z1)。z1 は前の板の裏、z0 は後ろのふたの内側"""
    p = P
    c = p["clear"]
    x0 = lcd_x(-p["conn_bay"]) - c if p["conn_bay"] > 0 else lcd_x(0) - c
    return x0, lcd_x(p["pcb_w"]) + c, -p["pcb_h"] / 2 - c, p["pcb_h"] / 2 + c, -p["back_room"], p["bezel_room"]


def outer():
    p = P
    x0, x1, y0, y1, z0, z1 = inner()
    w = p["wall"]
    return x0 - w, x1 + w, y0 - w, y1 + w, z0, z1 + p["front"]


def lid_bosses():
    """後ろのふたを留める柱の位置。右は基板の裏の角、左はコネクターの張り出しの角"""
    p = P
    x0, x1, y0, y1, _, _ = inner()
    h = p["lid_boss"] / 2
    xs = [x1 - h] + ([x0 + h] if p["conn_bay"] > 0 else [x0 + h])
    return [(x, y) for x in xs for y in (y0 + h, y1 - h)]


def stud_xy():
    """ポッチの位置（頭の座標の X, Y）"""
    p = P
    nx, ny = p["studs"]
    return [((i - (nx - 1) / 2) * p["pitch"], p["case_y"] + (j - (ny - 1) / 2) * p["pitch"]) for i in range(nx) for j in range(ny)]


def case_front_lcd():
    p = P
    ix0, ix1, iy0, iy1, iz0, iz1 = inner()
    ox0, ox1, oy0, oy1, oz0, oz1 = outer()
    s = chamfer_except(span(ox0, ox1, oy0, oy1, oz0, oz1), p["edge_chamfer"], lambda c: abs(c.z - oz0) < 1e-6)   # 合わせ目は残す
    s = s.cut(span(ix0, ix1, iy0, iy1, oz0 - 1, iz1))
    m = p["win_margin"]
    vx, vy = lcd_x(p["va_l"] + p["va_w"] / 2), lcd_y(p["va_top"] + p["va_h"] / 2)
    s = s.cut(box(p["va_w"] + 2 * m, p["va_h"] + 2 * m, p["front"] + 2, vx, vy, iz1 - 1))   # 表示の窓
    for sx in (-1, 1):   # 液晶を留める柱（前の板の裏から液晶の表の面まで）
        for sy in (-1, 1):
            x, y = sx * p["hole_dx"] / 2, sy * p["hole_dy"] / 2
            s = s.union(cyl(p["post_d"], iz1, x, y, 0)).cut(cyl(p["screw_d"], p["screw_depth"], x, y, 0))
    zt = -p["pcb_t"] - 0.6   # 柱の先（基板の裏の少し後ろ）
    h = p["lid_boss"]
    for x, y in lid_bosses():
        # 張り出しの柱は前の板まで。右の柱は基板の裏まで（2 面が壁についているので、前を下にして印刷しても小さな橋で済む）
        top = iz1 if x < lcd_x(0) - 1 else zt
        s = s.union(box(h, h, top - iz0, x, y, iz0)).cut(cyl(p["screw_d"], p["screw_depth"] + 2, x, y, iz0))
    if p["conn_bay"] > 0:   # ケーブルの出口（張り出しの底 = 液晶の下の辺の側）
        cw, cd = p["cable_hole"]
        cx = (ix0 + h + lcd_x(0)) / 2   # 底の側のふたの柱と液晶の辺のあいだ
        cz = -p["pcb_t"] - p["pin4_z"]
        s = s.cut(span(cx - cw / 2, cx + cw / 2, oy0 - 1, iy0 + 1, cz - cd / 2, cz + cd / 2))
    return s


def case_back_lcd():
    p = P
    ix0, ix1, iy0, iy1, iz0, _ = inner()
    ox0, ox1, oy0, oy1, _, _ = outer()
    lid = chamfer_except(span(ox0, ox1, oy0, oy1, iz0 - p["back"], iz0), p["edge_chamfer"], lambda c: abs(c.z - iz0) < 1e-6)
    lip = span(ix0 + 0.2, ix1 - 0.2, iy0 + 0.2, iy1 - 0.2, iz0, iz0 + 1.5).cut(span(ix0 + 1.6, ix1 - 1.6, iy0 + 1.6, iy1 - 1.6, iz0, iz0 + 2))
    for x, y in lid_bosses():   # 柱の当たるところは縁を切る
        lip = lip.cut(box(p["lid_boss"] + 0.6, p["lid_boss"] + 0.6, 2, x, y, iz0))
    lid = lid.union(lip)
    for x, y in lid_bosses():
        lid = lid.cut(cyl(2.8, 5, x, y, iz0 - 3)).cut(cyl(4.8, 1.2, x, y, iz0 - p["back"] - 0.01))
    # 半固定抵抗のねじの真上に、ドライバーを通す丸い穴
    return lid.cut(cyl(p["pot_hole"], p["back"] + 2, lcd_x(p["pot_a"] + p["pot_hole_dx"]), lcd_y(p["pot_b"]), iz0 - p["back"] - 1))


# ---------------- 液晶の座標 → 頭の座標 ----------------
def base_z():
    return P["saddle_gap"] + P["saddle_t"]


def to_head(shape):
    """表示面を前（+Y）、液晶の上を上（+Z）に向け、ケースの下の面を台の上に置く"""
    p = P
    _, _, oy0, _, oz0, oz1 = outer()
    zc = (oz0 + oz1) / 2
    # X 軸まわり +90°: (x, y, z) → (x, -z, y)。Z 軸まわり 180°: (x, y) → (-x, -y)。合わせて (x, y, z) → (-x, z, y)
    s = shape.rotate((0, 0, 0), (1, 0, 0), 90).rotate((0, 0, 0), (0, 0, 1), 180)
    return s.translate((0, p["case_y"] - zc, base_z() - oy0))


def case_front():
    s = to_head(case_front_lcd())
    for x, y in stud_xy():   # 底にポッチを受ける穴
        s = s.cut(hex_prism(P["stud_hole_af"], P["stud_h"] + 0.4, x, y, base_z() - 0.01))
    return s


def case_back():
    return to_head(case_back_lcd())


# ---------------- 頭にまたがる台（頭の座標） ----------------
def saddle():
    p = P
    hw = p["head_w"] / 2
    y0, y1 = p["arm_y0"], p["side_keepout_y"]
    zt = p["saddle_gap"]
    out = hw + p["arm_t"]
    s = span(-out, out, y0, y1, zt, zt + p["saddle_t"])
    for side in (-1, 1):
        xi, xo = (hw, out) if side > 0 else (-out, -hw)
        s = s.union(span(xi, xo, y0, y1, p["arm_bottom"], zt + p["saddle_t"]))
    # U の字の外の角を面取り。腕の内側と上の板の裏が出会う 2 本（へこんだ角。頭の上の角が来る）は残す
    s = chamfer_except(s.clean(), p["edge_chamfer"], lambda c: abs(abs(c.x) - hw) < 1e-6 and abs(c.z - zt) < 1e-6)
    a0, a1, lz0, lz1 = p["led_slot"]
    for side in (-1, 1):
        xi, xo = (hw, out) if side > 0 else (-out, -hw)
        s = s.cut(span(xi - 1, xo + 1, max(a0, y0 + 4.0), min(a1, y1 - 2.5), lz1, lz0))   # 光る帯の窓
        for i, py in enumerate(p["pin_y"]):
            hole = cq.Workplane("YZ").circle(p["technic_d"] / 2).extrude(p["arm_t"] + 2).translate((xi - 1, py, p["pin_z"]))
            s = s.cut(hole)
            if i in p["pins_used"]:
                cut, rib = bayonet()
                s = s.cut(place_pin(cut, side, py)).union(place_pin(rib, side, py))
    for x, y in stud_xy():
        s = s.union(hex_prism(p["stud_af"], p["stud_h"], x, y, base_z()))
    return s


def head_proxy():
    """位置を見るための StackChan の頭の簡単な形（印刷しない）"""
    p = P
    hw = p["head_w"] / 2
    body = span(-hw, hw, 0, p["head_body_d"], -40, 0).union(span(-hw + 3, hw - 3, -2, 0, -2, 0))   # 上の板の後ろの張り出し
    core = span(-hw, hw, p["head_body_d"], p["head_body_d"] + 16, -40, 0)
    for py in p["pin_y"]:   # 穴 Ø4.85 × 7.0 の先は胴の中の空洞（ここではピンの先の分だけ空ける）
        for x0 in (hw - 7.0, -hw):
            body = body.cut(cq.Workplane("YZ").circle(4.85 / 2).extrude(7.0).translate((x0, py, p["pin_z"])))
        for x0 in (hw - 10.0, -hw + 7.0):
            body = body.cut(cq.Workplane("YZ").circle(4.0).extrude(3.0).translate((x0, py, p["pin_z"])))
    for gx in ((-16, -6), (6, 16)):
        body = body.cut(span(gx[0], gx[1], p["grove_top_y"][0], p["grove_top_y"][1], -6, 0.1))
    return body, core


# ---------------- ピン（ピンの座標: 軸は +X、x = 0 が腕の外の面、+X が頭の中へ。角度は +Y から +Z へ） ----------------
def ax_cyl(r, x0, x1):
    return cq.Workplane("YZ").circle(r).extrude(x1 - x0).translate((x0, 0, 0))


def wedge(a0, a1, x0, x1, r=8.0):
    """軸のまわりの a0°〜a1° の扇形の柱"""
    n = max(2, int((a1 - a0) / 5) + 1)
    pts = [(0.0, 0.0)] + [(r * math.cos(math.radians(a0 + (a1 - a0) * i / (n - 1))), r * math.sin(math.radians(a0 + (a1 - a0) * i / (n - 1)))) for i in range(n)]
    return cq.Workplane("YZ").polyline(pts).close().extrude(x1 - x0).translate((x0, 0, 0))


def spin(s, deg):
    return s.rotate((0, 0, 0), (1, 0, 0), deg)


def lug_half_angle(at_r):
    """半径 at_r での、出っぱりの中心から縁までの角度"""
    return math.degrees(math.atan2(P["lug"][0] / 2, at_r))


def bayonet():
    """腕から削る形（入口の溝 2 本 + 奥の回る溝）と、止まる手前の段（削ったあとに足す）"""
    p = P
    w, r, a, t = p["lug"]
    g0, g1 = p["bay_groove"]
    rr, a_in, turn = p["bay_r"], p["bay_in"], p["bay_turn"]
    h = lug_half_angle(p["technic_d"] / 2) + 2.0   # 溝の端: 出っぱりの根もと（穴の縁）の角まで + 遊び
    notch = span(-1, g1, 0, rr, -p["bay_notch_w"] / 2, p["bay_notch_w"] / 2)
    cut = None
    for k in (0, 180):
        n = spin(notch, a_in + k)
        g = ax_cyl(rr, g0, g1).intersect(wedge(a_in + k - h, a_in + k + turn + h, g0 - 1, g1 + 1))
        cut = n.union(g) if cut is None else cut.union(n).union(g)
    rib = None
    ring = ax_cyl(rr, g0, g1).cut(ax_cyl(r - p["bay_detent"], g0 - 1, g1 + 1))
    for k in (0, 180):   # 止まる位置の出っぱりの後ろの縁（段の半径での）の 1° 手前
        e = a_in + k + turn - lug_half_angle(r - p["bay_detent"]) - 1.0
        q = ring.intersect(wedge(e - 4, e, g0 - 1, g1 + 1))
        rib = q if rib is None else rib.union(q)
    return cut, rib


def pin():
    """3D プリントのピン。出っぱりは ±Y（0° と 180°）。上下（Z）を平らに削ってある（寝かせて印刷する）"""
    p = P
    L, t = p["pin_len"], p["pin_tip"]
    r = p["pin_d"] / 2
    s = ax_cyl(p["pin_cap_d"] / 2, -p["pin_cap_t"], 0).union(ax_cyl(r, 0, L - t))
    s = s.union(cq.Workplane("YZ").circle(r).workplane(offset=t).circle(r - t).loft().translate((L - t, 0, 0)))
    w, lr, a, lt = p["lug"]
    for sy in (-1, 1):
        y0, y1 = sorted((sy * (r - 0.3), sy * lr))
        s = s.union(span(a, a + lt, y0, y1, -w / 2, w / 2))
    sw, sd = p["pin_slot"]   # ドライバーの溝は出っぱりと同じ向き（Y）
    s = s.cut(span(-p["pin_cap_t"] - 1, -p["pin_cap_t"] + sd, -5, 5, -sw / 2, sw / 2))
    f = p["pin_flat"] / 2
    return s.cut(span(-5, L + 1, -5, 5, f, 5)).cut(span(-5, L + 1, -5, 5, -5, -f))


def place_pin(s, side, py):
    """ピンの座標の形を、頭の座標の腕の穴へ置く（右の腕は X を裏返す）"""
    p = P
    out = p["head_w"] / 2 + p["arm_t"]
    return s.mirror("YZ").translate((out, py, p["pin_z"])) if side > 0 else s.translate((-out, py, p["pin_z"]))


def technic_pins():
    """組んだ位置のピン（止めた向き = 入口から回した角度）"""
    p = P
    pins = None
    for side in (-1, 1):
        for i in p["pins_used"]:
            q = place_pin(spin(pin(), p["bay_in"] + p["bay_turn"]), side, p["pin_y"][i])
            pins = q if pins is None else pins.union(q)
    return pins


if __name__ == "__main__":
    out = pathlib.Path(__file__).with_name("out")
    out.mkdir(exist_ok=True)
    lcd_body, glass = lcd()
    parts = {
        "saddle": saddle(),
        "case_front": case_front(),
        "case_back": case_back(),
    }
    model = {
        "lcd1602": to_head(lcd_body),
        "lcd1602_glass": to_head(glass),
        "pcf8574_backpack": to_head(backpack()),
        "dupont_4p": to_head(dupont()),
    }
    body, core = head_proxy()
    colors = {"saddle": (0.95, 0.6, 0.1), "case_front": (0.9, 0.9, 0.9), "case_back": (0.75, 0.75, 0.75),
              "lcd1602": (0.1, 0.4, 0.15), "lcd1602_glass": (0.2, 0.45, 0.95), "pcf8574_backpack": (0.1, 0.2, 0.7),
              "dupont_4p": (0.1, 0.1, 0.1), "stackchan_head": (0.95, 0.95, 0.9), "cores3": (0.25, 0.25, 0.25),
              "technic_pins": (0.2, 0.2, 0.2)}
    asm = cq.Assembly(name="charlcd_on_stackchan")
    for k, v in {**parts, **model, "stackchan_head": body, "cores3": core, "technic_pins": technic_pins()}.items():
        asm.add(v, name=k, color=cq.Color(*colors[k]))
    asm.export(str(out / "charlcd_on_stackchan.step"))
    # 液晶と I2C の基板だけ（液晶の座標）
    lcd_asm = cq.Assembly(name="lcd1602_i2c")
    lcd_asm.add(lcd_body, name="lcd1602", color=cq.Color(*colors["lcd1602"]))
    lcd_asm.add(glass, name="glass", color=cq.Color(*colors["lcd1602_glass"]))
    lcd_asm.add(backpack(), name="pcf8574_backpack", color=cq.Color(*colors["pcf8574_backpack"]))
    lcd_asm.export(str(out / "lcd1602_i2c.step"))
    # 部品ごと: STEP は組んだ位置、STL は印刷する向き（平らな面を下）
    # X 軸まわり +90°: (x, y, z) → (x, -z, y) なので後ろの面（-Y）が下、-90° なら前の面（+Y）が下
    flip = {
        "saddle": lambda s: s.rotate((0, 0, 0), (1, 0, 0), 90),           # 後ろの面を下（U の字の断面のまま積む。サポートなし）
        "case_front": lambda s: s.rotate((0, 0, 0), (1, 0, 0), -90),      # 前の板を下
        "case_back": lambda s: s.rotate((0, 0, 0), (1, 0, 0), 90),        # ふたの外の面を下
    }
    for k, v in parts.items():
        cq.exporters.export(v, str(out / f"{k}.step"))
        pr = flip[k](v)
        bb = pr.val().BoundingBox()
        pr = pr.translate((-bb.center.x, -bb.center.y, -bb.zmin))
        cq.exporters.export(pr, str(out / f"{k}.stl"), tolerance=0.02, angularTolerance=0.1)
        vol = v.val().Volume() / 1000
        bb = v.val().BoundingBox()
        print(f"{k}: {bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm, {vol:.1f} cm3, PLA 約 {vol * 1.24:.0f} g（中まで詰めたとき）")
    # ピンは寝かせたまま（平らな面が下）。4 本使うので、予備を入れて 6 本並べた STL も書く
    pn = pin()
    cq.exporters.export(pn, str(out / "pin.step"))
    bb = pn.val().BoundingBox()
    pn = pn.translate((0, 0, -bb.zmin))
    cq.exporters.export(pn, str(out / "pin.stl"), tolerance=0.01, angularTolerance=0.1)
    six = None
    for i in range(6):
        q = pn.translate((0, i * 10.0, 0))
        six = q if six is None else six.union(q)
    cq.exporters.export(six, str(out / "pin_x6.stl"), tolerance=0.01, angularTolerance=0.1)
    print(f"pin: {bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm, {pin().val().Volume() / 1000 * 1.24:.2f} g（1 本）")
    for k, v in model.items():
        bb = v.val().BoundingBox()
        print(f"{k}: X {bb.xmin:.1f}..{bb.xmax:.1f} Y {bb.ymin:.1f}..{bb.ymax:.1f} Z {bb.zmin:.1f}..{bb.zmax:.1f}")
