"""mu の測りものを esp-emu（WSL の Linux 版）で動かし、場面ごとの時間と絵の CRC を表にして、baseline.json と比べる。

    python firmware/test/mu_suite/run.py                 # build.ps1 でビルドしたものを、S3（core 1）と S31（core 0 と 1）で
    python firmware/test/mu_suite/run.py --update-baseline   # 今の結果を baseline.json にする（絵を変えたと分かっているとき）
    python firmware/test/mu_suite/run.py --trace         # esp-emu の --trace（タスクごとの CPU 時間、Perfetto で開く）も残す

失敗にするのは、絵の CRC が baseline と違うとき・S31 の core 0（PIE なし）と core 1（PIE あり）で絵が違うとき・場面が描き終わらないとき。
時間は esp-emu の中の時間（実機より 15% ほど速いが、毎回 µs まで同じ）。baseline との差を % で出し、--slower % を超えたら印を付ける。
esp-emu は https://github.com/espressif/esp-emulator（WSL に入れ、MU_SUITE_EMU でパスを変えられる）。
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
EMU = os.environ.get("MU_SUITE_EMU", "~/esp-emu/bin/esp-emu-1.5.0-x86_64-unknown-linux-gnu/esp-emu")
RUNS = [("esp32s3", 1), ("esp32s31", 0), ("esp32s31", 1)]
T0 = time.time()


def say(msg):
    print(f"[{time.time() - T0:6.1f} s] {msg}", flush=True)


def wsl_path(p):
    p = pathlib.Path(p).resolve()
    return f"/mnt/{p.drive[0].lower()}{p.as_posix()[2:]}"


def run(chip, core, trace, timeout):
    build = HERE / f"build_{chip}"
    image = build / "merged_flash.bin"
    if not image.exists():
        sys.exit(f"{image} がない。先に build.ps1 を実行する")
    args = [EMU, "--chip", chip, "--firmware", wsl_path(image), "--console", "uart0", "--exit-on", "MU_SUITE_END",
            "--inject-on", "MU_SUITE_READY", "--inject", f"core {core}\\n", "--log-file", "/tmp/mu_suite_emu.log"]
    out = None
    if trace:
        out = HERE / "results" / f"trace_{chip}_core{core}.json"
        out.parent.mkdir(exist_ok=True)
        args += ["--elf", wsl_path(build / "mu_suite.elf"), "--trace", wsl_path(out)]
    pre = ""
    if chip == "esp32s31":   # S31 の ROM は eFuse の版（v2.1）を見る。esp-emu は終わるときに eFuse を書き戻すので毎回作る
        pre = ("python3 -c \"b = bytearray(348); b[0x50:0x52] = bytes([2, 1]); open('/tmp/mu_suite_efuse.bin', 'wb').write(b)\" && ")
        args += ["--efuse", "/tmp/mu_suite_efuse.bin"]
    cmd = pre + "timeout {} {}".format(timeout, " ".join(f"'{a}'" if " " in a else a for a in args))
    t = time.time()
    p = subprocess.run(["wsl", "-d", "Ubuntu", "--", "bash", "-lc", cmd], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                       encoding="utf-8", errors="replace")
    scenes, done = [], None
    for line in p.stdout.splitlines():
        if line.startswith("MU_SUITE {"):
            scenes.append(json.loads(line[len("MU_SUITE "):]))
        elif line.startswith("MU_SUITE_DONE {"):
            done = json.loads(line[len("MU_SUITE_DONE "):])
    if out and out.exists():   # 標本の PC を関数ごとに足す（待っている間の esp_cpu_wait_for_intr は除く）
        hist = next(e for e in json.loads(out.read_text()) if e.get("name") == "esp_emu_pc_histogram")["args"]["samples"]
        by_fn = {}
        for x in hist:
            if x.get("fn") != "esp_cpu_wait_for_intr":
                by_fn[x.get("fn", x["pc"])] = by_fn.get(x.get("fn", x["pc"]), 0) + x["n"]
        busy = sum(by_fn.values()) or 1
        top = sorted(by_fn.items(), key=lambda kv: -kv[1])[:8]
        print(f"  重い関数（動いていた時間の %）: " + "、".join(f"{fn} {n * 100 / busy:.1f}" for fn, n in top))
    say(f"{chip} core {core}: {len(scenes)} 場面、{'終わった' if done else '終わらなかった'}（{time.time() - t:.0f} s）")
    if not done:
        print("\n".join(p.stdout.splitlines()[-15:]) + p.stderr[-800:])
    return scenes, done


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--update-baseline", action="store_true")
    ap.add_argument("--trace", action="store_true")
    ap.add_argument("--slower", type=float, default=2.0, help="baseline よりこの %% 以上遅ければ印を付ける（esp-emu の時間は毎回 µs まで同じ）")
    ap.add_argument("--timeout", type=int, default=300, help="1 回の esp-emu の上限（秒）")
    a = ap.parse_args()
    base_path = HERE / "baseline.json"
    base = json.loads(base_path.read_text(encoding="utf-8")) if base_path.exists() else {}
    result, bad = {}, []
    for chip, core in RUNS:
        say(f"{chip} core {core}: esp-emu を動かす")
        scenes, done = run(chip, core, a.trace, a.timeout)
        key = f"{chip}/core{core}"
        result[key] = {"scenes": {s["scene"]: s for s in scenes}, "done": done}
        if not done:
            bad.append(f"{key}: 終わらなかった")
    print(f"\n{'run':18} {'scene':16} {'frames':>6} {'first':>8} {'avg':>8} {'min':>8} {'max':>8} {'render':>8}  crc       vs baseline")
    for key, r in result.items():
        b = base.get(key, {}).get("scenes", {})
        for name, s in r["scenes"].items():
            note = ""
            if not s["ok"]:
                bad.append(f"{key} {name}: 描き終わらなかった")
                note += " 描き終わらない"
            if name in b:
                d = (s["avg_us"] - b[name]["avg_us"]) * 100 / max(b[name]["avg_us"], 1)
                note += f" {d:+.1f}%" + (" ← 遅い" if d > a.slower else "")
                if s["crc"] != b[name]["crc"]:
                    bad.append(f"{key} {name}: 絵が baseline と違う（{b[name]['crc']} → {s['crc']}）")
                    note += " 絵が違う"
            else:
                note += " （baseline なし）"
            print(f"{key:18} {name:16} {s['frames']:6} {s['first_us']:8} {s['avg_us']:8} {s['min_us']:8} {s['max_us']:8} "
                  f"{s['render_avg_us']:8}  {s['crc']} {note}")
        if r["done"]:
            d = r["done"]
            print(f"{key:18} メモリ: 内蔵 {d['internal_free_before_mu']} → {d['internal_free']} B（最少 {d['internal_min']}）、"
                  f"PSRAM 空き {d['psram_free']} B、mu のスタックの余り {d['mu_stack_free']} B、字 {d['glyphs']} 個 {d['glyph_bytes']} B")
    s0, s1 = result.get("esp32s31/core0", {}).get("scenes", {}), result.get("esp32s31/core1", {}).get("scenes", {})
    for name in s0.keys() & s1.keys():
        if s0[name]["crc"] != s1[name]["crc"]:
            bad.append(f"esp32s31 {name}: core 0（PIE なし）と core 1（PIE）で絵が違う")
    (HERE / "results").mkdir(exist_ok=True)
    (HERE / "results" / "latest.json").write_text(json.dumps(result, ensure_ascii=False, indent=1), encoding="utf-8")
    if a.update_baseline and all(r["done"] for r in result.values()):
        base_path.write_text(json.dumps(result, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        say("baseline.json を書き換えた")
        bad = [x for x in bad if "baseline と違う" not in x]
    print("\n" + ("\n".join("NG " + x for x in bad) if bad else "OK"))
    say("done")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
