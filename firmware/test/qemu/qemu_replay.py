#!/usr/bin/env python3
"""Quint のトレースを、QEMU（ESP32-S3）で動くファーム（next/）に UART で流して確かめる。

使い方:
    python qemu_replay.py <qemu-system-xtensa> <flash.bin> <trace.itf.json>...

PC の再生（test/host/replay.py）と同じ比べ方をしたうえで、もう 1 つ確かめる:
  ファームが資源と首・LED・表情を実際に切り替えたこと。
  ファームは切り替えるたびに "dev: <名前>=<値>" をログに出す。それを積み上げた結果が、
  直後に出た状態の w.res と obs（持ち主）にいつも一致していなければならない。
  画面も同じで、"ui: guide=<ページ>" が、初期設定の入力待ちのときは w.guide、それ以外は none でなければならない。
  エージェントの様子は、"dev: mood=<様子>" が obs.mood と、服装は "dev: outfit=<服>" が w.outfit と一致しなければならない。
  3D の顔は、Avatar 画面で、起きていて、セントリーモードでもなく、キーボードもログも開いていないときだけ "ui: avatar=1" になる。
"""
import json
import os
import pathlib
import re
import socket
import struct
import subprocess
import sys
import time
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "host"))
import replay  # noqa: E402

RES = ["wakenet", "tracker", "idleMotion", "beat", "realtime", "tts", "stt", "display", "camera"]
OWNERS = ["head", "led", "face"]
DEV = re.compile(r"(?:dev|ui): (\w+)=(\w+)")


class Uart:
    def __init__(self, qemu, flash):
        # 口は空いている所を OS に選ばせる。決め打ちだと、同時に回した別のテストの QEMU とつながってしまう
        with socket.socket() as a, socket.socket() as b:
            a.bind(("127.0.0.1", 0))
            b.bind(("127.0.0.1", 0))
            port, mon = a.getsockname()[1], b.getsockname()[1]
        # 仮想液晶は、QEMU が画面を更新するまで次の描き込みを待つ。画面なし（-nographic）だと永久に待つので、
        # SDL の画面を「表示先なし」（SDL_VIDEODRIVER=dummy）で持たせる。窓は出ない
        self.proc = subprocess.Popen(
            [qemu, "-display", "sdl", "-machine", "esp32s3", "-m", "8M",   # PSRAM は CoreS3 と同じ 8 MB
             "-monitor", f"tcp:127.0.0.1:{mon},server=on,wait=off",
             "-drive", f"file={flash},if=mtd,format=raw",
             "-serial", f"tcp:127.0.0.1:{port},server=on,wait=on"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, env=os.environ | {"SDL_VIDEODRIVER": "dummy"})
        for _ in range(100):
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=30)
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise SystemExit("QEMU の UART につながらない: " + self.proc.stderr.read().decode(errors="replace"))
        self.monitor = socket.create_connection(("127.0.0.1", mon), timeout=30)
        self.buf = b""
        self.log = []                      # 起きなかったときに見せるため
        self.dev = {k: "0" for k in RES} | {k: "NoOwner" for k in OWNERS} | {"guide": "none", "avatar": "0", "mood": "Calm", "outfit": "Bare"}

    def readline(self):
        while b"\n" not in self.buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise SystemExit("QEMU が UART を閉じた:\n" + "\n".join(self.log[-30:]))
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        line = line.decode(errors="replace").strip()
        self.log.append(line)
        for k, v in DEV.findall(line):     # 起動中（SC_READY の前）の切り替えも積み上げる
            self.dev[k] = v
        return line

    def wait_ready(self):
        while self.readline() != "SC_READY":
            pass

    def send(self, text):
        """1 行送り、JSON の行が返るまで読む（途中の dev: の行は readline が積み上げる）。"""
        self.sock.sendall(text.encode() + b"\n")
        while True:
            line = self.readline()
            if line.startswith("{"):
                return json.loads(line)

    def screenshot(self, png):
        """QEMU の画面（仮想液晶）を PNG で保存する。"""
        ppm = png.with_suffix(".ppm")
        self.monitor.sendall(f"screendump {ppm.as_posix()}\n".encode())
        for _ in range(50):
            time.sleep(0.2)
            if ppm.exists() and ppm.stat().st_size > 0:
                break
        time.sleep(0.3)
        _, w, h, _, px = ppm.read_bytes().split(maxsplit=4)
        w, h = int(w), int(h)
        raw = b"".join(b"\x00" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))

        def chunk(t, d):
            return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        png.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                        + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
        ppm.unlink()

    def close(self):
        self.monitor.close()
        self.sock.close()
        self.proc.kill()


