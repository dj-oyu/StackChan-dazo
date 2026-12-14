"""表情の設計。make_face.py の表情と部品の形を差し替える。

- 瞳は、下がふくらんだ卵型
- 口は、顔の中央（鼻のあたり）に寄せる。左右にずらした表情と、どの表情でもずらせる mouth_l / mouth_r がある
- まつ毛は 12 種類。1〜4 は目じりから生える毛、5〜9 は目の輪郭を太くする線、10〜12 は 8 の笑い目だけを、
  太さの変わる 1 本の線にしたもの。lash のスライダーで選ぶ
- NUMBERS は、画面に出す通し番号。決めた番号は変えず、新しいものは最後に足す
表情の値は export_face.py が書き出す。形の式は face3d.cpp に写してあるので、ここを変えたら face3d.cpp も直す。
"""
import math

import make_face as mf
from make_face import clamp, on_face, shape

KEYS = mf.POSE_KEYS + ["mouth_y", "mouth_tilt"]


def mirror(pose):
    return {k: -v if k in ("mouth_x", "mouth_tilt", "tilt", "asym") else v for k, v in pose.items()}


# mouth_x は画面の右が正、mouth_tilt は右の端が下がると正。asym が正なら右目が細く、左の眉が上がる
POSES = {n: dict(zip(KEYS, v)) for n, v in {
    "neutral": (1.00, 1.00, 0, 0, 0.5, 5, 15, 0, 0.45, 0, 0, 24, 0),
    "happy": (0.80, -0.66, 0, -5, -1, 10, 20, 0, 1.0, 0.05, 0, 15, 0),
    "angry": (0.72, 0.92, 9, 8, 7, -6, 15, 0, 0.25, 0, 0, 25, 0),
    "sad": (0.70, 0.96, -7, 2, -6, -7, 13, 0, 0.35, -0.06, 0, 25, 0),
    "doubt": (0.80, 0.85, 0, -1, 1, -2, 12, 7, 0.35, 0.09, 1, 25, 0),
    "sleepy": (0.02, 0.80, -2, 4, -2, 2, 10, 0, 0.6, 0.10, 0, 23, 0),
    "smirk_r": (0.70, 0.95, 5, 3, 4, 6, 13, 17, 0.4, 0.05, 0.6, 27, -4),    # ニヤリ
    "pout_r": (0.86, 0.92, 2, 2, 4, -5, 8, 18, 0.9, 0.08, 0, 27, 1.5),      # ぷいっ
    "grin_r": (0.80, -0.66, 0, -5, -1, 10, 17, 18, 1.0, 0.07, 0, 16, -3),   # にっこり
    "wide1": (0.80, -0.66, 0, -5, -1, 10, 28, 0, 1.0, 0.05, 0, 14, 0),      # happy の口を横に広げた形
    "wide2": (0.80, -0.66, 0, -5, -1, 10, 37, 0, 1.0, 0.05, 0, 13, 0),
}.items()}
for _n in ("smirk", "pout", "grin"):
    POSES[_n + "_l"] = mirror(POSES[_n + "_r"])

# まつ毛 1 本ずつの（根もとの位置、長さの半分、はね上がり、太さ、反り）
LASHES = {
    1: ((0.60, 2.6, 1.75, 7.0, 1.6), (0.82, 4.2, 0.95, 5.4, 1.6), (0.97, 6.2, 0.35, 4.6, 1.6)),   # 3 本（前と同じ）
    2: ((0.84, 9.5, 0.42, 8.0, 3.0),),                                                             # 目じりをはね上げる 1 本
    3: ((0.72, 3.6, 1.45, 7.6, 1.2), (0.95, 5.2, 0.50, 6.8, 1.4)),                                  # 短くて太い 2 本
    4: ((0.62, 3.0, 1.50, 6.2, 1.2), (0.86, 9.0, 0.45, 7.6, 2.8)),                                  # はね上げる 1 本と、小さい 1 本
}


def heavy(u, r):   # 目頭から目じりへ太くなる。端は丸める
    return ((1 + u) / 2) ** 1.5 * min(1, r / 0.25)


