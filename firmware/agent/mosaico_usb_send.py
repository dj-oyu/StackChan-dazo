#!/usr/bin/env python
"""ESP-Mosaico: write flash or test speech-to-text over the app's USB console, without download mode.

  python mosaico_usb_send.py flash [0x20000=build_mosaico/stackchan-agent.bin ...]   # default: the app; then reboots
  python mosaico_usb_send.py stt a.wav [b.wav ...]                                 # 16 kHz mono 16-bit wavs
  python mosaico_usb_send.py snapshot photo.jpg  # one JPEG, no overwrite
  python mosaico_usb_send.py clips               # names of the paired Muse's avatar clips
  python mosaico_usb_send.py clip idle idle.mp4 [light]  # save one clip, no overwrite
  python mosaico_usb_send.py mic [times]                                           # listen with the board's mic

The app must already have the `flash` / `stt pcm` console commands (devices/mosaico_usb.c, voice/stt.cpp).
Every step prints its state and the elapsed time.
"""
import os, sys, time, wave, zlib
import serial
from serial.tools import list_ports

T0 = time.time()
HERE = os.path.dirname(os.path.abspath(__file__))


def say(msg):
    print(f"[{time.time() - T0:6.1f} s] {msg}", flush=True)


def app_port():
    for p in list_ports.comports():
        if p.vid == 0x303A and p.pid == 0x0020:
            return p.device
    return None


class Console:
    def __init__(self):
        port = app_port()
        if not port:
            say("no ESP-Mosaico USB port"); sys.exit(1)
        self.s = serial.Serial(port, 115200, timeout=0.1, write_timeout=30)
        self.buf = ""
        self.send("")   # end whatever half line the console already holds
        time.sleep(0.3)
        self.s.reset_input_buffer()

    def send(self, line):
        self.s.write((line + "\n").encode()); self.s.flush()

    def wait(self, prefix, timeout, ok=lambda line: True):
        """Return the first line containing prefix, from prefix on (None on timeout).
        Other tasks' logs can land in the middle of a line, so the prefix need not start it."""
        end = time.time() + timeout
        while True:
            # lines after the match stay in self.buf for the next wait (two lines often come in one read)
            while "\n" in self.buf:
                ln, self.buf = self.buf.split("\n", 1)
                at = ln.find(prefix)
                if at >= 0 and ok(ln[at:]):
                    return ln[at:].strip()
            if time.time() >= end:
                return None
            self.buf += self.s.read(4096).decode("utf-8", "replace")


def verify(c, addr, size, tries=5):
    """Ask the board for the crc32 of flash[addr:addr+size]; None if it never answers."""
    for _ in range(tries):
        c.send(f"crc {addr:x} {size}")
        r = c.wait("crc: ", 10, lambda l: l.startswith(f"crc: {addr:08x} {size} "))
        if r:
            return r.split()[-1] if " ok " in r else r
    return None