def owner(o):
    return o if isinstance(o, str) else o["Owner"]


def check_devices(dev, got):
    if "error" in got:
        return None
    w = got["w"]
    want = {k: "1" if w["res"][k] else "0" for k in RES} | {k: owner(got["obs"][k]) for k in OWNERS}
    want["guide"] = str(w["guide"]) if (w["screen"] == "Onboarding" and w["onboard"] == "OForm") else "none"
    want["mood"] = got["obs"]["mood"]
    want["outfit"] = w["outfit"]
    want["avatar"] = "1" if w["screen"] == "Avatar" and w["mode"] != "Sentry" and not w["asleep"] and w["kbd"] == "KOff" and w["log"] == "LOff" else "0"
    bad = {k: (want[k], dev[k]) for k in want if dev[k] != want[k]}
    return None if not bad else "ファームの切り替えが状態と違う（状態, 実際）: " + json.dumps(bad, ensure_ascii=False)


def run(uart, path):
    states, lines = replay.load(path)
    got = []
    for i, line in enumerate(lines):
        got.append(uart.send(line))
        err = check_devices(uart.dev, got[-1])
        if err:
            return f"step {i} ({line}): {err}"
    return replay.compare(states, lines, got)


def main():
    qemu, flash, files = sys.argv[1], sys.argv[2], sys.argv[3:]
    uart = Uart(qemu, flash)
    try:
        uart.wait_ready()
        failed = 0
        files = [f for f in files if replay.has_state(f)]   # assert だけのテスト（表の決まりの検査）は状態がない
        for f in files:
            err = run(uart, f)
            name = f.replace("\\", "/").split("/")[-1]
            if err:
                failed += 1
                print(f"  FAIL {name}\n    {err}")
            else:
                print(f"  ok   {name}")
        print(f"qemu: {len(files) - failed} passed, {failed} failed")
        shots = os.environ.get("QEMU_SHOTS")   # 目で確かめる用に、初期設定の手順の各ページと、設定・キーボードの画面を撮る
        if shots:
            out = pathlib.Path(shots)
            out.mkdir(parents=True, exist_ok=True)
            uart.send("init 0")
            uart.send("bootDone")
            for page in range(1, 8):
                time.sleep(2.5)                # 描き終わるのを待つ（描くのは、イベントが 1 秒届かなくなってから）
                uart.screenshot(out / f"guide_{page}.png")
                uart.send("guideNext")
            arg = " 0 BOk EndDone Chat Motion TOk RText "
            keys = [f"{ev}{arg}{c}" for c in (1, 2, 12, 3, 4, 15, 4, 5) for ev in ("kbDown", "kbUp")]
            for name, lines in [
                ("settings", ["init 1", "bootDone", "settingsOpen"]),
                ("secret", ["kbdSetting" + arg + "5"] + keys),
                ("plain", ["kbdCancel", "kbdSetting" + arg + "0"] + keys + ["kbDown" + arg + "3", "kbHold", "kbSlide" + arg + "-2"]),
                ("field", ["kbUp", "kbdCancel", "settingsClose", "touch"]),
                ("ask", ["kbdAsk"] + keys[:4] + ["kbDown" + arg + "0", "kbMove" + arg + "1"]),
                ("conv", ["kbUp"] + ["kbDown" + arg + "7", "kbUp"] * 2),
                ("okuri", ["kbDown" + arg + "3", "kbUp", "kbDown" + arg + "7", "kbMove" + arg + "2", "kbUp"]),
                ("draft", ["kbdCancel"]),
                ("mark", ["kbdCancel"]),
                ("bubble", ["bubbleShow" + arg + "2"]),
                ("bubble_last", ["touch"]),
                ("log", ["touch", "logOpen"]),
                ("log_all", ["logSwitch"]),
                ("log_back", ["logScroll" + arg + "1"]),
                ("outfit", ["logClose", "settingsOpen", "outfitNext"]),
                ("hacker", ["settingsClose"]),
            ]:
                for line in lines:
                    if "error" in uart.send(line):
                        raise SystemExit(f"画面を撮る途中で断られた: {line}")
                time.sleep(4)                  # 秘密の最後の 1 字が隠れるのも待つ
                uart.screenshot(out / f"{name}.png")
            print(f"画面: {out}")
    finally:
        uart.close()
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