# 目の輪郭を太くする線の、上まぶた側の太さ。u は目頭が -1、目じりが 1。r は端が 0、真ん中が 1。closed は目を閉じた度合い
LIDS = {
    5: lambda u, r, closed: 5.5 * r ** 0.6 * closed,                          # 閉じたときだけ: 真ん中が太いアーチ
    6: lambda u, r, closed: 8.0 * heavy(u, r) * closed,                       # 閉じたときだけ: 目じりへ太くなる
    7: lambda u, r, closed: 4.6 * r ** 0.5,                                   # いつも: 上まぶたの太い線
    8: lambda u, r, closed: 1.2 * min(1, r / 0.25) + 7.5 * heavy(u, r),       # いつも: 目じりへ太くなる上まぶた
    9: lambda u, r, closed: 3.2 * r ** 0.3,                                   # いつも: 目の全周を囲む
}
# 笑い目の線の太さ。v は線に沿った位置で、目頭が 0、目じりが 1。外へはねる毛は付けず、太さの変化だけで見せる。
# 閉じた目の線が隠れるように、真ん中は 5.5 より太くする。笑い目のほかは 8（24 番）と同じ形
STROKES = {
    10: lambda v: 3.0 + 6.5 * math.sin(math.pi * v ** 1.8) ** 1.3,   # 目じり寄りの肩が太い（52 番、採用）
    11: lambda v: 3.0 + 6.5 * math.sin(math.pi * v) ** 1.5,          # 真ん中が太い
    12: lambda v: 2.8 + 6.0 * v * v * (3 - 2 * v),                   # 目じりへ太くなり、丸く終わる
}
LASH_COUNT = len(LASHES) + len(LIDS) + len(STROKES)

NUMBERS = {n: i for i, n in enumerate((
    "neutral", "happy", "angry", "sad", "doubt", "sleepy",
    "smirk_l", "smirk_r", "pout_l", "pout_r", "grin_l", "grin_r",
    "blink", "mouth", "mouth_l", "mouth_r",
    *(f"lash{n}" for n in range(1, 10)),
    "基本 乾電池", "頭頂 1 ぜんまい", "頭頂 2 ボルト", "頭頂 3 ボルト2本", "頭頂 4 ねこ耳", "頭頂 5 ふたば", "頭頂 6 つの",
    "横 1 音波マーク", "横 2 ヘッドセット", "横 3 フィン", "横 4 たれ耳", "横 5 横ぜんまい",
    "外装 1 パネルライン", "外装 2 くまフード", "（欠番: 丸いフーディー）",
    "小物 1 丸めがね", "小物 2 ヘッドホン", "小物 3 ミニベレー帽",
    *(f"hood{n}" for n in range(1, 6)), "shadow",
    "wide1", "wide2", *(f"lash{n}" for n in STROKES),
    "cloth1", "cloth2", "cloth3", "band1", "band2", "band3"), 1)}


def egg_curve(top, bottom, slant, low, sharp):
    """一番太いところを中心より low だけ下げた形の、(t, r, 上の端, 下の端)。sharp が 1 なら、上は細く、下はふっくらする。"""
    for i in range(mf.COLS + 1):
        t, r = -math.cos(math.pi * i / mf.COLS), max(0.0, math.sin(math.pi * i / mf.COLS))
        y0 = (top - low) * r ** (1 + 0.05 * sharp) + low + slant * t
        y1 = (bottom - low) * r ** (1 - 0.14 * sharp) + low + slant * 0.2 * t
        want = 5.5 * (0.25 + 0.75 * math.sqrt(r))
        if y1 - y0 < want:
            m = (y0 + y1) / 2
            y0, y1 = m - want / 2, m + want / 2
        yield t, r, y0, y1


def egg(cx, cy, hw, curve):
    return [on_face(cx + hw * t, cy + y0 + (y1 - y0) * j / 2, 3 + (5 * r if j == 1 else 0))
            for t, r, y0, y1 in curve for j in range(3)]


def lid(cx, cy, hw, curve, side, style, closed):
    """目の輪郭に沿う線。9 だけは、目の後ろに置いたひと回り大きい形。

    8（24 番）は、目を開けた形とまばたきに採用した。目との間に残る細いすき間も含めて選ばれた形なので、埋めない。
    """
    out = []
    for t, r, y0, y1 in curve:
        w = LIDS[style](side * t, r, closed)
        if style == 9:
            x, lo, hi, lift = cx + (hw + 3.2) * t, y0 - w, y1 + w, 2.6
        else:
            x, lo = cx + (hw + (1.5 if style in (6, 8) and side * t > 0 else 0)) * t, y0 - w
            hi, lift = y0 + min(1.0, w), 3.6
        out += [on_face(x, cy + lo + (hi - lo) * j / 2, lift) for j in range(3)]
    return out


