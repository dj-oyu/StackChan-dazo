#!/usr/bin/env python3
"""過剰設計・過剰実装を止めるための検査。上限と決まりは budget.json に書く。

    python firmware/tools/harness/check.py

検査すること:
  1. 仕様の状態の数が budget と一致する（状態を増やすなら、budget を直して理由を書く）
  2. 仕様の遷移の数が上限以下
  3. C の遷移の表 = 仕様の遷移（仕様にない遷移を実装しない / 仕様の遷移を実装し忘れない）
  4. 仕様の遷移には、どれもシナリオのテストがある（テストのない遷移を仕様に足さない）
  5. 仕様の定義は、どれもどこかで使われている（使わない定義を残さない）
  6. C の公開関数は、どれも PC のテストから呼ばれている（使わない公開関数を作らない）
  7. ファイルと置き場所ごとの行数・ファイル数が上限以下
  8. 置き場所ごとに禁止した書き方がない（汎用の仕組み・動的メモリ・ESP-IDF への依存 など）
  9. include が §15.2 の依存の向きに従う
"""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]          # リポジトリの一番上
BUDGET = json.loads((ROOT / "firmware/tools/harness/budget.json").read_text(encoding="utf-8"))
SPEC = ROOT / "firmware/spec/stackchan.qnt"
SPEC_TEST = ROOT / "firmware/spec/stackchan_test.qnt"
REPLAY_C = ROOT / "firmware/components/sc_console/sc_console.c"   # 遷移の名前の表
# PC のテスト（sc_replay）にリンクされるもの。公開関数はここから呼ばれていなければならない
HOST_SRCS = sorted((ROOT / "firmware/test/host").glob("*.c")) + [REPLAY_C]
CODE_EXT = {".c", ".h", ".cpp", ".hpp", ".cc", ".S"}   # .S: PIE のアセンブリも数える

errors = []


def err(rule, msg):
    errors.append(f"[{rule}] {msg}")


def read(p):
    return p.read_text(encoding="utf-8")


def strip_c_comments(s):
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)


def strip_qnt_comments(s):
    return re.sub(r"//[^\n]*", "", s)


def lines(p):
    return len(read(p).splitlines())


def code_files(area):
    d = ROOT / area
    if d.is_file():
        return [d]
    if not d.exists():
        # "firmware/main/mode" のように、ファイル名の頭で指すこともある
        return sorted(p for p in d.parent.glob(d.name + "*") if p.suffix in CODE_EXT) if d.parent.exists() else []
    return sorted(p for p in d.rglob("*") if p.is_file() and p.suffix in CODE_EXT | {".py", ".sh", ".ps1", ".qnt"}
                  and "build" not in p.relative_to(d).parts)   # テストが組むときの写し（test/host/build。Git に入れない）は数えない


spec = strip_qnt_comments(read(SPEC))
spec_test = strip_qnt_comments(read(SPEC_TEST))

# ---------- 1. 状態の数 ----------
for name, want in BUDGET["spec_variants"].items():
    if name.startswith("_"):
        continue
    m = re.search(rf"^\s*type {name} =([^\n]*)", spec, flags=re.M)
    if not m:
        err("states", f"仕様に type {name} がない")
        continue
    have = len([v for v in m.group(1).split("|") if v.strip()])
    if have != want:
        err("states", f"type {name} の選択肢が {have} 個（budget は {want}）。"
                      f"状態を増やす・減らすなら budget.json を直し、reasons に理由を書く")

# ---------- 2-4. 遷移 ----------
spec_events = set(re.findall(r'name: "(\w+)"', spec)) - {"init"}
if len(spec_events) > BUDGET["spec_max_events"]:
    err("events", f"仕様の遷移が {len(spec_events)} 個（上限 {BUDGET['spec_max_events']}）")

m = re.search(r"static const char \*EVENT\[\] = \{(.*?)\};", read(REPLAY_C), flags=re.S)
c_events = set(re.findall(r'"(\w+)"', m.group(1))) if m else set()
for e in sorted(c_events - spec_events):
    err("parity", f"C にあって仕様にない遷移: {e}（先に仕様とテストを書く）")
