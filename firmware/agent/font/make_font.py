"""画面の字のフォント agent/font/jp_sans.ttf を作る（mu が TrueType のまま読んで描く。区画 font に置く）。

    python agent/font/make_font.py [NotoSansJP-VF.ttf のパス]

元は Noto Sans JP（可変フォント。Windows 11 の C:/Windows/Fonts/NotoSansJP-VF.ttf。SIL Open Font License 1.1、OFL.txt）。
太さ 400 に固め、字は LVGL 用のフォント（components/jp_font の font_noto_jp_20_4*.c。かな漢字変換の候補も、この字で
描けるものだけを出す）と同じものに絞る。mu の読み方（mu_ttf）に合わせて、ヒンティングと字の並べ方の表は捨て、
部品を組み合わせた字は普通の字にばらす（mu_ttf は組み合わせた字を描けない）。
"""
import os
import re
import sys

from fontTools import subset
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = sys.argv[1] if len(sys.argv) > 1 else "C:/Windows/Fonts/NotoSansJP-VF.ttf"
JP_FONT = os.path.join(HERE, "..", "..", "components", "jp_font")
OUT = os.path.join(HERE, "jp_sans.ttf")
EXTRA = "▽▼▲×●…"   # 画面で使う記号（jp_font にあるはずだが、念のため）


def lvgl_codepoints(path):
    """lv_font_conv が書いた .c の字の一覧。"""
    s = open(path, encoding="utf-8").read()
    lists = {}
    for m in re.finditer(r"static const uint(?:16|8)_t (unicode_list_\d+|glyph_id_ofs_list_\d+)\[\] = \{(.*?)\};", s, re.S):
        body = re.sub(r"/\*.*?\*/", "", m.group(2), flags=re.S)
        lists[m.group(1)] = [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", body)]
    cps = set()
    for m in re.finditer(r"\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = \d+,\s*"
                         r"\.unicode_list = (\w+), \.glyph_id_ofs_list = (\w+), \.list_length = (\d+), \.type = (\w+)", s):
        start, length, ul, ofs, n, kind = int(m[1]), int(m[2]), m[3], m[4], int(m[5]), m[6]
        if kind.endswith("FORMAT0_TINY"):
            cps.update(range(start, start + length))
        elif kind.endswith("FORMAT0_FULL"):
            cps.update(start + i for i in range(length) if i == 0 or lists[ofs][i] != 0)
        else:
            cps.update(start + d for d in lists[ul][:n])
    return cps


def decompose(font):
    """組み合わせた字（composite）を、輪郭だけの字にする。"""
    glyf, gs, n = font["glyf"], font.getGlyphSet(), 0
    for name in font.getGlyphOrder():
        if not glyf[name].isComposite():
            continue
        rec = DecomposingRecordingPen(gs)
        gs[name].draw(rec)
        pen = TTGlyphPen(gs)
        rec.replay(pen)
        glyf[name] = pen.glyph()
        n += 1
    return n


def main():
    cps = set()
    for f in ("font_noto_jp_20_4.c", "font_noto_jp_20_4_extra.c"):
        cps |= lvgl_codepoints(os.path.join(JP_FONT, f))
    cps |= {ord(c) for c in EXTRA} | {0x20}
    font = instancer.instantiateVariableFont(TTFont(SRC), {"wght": 400})
    opts = subset.Options()
    opts.layout_features = []
    opts.hinting = False
    opts.notdef_outline = True
    opts.name_IDs = ["*"]
    opts.name_languages = ["*"]
    opts.drop_tables += ["DSIG", "GSUB", "GPOS", "GDEF", "BASE", "vhea", "vmtx", "VORG", "STAT", "meta"]
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=sorted(cps))
    sub.subset(font)
    n = decompose(font)
    missing = sorted(c for c in cps if c not in font.getBestCmap())
    font.save(OUT)
    print(f"{OUT}: {os.path.getsize(OUT):,} バイト、字 {len(font.getGlyphOrder())}（ばらした字 {n}）、"
          f"元のフォントにあって Noto Sans JP にない字 {len(missing)}: {''.join(map(chr, missing[:40]))}")


if __name__ == "__main__":
    main()
