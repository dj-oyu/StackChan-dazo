#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pyserial>=3.5", "pillow>=10", "numpy>=1.26"]
# ///
"""StackChan が送る絵（components/draw）を、PC の窓に出す。UART のケーブルの代わりに、Guition へ中継もする。

  uv run svg_bridge.py COM9                       # 窓に出す
  uv run svg_bridge.py COM9 --to COM5             # Guition（COM5）へ中継し、窓にも出す
  uv run svg_bridge.py COM9 --draw x.json         # つながったら robot_draw の引数を送って試す（1 行にして 16000 バイトまで）
  uv run svg_bridge.py COM9 --draw slides_example.json   # 同じく robot_slides の引数。読み上げに合わせてめくる
  uv run svg_bridge.py COM9 --draw doc_example.json   # robot_doc の引数。窓か Guition を触るとめくれる
  uv run svg_bridge.py COM9 --draw x.json --look y.jpg   # 本体に画面の写真も取らせ、通った写真を保存する
  uv run svg_bridge.py COM9 --to COM5 --line "ask 短い曲を作って"   # つながったら、本体の口に 1 行送る
  uv run svg_bridge.py COM9 --shot x.png --seconds 8   # 窓を出さず、8 秒後の絵を保存して終わる

本体の設定画面の「カメラ」を押すと、本体が H.264 を 0x43 のパケットで出す。--to があれば Guition へ流す（Streamer。docs/video-stream.md）。

描くのは agent/svg の renderer（Guition と同じコード）を zig でビルドしたもの。送られてくるバイナリーの形は components/draw/include/draw.h。
"""
import argparse, base64, ctypes, io, json, pathlib, random, re, struct, subprocess, sys, threading, time, zlib
import numpy as np
import serial
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
W, H = 800, 480
SCENE, XFORM, COMMIT, COMMAND, MUSIC, STREAM, SPEECH = 1, 2, 4, 0x40, 0x41, 0x43, 0x44
MAGIC = struct.pack("<I", 0x53564732)
SHIM = """
#include "renderer.h"
static svg_renderer_ctx_t r; static uint16_t fb[800 * 480]; static uint8_t a[IR_MAX_BUFFER_BYTES], b[IR_MAX_BUFFER_BYTES], blur[4 << 20];
__declspec(dllexport) void start(void) { svg_renderer_init(&r, fb, 800, 480); svg_renderer_attach_ir_buffers(&r, a, b, sizeof a); svg_renderer_set_antialias(&r, true); svg_renderer_set_filter_memory(&r, blur, sizeof blur, 0); }
__declspec(dllexport) int apply(const uint8_t *p, size_t n) { return svg_renderer_apply_packet(&r, p, n); }
__declspec(dllexport) const uint16_t *draw(void) { svg_renderer_render_active(&r, 0); return fb; }
__declspec(dllexport) size_t pick(int x, int y, uint16_t *ids, size_t cap) { return svg_renderer_pick(&r, x, y, 12, ids, cap); }
"""


def renderer():
    out = HERE / "svg" / "build"
    out.mkdir(exist_ok=True)
    (out / "shim.c").write_text(SHIM)
    v = HERE / "svg"
    dll = out / "svg_view.dll"
    subprocess.run(["zig", "cc", "-shared", "-O2", "-DSVG_RENDER_MAX_PATH_NODES=64u", f"-I{v/'renderer'}", f"-I{v/'protocol'}", str(out / "shim.c"),
                    str(v / "renderer/renderer.c"), str(v / "renderer/renderer_pie.c"), str(v / "renderer/renderer_fx.c"), str(v / "protocol/ir_framing.c"), "-o", str(dll)], check=True)
    lib = ctypes.CDLL(str(dll))
    lib.apply.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
    lib.draw.restype = ctypes.POINTER(ctypes.c_uint16)
    lib.pick.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.POINTER(ctypes.c_uint16), ctypes.c_size_t]
    lib.pick.restype = ctypes.c_size_t
    lib.start()
    return lib


def open_port(name):   # DTR と RTS を動かすと ESP32 が再起動するので、下げたまま開く
    s = serial.Serial(None, 115200, timeout=0.2, write_timeout=2)
    s.port, s.dtr, s.rts = name, False, False
    s.open()
    return s


def uncobs(b):
    out, i = bytearray(), 0
    while i < len(b):
        code = b[i]
        if not code or i + code > len(b):
            return b""
        out += b[i + 1:i + code]
        i += code
        if code < 255 and i < len(b):
            out.append(0)
    return bytes(out)