for e in sorted(spec_events - c_events):
    err("parity", f"仕様にあって C にない遷移: {e}")

for e in sorted(spec_events):
    if not re.search(rf"\b{e}\b", spec_test):
        err("untested", f"遷移 {e} を使うシナリオのテストがない（stackchan_test.qnt に足すか、仕様から消す）")

# ---------- 5. 使われない仕様の定義 ----------
EXEMPT = {"init", "step", "safety"}
defs = re.findall(r"^\s*(?:pure def|pure val|def|val|action)\s+(\w+)", spec, flags=re.M)
for d in defs:
    if d in EXEMPT or d.startswith("seen"):
        continue
    uses = len(re.findall(rf"\b{d}\b", spec)) - 1 + len(re.findall(rf"\b{d}\b", spec_test))
    if uses <= 0:
        err("unused-spec", f"仕様の {d} がどこからも使われていない")

# ---------- 6. 使われない公開関数 ----------
host_src = "".join(strip_c_comments(read(p)) for p in HOST_SRCS)
for h in sorted((ROOT / "firmware/components").glob("*/include/*.h")):
    for fn in re.findall(r"^[A-Za-z_][\w \*]*?\b(\w+)\s*\([^;{]*\)\s*;", strip_c_comments(read(h)), flags=re.M):
        if not re.search(rf"\b{fn}\s*\(", host_src):
            err("unused-api", f"{h.relative_to(ROOT).as_posix()} の {fn}() が PC のテストから呼ばれていない"
                              f"（テストするか、static にして公開をやめる）")

# ---------- 7. 行数とファイル数 ----------
for f, limit in BUDGET["files"].items():
    if f.startswith("_"):
        continue
    p = ROOT / f
    if p.exists() and lines(p) > limit:
        err("size", f"{f} が {lines(p)} 行（上限 {limit}）。分けるより先に、要らないものを消せないか見る")
for area, lim in BUDGET["areas"].items():
    if area.startswith("_"):
        continue
    files = code_files(area)
    total = sum(lines(p) for p in files)
    if total > lim["max_lines"]:
        err("size", f"{area} が合計 {total} 行（上限 {lim['max_lines']}）")
    if len(files) > lim["max_files"]:
        err("size", f"{area} のファイルが {len(files)} 個（上限 {lim['max_files']}）")
    for p in files:
        rel = p.relative_to(ROOT).as_posix()
        if p.suffix in {".c", ".cpp", ".cc"} and rel not in BUDGET["files"] and lines(p) > BUDGET["default_max_lines_c"]:
            err("size", f"{rel} が {lines(p)} 行（上限 {BUDGET['default_max_lines_c']}）")

# ---------- 8. 禁止した書き方 ----------
for area, rules in BUDGET["forbidden"].items():
    if area.startswith("_"):
        continue
    for p in code_files(area):
        if p.suffix not in CODE_EXT:
            continue
        src = strip_c_comments(read(p))
        for pattern, why in rules:
            for m in re.finditer(pattern, src):
                ln = src[: m.start()].count("\n") + 1
                err("forbidden", f"{p.relative_to(ROOT).as_posix()}:{ln} `{m.group(0).strip()}` — {why}")

# ---------- 9. 依存の向き ----------
known = {pathlib.PurePosixPath(a).name for a in BUDGET["layers"] if not a.startswith("_")}
for area, allowed in BUDGET["layers"].items():
    if area.startswith("_"):
        continue
    me = pathlib.PurePosixPath(area).name
    for p in code_files(area):
        for inc in re.findall(r'#include\s*"([^"]+)"', read(p)):
            first = inc.split("/")[0]
            target = first if "/" in inc else re.sub(r"(_\w+)?\.h(pp)?$", "", first)
            target = "sc_core" if target.startswith("sc_core") else target
            if target in known and target != me and target not in allowed:
                err("layers", f"{p.relative_to(ROOT).as_posix()} が \"{inc}\" を include している"
                              f"（{me} から使えるのは {allowed or 'なし'}）")

if errors:
    print("\n".join(errors))
    print(f"\n{len(errors)} 件。直すか、意図した変更なら budget.json を直して reasons に理由を書く。")
    sys.exit(1)
print("harness: ok")