def finer(pts):
    """3 点ずつの列の間に、真ん中の列を足す（形は変わらない）。"""
    out = list(pts[:3])
    for i in range(3, len(pts), 3):
        out += [tuple((p + q) / 2 for p, q in zip(pts[i - 3 + j], pts[i + j])) for j in range(3)] + list(pts[i:i + 3])
    return out


def stroke(cx, cy, hw, arch, tilt, side, width):
    """笑い目の線。縦ではなく、線と直角の方向に太さを付ける。両端は丸くする。"""
    ease, n = 0.04, mf.COLS * 2   # 下にある閉じた目の端が隠れるように、少しだけ先まで延ばす
    total, out = math.pi * (hw - arch) / 2, []
    for i in range(n + 1):
        s = 0.1 * i / n + 0.45 * (1 - math.cos(math.pi * i / n))   # 丸い端は細かく
        a = (math.pi + 2 * ease) * s - ease
        w = width(s if side > 0 else 1 - s) / 2
        end = min(s, 1 - s) * total
        if end < w:
            w = math.sqrt(max(0.0, w * w - (w - end) ** 2))
        nx, ny = math.cos(a) * arch, -math.sin(a) * hw   # アーチの外向き（arch は負）
        k = w / math.hypot(nx, ny)
        x, y = -hw * math.cos(a), arch * math.sin(a) - tilt * math.cos(a)
        out += [on_face(cx + x + nx * k * j, cy + y + ny * k * j, 3.6 + (5.4 * max(0.0, math.sin(a)) if j == 0 else 0))
                for j in (1, 0, -1)]
    return out


def lips(cx, cy, w, top, low, lean, curl, cols=24):
    """口。上の線はゆるく、下の線は深い U 字。curl が 1 なら、口角を丸くふくらませて内側へ曲げる（0 は閉じた 1 本の線）。"""
    out, rho, lift = [], min(4.0, w * 0.17), 4.2 * curl
    for i in range(cols + 1):
        t, r = -math.cos(math.pi * i / cols), max(0.0, math.sin(math.pi * i / cols))
        a = w * abs(t)
        if a > w - rho:   # 口角の外側は円、内側はなだらかに上の線へつながる
            bump = lift * math.sqrt(max(0.0, 1 - ((a - w + rho) / rho) ** 2))
        else:
            f = clamp(1 - (w - rho - a) / (2.4 * rho))
            bump = lift * f * f * (3 - 2 * f)
        x0, y0 = w * t - math.copysign(0.45 * bump, t) * (abs(t) > 0.01), top * r * r - bump
        x1, y1 = w * t, low * r ** (1 - 0.28 * curl)
        want = 3.6 * (0.25 + 0.75 * math.sqrt(r)) * (1 - curl)
        if y1 - y0 < want:
            m = (y0 + y1) / 2
            y0, y1 = m - want / 2, m + want / 2
        out += [on_face(cx + x, cy + y + lean * x / w, 3) for x, y in ((x0, y0), ((x0 + x1) / 2, (y0 + y1) / 2), (x1, y1))]
    return out