def flash(pairs):
    c = Console()
    for addr, path in pairs:
        data = open(path, "rb").read()
        want = f"{zlib.crc32(data):08x}"
        say(f"{path}: {len(data)} bytes -> 0x{addr:x}, crc {want}")
        c.send(f"flash {addr:x} {len(data)} {want}")
        r = c.wait("flash: ", 10)
        while r and r.startswith("flash: last write"):
            say(f"board: {r}")
            r = c.wait("flash: ", 10)
        if not r or not r.startswith("flash: ready"):
            say(f"board did not get ready: {r}"); sys.exit(1)
        say(f"board: {r}; sending (the board keeps it in PSRAM and touches flash only if the crc matches)")
        for i in range(0, len(data), 64 * 1024):
            c.s.write(data[i:i + 64 * 1024])
            if (i // (64 * 1024)) % 8 == 7:
                say(f"sent {i + 64 * 1024 >> 10} / {len(data) >> 10} KiB")
        c.s.flush()
        # Lines from the board can be lost when its USB output is busy, so every flash: line is read as the
        # board's state, and when none comes for 30 s the board is asked for the crc of what is in flash now.
        while True:
            r = c.wait("flash: ", 30)
            if r is None:
                say("no word from the board for 30 s; asking for the crc of the region")
                got = verify(c, addr, len(data))
                if got == want:
                    say(f"flash holds the new data (crc {got})"); break
                say(f"FAILED: flash crc is {got}, expected {want}; do not reboot, run this again"); sys.exit(1)
            say(f"board: {r}")
            if r.startswith("flash: received") and f"crc {want}" not in r:
                say("FAILED before writing: flash is unchanged"); sys.exit(1)
            if r.startswith("flash: received"):
                say("erasing and writing (the board reports every 256 KiB)")
            elif r.startswith("flash: done") and f"crc {want}" in r:
                say("read back, crc matches"); break
            elif not r.startswith("flash: at "):
                say(f"FAILED while writing (expected crc {want}); do not reboot, run this again"); sys.exit(1)
    c.send("reboot")
    c.s.close()
    say("rebooting")
    while app_port():
        time.sleep(0.05)
    end = time.time() + 30
    while not app_port() and time.time() < end:
        time.sleep(0.05)
    if not app_port():
        say("port did not come back in 30 s"); sys.exit(1)
    say("app is back on USB")


def stt(paths):
    c = Console()
    for path in paths:
        with wave.open(path) as w:
            if w.getframerate() != 16000 or w.getnchannels() != 1 or w.getsampwidth() != 2:
                say(f"{path}: needs 16 kHz mono 16-bit"); continue
            pcm = w.readframes(w.getnframes())
        n = len(pcm) // 2
        c.send(f"stt pcm {n}")
        r = c.wait("stt: ", 10, lambda l: l.startswith(("stt: ready", "stt: bad")))
        if r != "stt: ready":
            say(f"{path}: board not ready: {r}"); continue
        c.s.write(pcm); c.s.flush()
        say(f"{path}: sent {n / 16000:.1f} s of audio, transcribing")
        # the board's own logs (tag "stt") also contain "stt: "; the result has " | " or says bad/got
        r = c.wait("stt: ", 60, lambda l: " | " in l or l.startswith(("stt: bad", "stt: got")))
        say(f"{path}: {r}")


def read_snapshot(c):
    header = c.wait("cam: ", 15)
    if not header or not header.startswith("cam: jpeg "):
        raise RuntimeError(header or "no camera reply")
    _, _, count, checksum = header.split()
    size = int(count)
    if not 4 <= size <= 65536:
        raise ValueError("bad image size")
    data = bytearray()
    end = time.monotonic() + 12
    while len(data) < size:
        line = c.wait("cam: ", max(0, end - time.monotonic()))
        if not line or line == "cam: end":
            raise ValueError("short image")
        _, offset, payload = line.split()
        if int(offset, 16) != len(data) or len(payload) > 256:
            raise ValueError("bad camera chunk")
        data.extend(bytes.fromhex(payload))
    if len(data) != size or zlib.crc32(data) != int(checksum, 16):
        raise ValueError("camera CRC mismatch")
    if not data.startswith(b"\xff\xd8") or not data.endswith(b"\xff\xd9"):
        raise ValueError("invalid JPEG")
    return data


def snapshot(path):
    if os.path.exists(path):
        sys.exit(f"already exists: {path}")
    c = Console()
    try:
        c.send("snapshot")
        data = read_snapshot(c)
    finally:
        c.s.close()
    with open(path, "xb") as f:
        f.write(data)
    say(f"JPEG {len(data)} bytes, CRC OK: {path}")


def ask_clip(c, line):
    c.send(line)
    r = c.wait("clip: ", 10, lambda l: not l.startswith("clip: 0"))
    if r != "clip: asked":
        raise RuntimeError(r or "no answer from the board")
    r = c.wait("clip: ", 180, lambda l: l.startswith(("clip: names", "clip: ready", "clip: failed")))
    if not r or r.startswith("clip: failed"):
        raise RuntimeError(r or "the board did not finish in 180 s")
    return r


def read_part(c, at):
    """One part (up to 2048 bytes), or None when a line was lost."""
    c.send(f"muse part {at}")
    rows = {}
    while True:
        r = c.wait("clip: ", 5)
        if not r or r == "clip: bad part":
            return None
        f = r.split()
        if f[1] == "part" and len(f) == 5 and int(f[2], 16) == at:
            data = b"".join(rows[k] for k in sorted(rows))
            return data if len(data) == int(f[3]) and zlib.crc32(data) == int(f[4], 16) else None
        try:
            rows[int(f[1], 16)] = bytes.fromhex(f[2])
        except (ValueError, IndexError):
            pass


def clip(kind, path, tone):
    if os.path.exists(path):
        sys.exit(f"already exists: {path}")
    c = Console()
    try:
        r = ask_clip(c, f"muse clip {kind} {tone}".strip())
        size, crc = int(r.split()[2]), int(r.split()[3], 16)
        say(f"the board has {size} bytes; reading")
        data, lost = bytearray(), 0
        while len(data) < size:
            part = read_part(c, len(data))
            if part:
                data.extend(part)
                if len(data) % (128 * 1024) == 0:
                    say(f"read {len(data) >> 10} / {size >> 10} KiB, {lost} parts asked again")
            else:
                lost += 1
                if lost > 100:
                    raise RuntimeError("too many lost lines")
        if len(data) != size or zlib.crc32(data) != crc:
            raise ValueError("clip CRC mismatch")
    finally:
        c.send("muse drop")
        c.s.close()
    with open(path, "xb") as f:
        f.write(data)
    say(f"{size} bytes, CRC OK, {lost} parts asked again: {path}")


def clips():
    c = Console()
    try:
        say(ask_clip(c, "muse clips"))
    finally:
        c.send("muse drop")
        c.s.close()


def mic(times):
    c = Console()
    if sys.stdin.isatty():
        input(f"{times} tries: after the countdown, speak one short sentence (Japanese). Press Enter to start ")
    for k in range(1, times + 1):
        for n in (3, 2, 1):
            say(f"try {k}/{times}: get ready, listening starts in {n}")
            time.sleep(1)
        c.send("stt mic")
        if not c.wait("stt: listening", 10):
            say(f"try {k}/{times}: board did not start listening"); continue
        say(f"try {k}/{times}: LISTENING - speak now (it waits 5 s for a voice, and stops 0.8 s after you stop)")
        r = c.wait("stt: ", 30, lambda l: l.startswith("stt: voice started") or " | " in l)
        if r and r.startswith("stt: voice started"):
            say(f"try {k}/{times}: voice heard, waiting for you to stop")
            r = c.wait("stt: ", 30, lambda l: " | " in l)
        say(f"try {k}/{times}: {r}")


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] not in ("flash", "stt", "mic", "snapshot", "clips", "clip") or (sys.argv[1] == "clip" and len(sys.argv) < 4):
        print(__doc__); sys.exit(2)
    if sys.argv[1] == "flash":
        args = sys.argv[2:] or [f"0x20000={os.path.join(HERE, 'build_mosaico', 'stackchan-agent.bin')}"]
        flash([(int(a.split("=", 1)[0], 16), a.split("=", 1)[1]) for a in args])
    elif sys.argv[1] == "snapshot":
        snapshot(sys.argv[2] if len(sys.argv) > 2 else "photo.jpg")
    elif sys.argv[1] == "clips":
        clips()
    elif sys.argv[1] == "clip":
        clip(sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else "")
    elif sys.argv[1] == "mic":
        mic(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
    else:
        stt(sys.argv[2:])
