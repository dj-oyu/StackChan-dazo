# test/clock の出力を読み、命令ごとの時間にまとめる。経過秒数と、今何をしているかを出す。
#   python firmware/test/clock/run.py esp32s3 COM9      # 次の「CLK start」から「CLK end」までを読み、results/<chip>.txt に保存してまとめる
#   python firmware/test/clock/run.py esp32s3 --file results/esp32s3.txt   # 保存した出力をまとめ直す
# まとめ: 関数ごとの時間の割合と、重い関数の中の命令ごとのクロック（1 枚あたり）。番地の命令は ELF を objdump で読む
import argparse, bisect, glob, os, re, subprocess, sys, time
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
T0 = time.time()
def say(m): print(f"[{time.time() - T0:5.1f} s] {m}", flush=True)

def capture(port, reset, out, limit):
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.5
    s.dtr = s.rts = False
    s.open()
    say(f"reading {port}; waiting for the next 'CLK start' (the board repeats the whole run)")
    lines, buf, end, on = [], b"", time.time() + limit, False
    with open(out, "w", encoding="utf-8") as f:
        while time.time() < end:
            buf += s.read(4096)
            *done, buf = buf.split(b"\n")
            for raw in done:
                l = raw.decode("utf-8", "replace").rstrip()
                on = on or l.startswith("CLK start")
                if not on: continue
                f.write(l + "\n")
                if l.startswith("CLK") and not l.startswith("CLK pc"):
                    say(l)
                elif re.search(r"panic|Guru|abort|rst:", l):
                    say("!! " + l)
                lines.append(l)
                if l == "CLK end":
                    return lines
    sys.exit(f"no 'CLK end' within {limit} s (saved {out})")

BUILD = {}
def objdump(chip):
    tool = "riscv32-esp-elf-objdump.exe" if chip == "esp32s31" else "xtensa-esp32s3-elf-objdump.exe"
    exe = sorted(glob.glob(f"C:/Espressif/tools/*/esp-*/*/bin/{tool}"))[-1]
    elf = os.path.join(BUILD.get("dir") or os.path.join(HERE, f"build_{chip}"), "clock.elf")
    txt = subprocess.run([exe, "-d", "-C", "--no-show-raw-insn", elf], capture_output=True, text=True).stdout
    funcs, insns, cur = [], {}, None   # funcs: (開始番地, 名前)。insns: 番地 → (関数, 命令の文字)
    for l in txt.splitlines():
        m = re.match(r"^([0-9a-f]{8}) <(.+)>:$", l)
        if m:
            cur = m.group(2); funcs.append((int(m.group(1), 16), cur)); continue
        m = re.match(r"^\s*([0-9a-f]{7,8}):\s+(.*)$", l)
        if m and cur:
            insns[int(m.group(1), 16)] = (cur, m.group(2).strip())
    # ROM の関数（memcpy など）は、ROM の ELF の名前だけを足す
    rom = sorted(glob.glob(f"C:/Espressif/tools/esp-rom-elfs/*/{chip}_rev0_rom.elf"))
    if rom:
        nm = exe.replace("objdump", "nm")
        for l in subprocess.run([nm, "-n", rom[-1]], capture_output=True, text=True).stdout.splitlines():
            m = re.match(r"^([0-9a-f]{8}) [tTwW] (\S+)$", l)
            if m: funcs.append((int(m.group(1), 16), "rom:" + m.group(2)))
    funcs.sort()
    return funcs, insns

def report(chip, lines, top_funcs, top_insns, show):
    funcs, insns = objdump(chip)
    starts = [a for a, _ in funcs]
    scene, pcs, info = None, {}, {}
    for l in lines:
        m = re.match(r"CLK samples (\S+) (\d+) other (\d+) frames (\d+) cycles (\d+)", l)
        if m:
            scene = m.group(1); pcs[scene] = defaultdict(int); info[scene] = tuple(int(x) for x in m.groups()[1:]); continue
        m = re.match(r"CLK pc ([0-9a-f]+) (\d+)", l)
        if m and scene:
            pcs[scene][int(m.group(1), 16)] += int(m.group(2))
    for sc, d in pcs.items():
        n, other, frames, cycles = info[sc]
        per = cycles / frames / n   # 1 標本 = 1 枚あたりこのクロック
        print(f"\n=== {sc}: {n} samples over {frames} frames, {cycles / frames:,.0f} cycles per frame (update + draw) ===")
        byf = defaultdict(int)
        for pc, c in d.items():
            i = bisect.bisect_right(starts, pc) - 1
            byf[funcs[i][1] if i >= 0 else "?"] += c
        for f, c in sorted(byf.items(), key=lambda x: -x[1])[:top_funcs]:
            print(f"  {100 * c / n:5.1f}%  {c * per:10,.0f} cyc/frame  {f[:90]}")
        print(f"  -- hottest instructions (cycles per frame; the sample lands on the instruction about to run, so a stall shows on it or the one after)")
        for pc, c in sorted(d.items(), key=lambda x: -x[1])[:top_insns]:
            fn, ins = insns.get(pc, ("?", "?"))
            print(f"  {pc:08x} {c * per:9,.0f}  {100 * c / n:4.1f}%  {ins:44s} {fn[:50]}")
        if show:   # 名前が合う関数の全部の命令と、1 枚あたりのクロック
            for pc in sorted(insns):
                fn, ins = insns[pc]
                if re.search(show, fn):
                    c = d.get(pc, 0)
                    print(f"  {pc:08x} {c * per:9,.0f} {'#' * min(60, int(c * per / 2000)):60s} {ins[:70]}")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("chip", choices=["esp32s3", "esp32s31"])
    ap.add_argument("port", nargs="?")
    ap.add_argument("--file")
    ap.add_argument("--build", help="ELF のあるビルドの場所（既定は build_<chip>）")
    ap.add_argument("--save", help="出力の保存先（既定は results/<chip>.txt）")
    ap.add_argument("--limit", type=float, default=300)
    ap.add_argument("--funcs", type=int, default=15)
    ap.add_argument("--insns", type=int, default=60)
    ap.add_argument("--show", help="この正規表現に合う関数の全部の命令を、クロックつきで出す")
    a = ap.parse_args()
    BUILD["dir"] = a.build
    if a.file:
        lines = open(a.file, encoding="utf-8").read().splitlines()
    else:
        os.makedirs(os.path.join(HERE, "results"), exist_ok=True)
        lines = capture(a.port, False, a.save or os.path.join(HERE, "results", f"{a.chip}.txt"), a.limit)
    report(a.chip, lines, a.funcs, a.insns, a.show)
    say("done")

main()