def decals(p, blink=0.0, mouth=0.0, gx=0.0, gy=0.0, mouth_side=0.0):
    out = {}
    for side, tag in ((-1, "L"), (1, "R")):
        lean = p["asym"] * side
        k = 1 - lean * (0.32 if lean > 0 else 0.1)
        is_open, ry, slant = 1 - blink, 27 * k, -p["slant"] * side
        top = -ry * p["top"] * is_open + 9 * (1 - is_open)
        bottom = ry * p["bottom"] * is_open + 12 * (1 - is_open)
        ex, ey, height = side * 47 + gx * 11, -2 + gy * 8, bottom - top
        g = clamp((height - 9) / 26)
        round_ = g * clamp(p["top"] * 1.2)   # 目を閉じたときと眠い目は、前と同じ形のまま
        curve, hw = list(egg_curve(top, bottom, slant, 6.5 * round_, round_)), 21 + 1.5 * round_
        out["Eye." + tag] = egg(ex, ey, hw, curve)

        amount = clamp((9 - height) / 5)
        for style in LIDS:
            out[f"Lash{style}0.{tag}"] = lid(ex, ey, hw, curve, side, style, amount)
        arch, tilt = (top + bottom) / 2, slant * 0.6
        up = clamp(-arch / 8, -1, 1)
        smile_eye = amount * max(0, up)
        for style, width in STROKES.items():
            pts = finer(lid(ex, ey, hw, curve, side, 8, amount))
            if smile_eye > 0:
                pts = [tuple(p0 + (p1 - p0) * smile_eye for p0, p1 in zip(a, b))
                       for a, b in zip(pts, stroke(ex, ey, hw, arch, tilt, side, width))]
            out[f"Lash{style:X}0.{tag}"] = pts   # 名前の 5 文字目が種類（16 進数の 1 文字）
        for style, hairs in LASHES.items():
            for n, (at, half_len, sl, base0, curl) in enumerate(hairs):
                half, base, s0 = half_len * amount, base0 * (0.4 + 0.6 * amount), -sl * up
                x = ex + side * (21 * at + half)
                y = ey + arch * math.sqrt(1 - at * at) + tilt * side * at + s0 * half
                s, taper, bend = side * s0 * half, side * base * 0.25, curl * up * amount
                out[f"Lash{style}{n + 1}.{tag}"] = shape(x, y, half, (bend, s + taper, -base / 4), (bend, s - taper, base / 4),
                                                         3.2, 3.2, cols=6)

        px, py, hy = -gx * 2.5, -gy * 2, ey + (top + bottom) / 2
        big = g * clamp(1 - abs(slant) / 22)   # まぶたが傾いているときは小さくし、低い側へ寄せる
        bx, by = ex - 6 * big + slant * 0.5 + px, hy - 7 * g + abs(slant) * 0.35 + py
        out["ShineBig." + tag] = shape(bx, by, 6.5 * big, (-7.5 * big, 0, 0), (7.5 * big, 0, 0), 0, 9.5, cols=6)
        out["ShineSmall." + tag] = shape(ex + 8 + px, hy + 11 * g + py, 3 * g, (-3 * g, 0, 0), (3 * g, 0, 0), 0, 9.5, cols=6)

        brow = p["brow_y"] - 8 * max(0, -lean)
        bt = -p["brow_tilt"] * side
        out["Brow." + tag] = shape(side * 47 + gx * 5.5, -41 + brow + gy * 3.2, 16, (-5, bt, 0), (-1, bt, 0), 4, 2.5, 1)

        blush = []
        for i in range(mf.COLS + 1):
            t, r = -math.cos(math.pi * i / mf.COLS), math.sin(math.pi * i / mf.COLS)
            for dy in (-14 * r, 0, 14 * r):
                blush.append(on_face(side * 76 + gx * 5 + (0.5 if dy == 0 and 0 < i < mf.COLS else 16.5) * t, 28 + gy * 3 + dy, 2))
        out["Blush." + tag] = blush

    w, smile = p["mouth_w"] * (1 - 0.22 * mouth), p["smile"]
    opening = 20 * mouth + (max(0, smile - 8) * 5.5 * (1 - 0.6 * mouth))
    cx, my = p["mouth_x"] + mouth_side * 17 + gx * 5, p["mouth_y"] + abs(mouth_side) * 6 + gy * 4 - smile / 2
    low, lean = smile + opening, p["mouth_tilt"]
    curl = clamp(opening / 8)
    top = smile * (1 - 0.6 * mouth)
    out["Mouth"] = lips(cx, my, w, top + (smile * 0.35 - top) * curl, low, lean, curl)
    h = max(0, opening - 4) / 2
    k = clamp(h / 4)
    out["Tongue"] = shape(cx, my + low * 0.75 - 2, w * 0.6 * k, (-h, lean * 0.6 * k, 0), (low * 0.22 * k, lean * 0.6 * k, 0), 0, 5, 2)
    return out


def use():
    mf.POSES, mf.decals = POSES, decals
    mf.EMOTIONS = [n for n in POSES if n != "neutral"]
    mf.SMILES = ["happy", "grin_l", "grin_r", "wide1", "wide2"]
    mf.EXTRA = {"mouth_l": {"mouth_side": -1}, "mouth_r": {"mouth_side": 1}}
    mf.PAIRS = [(n, "mouth") for n in mf.EMOTIONS]
    mf.CONTROLS = mf.EMOTIONS + ["blink", "mouth", "gaze_x", "gaze_y", "mouth_l", "mouth_r"]
