#!/usr/bin/env python3
"""Quint のトレース（ITF）を C の sc_core で 1 歩ずつ再生し、状態が仕様と一致するかを確かめる。

使い方:
    python replay.py <sc_replay 実行ファイル> <trace.itf.json>...

各トレースについて:
  1. 最初の状態の w.configured・w.outfit・w.provider で sc_init() する
  2. 2 番目以降の状態の ev（遷移の名前と引数）を、1 行のイベントとして実行ファイルに渡す
  3. 実行ファイルが出す状態（JSON）と、トレースの w を比べる。最初に食い違った場所を表示して止まる
"""
import json
import concurrent.futures
import subprocess
import sys


def canon(v):
    """ITF の値を、比べやすい素直な JSON にする。"""
    if isinstance(v, dict):
        if "#bigint" in v:
            return int(v["#bigint"])
        if "#set" in v:
            return sorted((canon(x) for x in v["#set"]), key=lambda x: json.dumps(x, sort_keys=True))
        if "#tup" in v:
            return [canon(x) for x in v["#tup"]]
        if "#map" in v:
            return sorted(([canon(k), canon(x)] for k, x in v["#map"]), key=lambda x: json.dumps(x, sort_keys=True))
        if set(v.keys()) == {"tag", "value"}:
            val = canon(v["value"])
            return v["tag"] if val == [] else {v["tag"]: val}
        return {k: canon(x) for k, x in v.items() if not k.startswith("#")}
    if isinstance(v, list):
        return [canon(x) for x in v]
    return v


def normalize(state):
    """仕様の w と obs だけを取り出し、集合として扱うもの（req, voiceTools, can）は順番をそろえる。"""
    s = json.loads(json.dumps({"w": state["w"], "obs": state["obs"]}))
    s["w"]["req"] = sorted(s["w"]["req"], key=lambda x: json.dumps(x))
    s["obs"]["voiceTools"] = sorted(s["obs"]["voiceTools"])
    s["obs"]["can"] = sorted(s["obs"].get("can", []), key=lambda x: json.dumps(x))   # 許される遷移（C は sc_can で数える）
    return s


def event_line(ev):
    """Quint の Event を、実行ファイルが読む 1 行にする。"""
    llm = ev["llm"]
    if isinstance(llm, dict):          # RTools([...])
        tag, tools = "RTools", llm["RTools"]
    else:
        tag, tools = llm, []
    fields = [ev["name"], "1" if ev["ok"] else "0", ev["battery"], ev["how"], ev["msg"],
              ev["kind"], ev["ran"], tag, str(ev["arg"]), str(len(tools))] + tools
    return " ".join(fields)


def first_diff(a, b, path=""):
    if type(a) is not type(b):
        return path, a, b
    if isinstance(a, dict):
        for k in sorted(set(a) | set(b)):
            if k not in a or k not in b:
                return f"{path}.{k}", a.get(k), b.get(k)
            d = first_diff(a[k], b[k], f"{path}.{k}")
            if d:
                return d
        return None
    if isinstance(a, list):
        if len(a) != len(b):
            return f"{path} (長さ)", a, b
        for i, (x, y) in enumerate(zip(a, b)):
            d = first_diff(x, y, f"{path}[{i}]")
            if d:
                return d
        return None
    return None if a == b else (path, a, b)


def load(path):
    """トレースを読み、(状態の列, 実行ファイルに渡す行の列) を返す。"""
    trace = json.load(open(path, encoding="utf-8"))
    states = [{k: canon(v) for k, v in s.items() if not k.startswith("#") and not k.startswith("mbt::")}
              for s in trace["states"]]
    lines = ["init " + ("1 " if states[0]["w"]["configured"] else "0 ") + states[0]["w"]["outfit"] + " " + states[0]["w"]["provider"]]
    lines += [event_line(s["ev"]) for s in states[1:]]
    return states, lines


def compare(states, lines, got):
    """仕様の状態の列と、C が出した JSON の列を比べる。最初の食い違いを文字列で返す（なければ None）。"""
    for i, s in enumerate(states):
        if i >= len(got):
            return f"step {i}: 実行ファイルの出力が足りない"
        if "error" in got[i]:
            return f"step {i} ({lines[i]}): C 側で {got[i]['error']}"
        d = first_diff(normalize(s), normalize(got[i]), "")
        if d:
            p, want, have = d
            return f"step {i} ({lines[i]}): {p}\n      仕様: {json.dumps(want, ensure_ascii=False)}\n      C   : {json.dumps(have, ensure_ascii=False)}"
    return None