def packet(frame):   # 0 と 0 の間のバイト列から、パケットと、そのままの形を取り出す。壊れていれば None
    for f in (frame, frame.replace(b"\r\n", b"\n")):   # 本体の USB の口は、\n の前に \r を 1 つ足す
        p = uncobs(f)
        if len(p) >= 16 and len(p) == 16 + struct.unpack_from("<I", p, 8)[0] and zlib.crc32(p[:12] + bytes(4) + p[16:]) == struct.unpack_from("<I", p, 12)[0]:
            return p, f
    return None


def framed(b):   # パケットの頭か（まだ途中でも）。頭の 1 バイトが \n だと、その前にも \r が足されている（通し番号が 256 以上の動き）
    b = b[1:] if b[:2] == b"\r\n" else b
    return b[1:5] == MAGIC[:max(0, len(b) - 1)]


def split(buf):   # 届いた分を、(パケットの形, 文字の行) の並びと、まだ途中の残りに分ける。ログの文字は 0 で区切られずに混ざる
    out = []
    *whole, buf = buf.split(b"\0")
    for part in whole:
        if len(part) > 5 and framed(part):
            out.append((part, None))
        else:
            out += [(None, ln) for ln in part.split(b"\n") if ln.strip()]
    if b"\n" in buf and not framed(buf):
        text, buf = buf.rsplit(b"\n", 1)
        out += [(None, ln) for ln in text.split(b"\n") if ln.strip()]
    return [(f, ln and ln.decode("utf-8", "replace").strip()) for f, ln in out], buf


