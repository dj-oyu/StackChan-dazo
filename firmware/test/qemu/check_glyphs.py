#!/usr/bin/env python3
"""画面に出す文字が、すべて日本語フォント（components/jp_font）に入っているかを確かめる。

フォントにない字は、本体の画面では空白（豆腐）になり、QEMU でも実機でもエラーにならない。
だから、文面を書いた agent/main/apps/*.cpp の文字列を全部拾って、フォントの字の一覧と比べる。
"""
import pathlib
import re
import sys

FW = pathlib.Path(__file__).resolve().parents[2]
# jp_font の本体と、それを補うフォント（足りない字だけを入れたもの）の両方を見る
font = "".join(p.read_text(encoding="utf-8", errors="replace") for p in (FW / "components/jp_font").glob("*.c"))
have = {int(h, 16) for h in re.findall(r"U\+([0-9A-Fa-f]{4,5})", font)}

missing = {}
for src in sorted((FW / "agent/main/apps").glob("*.cpp")):
    code = re.sub(r"//[^\n]*", "", src.read_text(encoding="utf-8"))
    for lit in re.findall(r'"((?:[^"\\\n]|\\.)*)"', code):
        text = re.sub(r"\\.", "", lit)                 # \n などのエスケープは字ではない
        for ch in text:
            if ord(ch) not in have:
                missing.setdefault(ch, src.name)

if missing:
    for ch, where in sorted(missing.items()):
        print(f"フォントにない字: {ch!r} (U+{ord(ch):04X}) — {where}")
    sys.exit(1)
print(f"glyphs: ok（フォント {len(have)} 字）")