def has_state(path):
    """assert だけのテスト（表の決まりの検査など）のトレースには状態がない。そういうものは再生しない。"""
    states = json.load(open(path, encoding="utf-8"))["states"]
    return bool(states) and "w" in states[0]


def replay(runner, path):
    if not has_state(path):
        return "skip"
    states, lines = load(path)
    out = subprocess.run([runner], input="\n".join(lines) + "\n", capture_output=True, text=True)
    if out.returncode != 0:
        return f"実行ファイルが異常終了 (code {out.returncode}): {out.stderr.strip()}"
    return compare(states, lines, [json.loads(l) for l in out.stdout.splitlines() if l.strip()])


def long_run(runner, turns=100):
    """ツールを使うターンを続けても断られないこと。仕様は実行の記録を全部残し、C は新しい 64 件だけを残す。"""
    turn = ["tgArrive", "agentStart", "llm 0 BOk EndDone Chat Motion TOk RTools 0 1 Motion", "runTool", "llm", "finish"]
    lines = ["init 1", "bootDone", "wifiUp", "internetUp"] + turn * turns
    out = subprocess.run([runner], input="\n".join(lines) + "\n", capture_output=True, text=True)
    got = [json.loads(l) for l in out.stdout.splitlines()]
    bad = next((f"step {i} ({lines[i]}): {g['error']}" for i, g in enumerate(got) if "error" in g), None)
    if out.returncode or bad or len(got) != len(lines):
        return bad or f"出力が足りない (code {out.returncode}): {out.stderr.strip()}"
    ids = [x["id"] for x in got[-1]["w"]["execs"]]
    return None if ids == list(range(turns - 64, turns)) else f"残った記録の id が違う: {ids}"


def secret_hidden(runner):
    """実機の出力から、打った秘密が分からないこと。違う字・違う字数・違う打ち方でも、出力が 1 バイトも変わらない。"""
    def keys(*cells):
        return [f"{ev} 0 BOk EndDone Chat Motion TOk RText {c}" for c in cells for ev in ("kbDown", "kbUp")]
    flick = ["kbDown 0 BOk EndDone Chat Motion TOk RText 1", "kbMove 0 BOk EndDone Chat Motion TOk RText 1", "kbUp"]
    hold = ["kbDown 0 BOk EndDone Chat Motion TOk RText 3", "kbHold", "kbSlide 0 BOk EndDone Chat Motion TOk RText -1", "kbUp"]
    typed = [keys(1), keys(15, 2, 5, 12), keys(2, 12) + flick + hold + keys(9, 3, 9),
             keys(15, 15, 1, 2, 7, 7, 11),             # かなで打って変換し、次の候補に決める
             keys(1) + ["kbMove", "kbUp", "kbdAsk"]]   # 最後は、断られる操作
    for end in (["kbdCancel"], keys(11)):
        outs = []
        for t in typed:
            lines = ["init 1", "bootDone", "wifiUp", "settingsOpen", "kbdSetting 0 BOk EndDone Chat Motion TOk RText 5"]
            lines += t + ["wifiDown"] + end + ["settingsClose"]
            out = subprocess.run([runner, "device"], input="\n".join(lines) + "\n", capture_output=True, text=True)
            if out.returncode:
                return f"異常終了 (code {out.returncode}): {out.stderr.strip()}"
            outs.append(out.stdout)
        if len(set(outs)) != 1 or len(outs[0].splitlines()) != 5:   # init・bootDone・wifiUp・settingsOpen・settingsClose の分だけ
            return f"{end[0]}: 出力から打った内容が分かる（行数 {[len(o.splitlines()) for o in outs]}）"
    return None


def main():
    runner, files = sys.argv[1], sys.argv[2:]
    failed = skipped = 0
    # トレースどうしは独立なので、プロセスに分けて並べて再生する（結果は名前の順に出す）
    with concurrent.futures.ProcessPoolExecutor() as pool:
        errs = list(pool.map(replay, [runner] * len(files), files, chunksize=4))
    for f, err in zip(files, errs):
        name = f.replace("\\", "/").split("/")[-1]
        if err == "skip":
            skipped += 1
        elif err:
            failed += 1
            print(f"  FAIL {name}\n    {err}")
        else:
            print(f"  ok   {name}")
    for check in (long_run, secret_hidden):
        err = check(runner)
        if err:
            failed += 1
        print(f"  FAIL {check.__name__}\n    {err}" if err else f"  ok   {check.__name__}")
        files.append(check.__name__)
    print(f"{len(files) - failed - skipped} passed, {failed} failed, {skipped} skipped (no state)")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