class Bridge:
    def __init__(self, args):
        self.lib, self.lock, self.sending = renderer(), threading.Lock(), threading.Lock()
        self.chan = open_port(args.port)
        self.gui = open_port(args.to) if args.to else None
        self.draw = json.dumps(json.loads(pathlib.Path(args.draw).read_text(encoding="utf-8")), ensure_ascii=False, separators=(",", ":")) if args.draw else None
        if self.draw and len(self.draw.encode()) > 16000:
            sys.exit("--draw の中身が長すぎる（16000 バイトまで）")
        self.scene = self.shown = 0
        self.size = (W, H)   # 画面の大きさ。中継のときは Guition が名乗ったもの
        self.linked, self.line, self.speaker = False, args.line, ""
        self.look, self.photo, self.parts, self.sheeting = args.look, "", {}, False
        self.good = self.bad = self.moves = 0
        self.song = None   # 鳴らしている曲の番号と様子
        self.stream = Streamer(self)
        self.t0 = time.time()
        threading.Thread(target=self.from_chan, daemon=True).start()
        if self.gui:
            threading.Thread(target=self.from_gui, daemon=True).start()
        else:
            threading.Thread(target=self.beat, daemon=True).start()

    def touch(self, x0, y0, x1, y1):   # PC の窓: 横に 60 以上ずらせばフリック、動かさなければ触った所の部品（Guition と同じ）
        dx, dy = x1 - x0, y1 - y0
        if abs(dx) >= 60 and abs(dx) > 2 * abs(dy):
            line = f"svgflick {1 if dx < 0 else -1}"
        elif abs(dx) < 60 and abs(dy) < 60:
            ids = (ctypes.c_uint16 * 16)()
            with self.lock:
                n = self.lib.pick(x0, y0, ids, 16)
            line = " ".join([f"svgpick {self.shown}"] + [str(ids[i]) for i in range(min(n, 16))])
        else:
            return
        self.say("窓:", line)
        with self.sending:
            self.chan.write(f"{line}\n".encode())

    def say(self, *a):
        print(f"[{time.time() - self.t0:6.1f} 秒]", *a, flush=True)

    def link(self, shown):
        with self.sending:
            self.chan.write(f"svglink {shown} {self.size[0]} {self.size[1]}{self.speaker}\n".encode())
        if self.draw and not self.linked:
            threading.Timer(1, self.send_draw).start()   # 本体が「つながった」と分かってから送る
        if self.line and not self.linked:
            threading.Timer(2, self.send_line).start()
        self.linked = True

    def send_line(self):
        with self.sending:
            self.chan.write(f"{self.line}\n".encode())

    def poll_look(self):   # 本体は、聞かれるたびに少しずつ進む
        if not self.look:
            return
        with self.sending:
            self.chan.write(b"drawshot\n")
        threading.Timer(0.5, self.poll_look).start()

    def part(self, line):   # 画面の写真の一部を StackChan へ
        with self.sending:
            self.chan.write(f"{line}\n".encode())
        _, at, total, crc, text = line.split(" ")
        self.parts[int(at)] = text
        whole = "".join(self.parts[k] for k in sorted(self.parts)) if int(at) + len(text) == int(total) else ""
        if whole and zlib.crc32(whole.encode()) == int(crc):
            self.say(f"画面の写真が通った（{total} 字）")
            if self.look:
                pathlib.Path(self.look).write_bytes(base64.b64decode(whole))
                self.look = None

    def sheet(self, times):   # 動く絵は、4 つの瞬間を半分の大きさで 1 枚に並べる
        start, out = time.time(), Image.new("RGB", (W, H))
        for i, t in enumerate(times):
            time.sleep(max(0, start + t - time.time()))
            out.paste(self.image().resize((W // 2, H // 2), Image.BOX), (i % 2 * W // 2, i // 2 * H // 2))
        self.shot(0, out)
        self.sheeting = False

    def shot(self, at, picture=None):   # 中継しないときの写真は、PC の窓の絵
        if at == 0:
            jpeg = io.BytesIO()
            (picture or self.image()).save(jpeg, "JPEG", quality=60)
            self.photo = base64.b64encode(jpeg.getvalue()).decode()
        self.part(f"svgshot {at} {len(self.photo)} {zlib.crc32(self.photo.encode())} {self.photo[at:at + 440]}")

    def beat(self):   # 中継しないときは、PC の窓が相手の代わり
        while True:
            self.link(self.shown)
            time.sleep(1)

    def from_gui(self):   # Guition が映している絵の番号を、StackChan へ返す
        was = None
        for line in self.lines(self.gui):
            if m := re.search(r"svglink (\d+) (\d+) (\d+)((?: [a-z]+)*)", line):
                self.size, self.speaker = (int(m[2]), int(m[3])), m[4]   # 曲を鳴らせるか、文を話せるか
                self.link(int(m[1]))
                if m[1] != was:
                    self.say(f"Guition が映している絵: {m[1]}（画面は {m[2]}×{m[3]}）")
                was = m[1]
            elif m := re.search(r"svgshot \d+ \d+ \d+ \S*$", line):
                self.part(m[0])
            elif m := re.search(r"(svgpick[ \d]*|svgflick -?\d+)$", line):   # 触った部品とフリックは、そのまま本体へ
                self.say("Guition:", m[1])
                with self.sending:
                    self.chan.write(f"{m[1]}\n".encode())
            elif m := re.search(r"svgstream (\d+) (\d+) (\d+) (\d+)$", line):   # 映像がどこまで届き、何枚出たか
                self.stream.report(*map(int, m.groups()))
            elif m := re.search(r"svgspeech \d+ \d \d+$", line):   # 文を受け取ったか、話し終えたか
                self.say("Guition:", m[0])
                with self.sending:
                    self.chan.write(f"{m[0]}\n".encode())
            elif m := re.search(r"svgmusic \d+ \d+ \d+ \d+$", line):   # 曲がどこまで届き、どこまで鳴ったか
                with self.sending:
                    self.chan.write(f"{m[0]}\n".encode())
                state = m[0].split()[1::2]
                if state != self.song:
                    self.say("Guition:", m[0])
                self.song = state
            elif "svg" in line:
                self.say("Guition:", line)

    @staticmethod
    def lines(port):
        buf = b""
        while True:
            buf += port.read(max(1, port.in_waiting))
            *whole, buf = buf.split(b"\n")
            for ln in whole:
                yield ln.decode("utf-8", "replace").strip()

    def command(self, text, frame):   # {"hit":…} と {"shot":…}
        if text == '{"stream":0}':   # 本体のボタンで止めた
            self.stream.stop()
            return
        if self.gui:
            if '"shot":0' in text:
                self.parts = {}
            self.relay(frame)
        elif m := re.fullmatch(r'\{"shot":(\d+)(,"at":\[([\d,]+)\])?\}', text):
            if int(m[1]) == 0:
                self.parts = {}
            if not m[3]:
                self.shot(int(m[1]))
            elif not self.sheeting:
                self.sheeting = True
                threading.Thread(target=self.sheet, args=([int(t) / 1000 for t in m[3].split(",")],), daemon=True).start()

    def from_chan(self):
        buf = b""
        while True:
            got, buf = split(buf + self.chan.read(max(1, self.chan.in_waiting)))
            for frame, line in got:
                if frame:
                    self.take(frame)
                elif re.search("draw|music|tts|曲|\"reply\"", line) and "svglink" not in line:
                    self.say("StackChan:", line)

    def relay(self, frame):   # そのままの形で Guition へ
        if not self.gui:
            return
        try:
            self.gui.write(b"\0" + frame + b"\0")
        except serial.SerialTimeoutException:
            self.say("Guition が受け取らない。Guition で Drawing の画面を開く")

    def take(self, frame):
        pkt, frame = packet(frame) or (b"", frame)
        if pkt and pkt[5] == COMMAND:
            self.command(pkt[16:].decode(), frame)
            return
        if pkt and pkt[5] == STREAM:
            self.stream.take(pkt[16:])
            return
        if pkt and pkt[5] in (MUSIC, SPEECH):   # 曲と話す文は、窓では鳴らさない
            self.relay(frame)
            return
        with self.lock:
            ok = pkt and self.lib.apply(pkt, len(pkt))
        if not ok:
            self.bad += 1
            self.say("壊れたパケットを捨てた")
            return
        self.good += 1
        self.relay(frame)
        kind, (crc,) = pkt[5], struct.unpack_from("<I", pkt, 12)
        if kind == SCENE:
            self.scene = crc
            self.say(f"絵が届いた: 番号 {crc}、{len(pkt)} バイト")
        elif kind == COMMIT:
            self.shown = self.scene
        elif kind == XFORM:
            self.moves += 1

    def send_draw(self):
        data, self.draw = f"draw {self.draw}\n".encode(), None
        with self.sending:   # 本体が受けた字をためる所は 1024 バイトなので、小分けにして送る
            for i in range(0, len(data), 512):
                self.chan.write(data[i:i + 512])
                time.sleep(0.1)
        if b'"pages"' in data:   # スライドなら、話す文を読み上げさせて、めくるところを見る
            threading.Timer(2, lambda: self.chan.write(b"say slides\n")).start()
        threading.Timer(0.5, self.poll_look).start()

    def image(self):
        with self.lock:
            px = np.ctypeslib.as_array(self.lib.draw(), (H, W)).copy().astype(np.uint32)
        r, g, b = px >> 11, px >> 5 & 63, px & 31
        return Image.fromarray(np.dstack([r * 255 // 31, g * 255 // 63, b * 255 // 31]).astype(np.uint8))


def frame_of(kind, payload):   # パケットを COBS にして、前後を 0 で区切る（drawing.cpp の frame_other と同じ）
    head = struct.pack("<IBBHI", 0x53564732, 7, kind, 0, len(payload))
    raw = head + struct.pack("<I", zlib.crc32(head + bytes(4) + payload)) + payload
    out = bytearray(1)
    for block in raw.split(b"\0"):
        while len(block) >= 254:
            out += b"\xff" + block[:254]
            block = block[254:]
        out += bytes([len(block) + 1]) + block
    return bytes(out) + b"\0"


class Streamer:
    """本体の映像（0x43 のかけら）をフレームに戻し、Guition へ送り直す。Guition が追いつかなければ、フレームごと捨てて次のキーフレームから。
    Guition に届くバイト列は、いつもフレームの切れ目がそろっている（docs/video-stream.md）。"""
    AHEAD, PART, STUCK, LAG = 12 << 10, 1024, 0.6, 24 << 10   # 先送り / かけら / 進まなければ送り直す秒 / これより溜まれば捨てる
    RATE = 100 << 10   # 送る速さ（バイト/秒）。速すぎると Guition の受け口があふれて、かけらが欠ける

    def __init__(self, br):
        self.br, self.lock = br, threading.Condition()
        self.src = self.src_at = None   # 本体のストリームの番号と、次に来るはずの位置
        self.buf, self.need_key = b"", True
        self.out = bytearray()   # Guition へ送るバイト列（まだ受け取られていない分から）
        self.id = self.base = self.sent = self.have = 0   # Guition へのストリームの番号、out の頭の位置、送った所、受け取られた所
        self.moved, self.ended, self.frames, self.dropped = 0.0, None, 0, 0
        threading.Thread(target=self.pump, daemon=True).start()

    def take(self, payload):   # 本体から 1 かけら
        if len(payload) < 8 or not self.br.gui:
            return
        src, at = struct.unpack_from("<II", payload)
        with self.lock:
            if src == self.ended:   # Guition が触られて終わったストリーム。ボタンが押し直されるまで流さない
                return
            if src != self.src:
                self.begin(src)
            if at != self.src_at:   # 欠けた。次のフレームの頭を探し、キーフレームから
                self.buf, self.need_key = b"", True
            self.src_at = at + len(payload) - 8
            self.buf += payload[8:]
            self.split()

    def begin(self, src):
        self.src, self.src_at, self.buf, self.need_key = src, None, b"", True
        self.id = random.randrange(1, 0xFFFFFFFF)
        self.out, self.base, self.sent, self.have, self.moved, self.frames, self.dropped = bytearray(), 0, 0, 0, time.time(), 0, 0
        self.br.say(f"映像を流し始めた（Guition への番号 {self.id}）")

    def split(self):   # buf からフレームを取り出す
        while True:
            if len(self.buf) >= 1 and self.buf[0] != 0x56 or len(self.buf) >= 12 and self.buf[8:12] not in (b"\0\0\0\1",) and self.buf[8:11] != b"\0\0\1":
                i = self.buf.find(b"V", 1)   # 頭が合わない。次の候補まで捨てる
                self.buf, self.need_key = (self.buf[i:] if i > 0 else b""), True
                continue
            if len(self.buf) < 8:
                return
            n = struct.unpack_from("<I", self.buf, 4)[0]
            if len(self.buf) < 8 + n:
                return
            f, self.buf = self.buf[:8 + n], self.buf[8 + n:]
            key = f[1] & 1
            if not key and (self.need_key or len(self.out) - (self.sent - self.base) > self.LAG):
                self.need_key = True   # 追いつかない間は、キーフレームまで捨てる
                self.dropped += 1
                continue
            if key and len(self.out) - (self.sent - self.base) > self.LAG:   # 溜まりすぎ。まだ送っていない分を捨てて、このキーフレームから
                cut = self.sent - self.base
                self.dropped += 1
                del self.out[cut:]
            self.need_key = False
            self.out += f
            self.frames += 1
            self.lock.notify()

    def report(self, sid, have, state, shown):   # Guition の svgstream
        with self.lock:
            if sid != self.id:
                return
            now = time.time()
            if have > self.have:
                del self.out[:have - self.base]
                self.base = self.have = have
                self.moved = now
            elif have == self.have and self.sent > have and now - self.moved > 0.02:   # 同じ所を 2 度。その先のかけらが欠けたので、すぐ送り直す
                self.sent, self.moved = have, now
                self.lock.notify()
            if state == 2 and self.src is not None:   # 触られて終わった。本体のボタンを止まった表示に戻す
                self.br.say(f"Guition が流すのをやめた（{shown} 枚出した、{self.frames} 枚送った、{self.dropped} 枚捨てた）")
                self.ended, self.src = self.src, None
                self.out.clear()
                with self.br.sending:
                    self.br.chan.write(b"streamEnd\n")

    def stop(self):   # 本体で止めた
        with self.lock:
            if self.src is None:
                return
            self.br.say(f"映像を止めた（{self.frames} 枚送った、{self.dropped} 枚捨てた）")
            self.src, self.ended = None, None
            self.out.clear()
        self.br.relay(frame_of(COMMAND, b'{"stream":0}')[1:-1])

    def pump(self):   # Guition へ、RATE の速さで 1 かけらずつ。受け取られていない分は AHEAD まで。進まなければ、受け取られた所から送り直す
        while True:
            with self.lock:
                if self.src is None or not self.out or not (self.sent - self.have < self.AHEAD and self.sent - self.base < len(self.out)):
                    self.lock.wait(0.05)
                if self.src is None or not self.out:
                    continue
                if self.sent > self.have and time.time() - self.moved > self.STUCK:
                    self.sent, self.moved = self.have, time.time()
                if not (self.sent - self.have < self.AHEAD and self.sent - self.base < len(self.out)):
                    continue
                at = self.sent - self.base
                chunk = bytes(self.out[at:at + self.PART])
                f = frame_of(STREAM, struct.pack("<II", self.id, self.sent) + chunk)
                self.sent += len(chunk)
            self.br.relay(f[1:-1])
            time.sleep(len(chunk) / self.RATE)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port"), ap.add_argument("--to"), ap.add_argument("--draw"), ap.add_argument("--shot"), ap.add_argument("--look"), ap.add_argument("--line")
    ap.add_argument("--seconds", type=float, default=8)
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    br = Bridge(args)
    if args.shot:
        time.sleep(args.seconds)
        br.image().save(args.shot)
        br.say(f"保存した: {args.shot}（受けた {br.good}、うち動き {br.moves}、壊れた {br.bad}）")
        return
    import tkinter
    from PIL import ImageTk
    win = tkinter.Tk()
    win.title("StackChan の絵")
    label = tkinter.Label(win, bd=0)
    label.pack()
    down = {}
    label.bind("<ButtonPress-1>", lambda e: down.update(x=e.x, y=e.y))
    label.bind("<ButtonRelease-1>", lambda e: down and br.touch(down["x"], down["y"], e.x, e.y))

    def tick():
        label.img = ImageTk.PhotoImage(br.image())
        label.configure(image=label.img)
        win.after(50, tick)
    tick()
    win.mainloop()


if __name__ == "__main__":
    main()
