#!/usr/bin/env python
"""ESP-Mosaico: write flash or test speech-to-text over the app's USB console, without download mode.

  python mosaico_usb_send.py flash [0x20000=build_mosaico/stackchan-next.bin ...]   # default: the app; then reboots
  python mosaico_usb_send.py stt a.wav [b.wav ...]                                 # 16 kHz mono 16-bit wavs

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
        while time.time() < end:
            self.buf += self.s.read(4096).decode("utf-8", "replace")
            *lines, self.buf = self.buf.split("\n")
            for ln in lines:
                at = ln.find(prefix)
                if at >= 0 and ok(ln[at:]):
                    return ln[at:].strip()
        return None


def flash(pairs):
    c = Console()
    for addr, path in pairs:
        data = open(path, "rb").read()
        say(f"{path}: {len(data)} bytes -> 0x{addr:x}, erasing")
        c.send(f"flash {addr:x} {len(data)}")
        r = c.wait("flash: ", 120)
        if not r or not r.startswith("flash: ready"):
            say(f"board did not get ready: {r}"); sys.exit(1)
        say(f"board: {r}; sending")
        for i in range(0, len(data), 64 * 1024):
            c.s.write(data[i:i + 64 * 1024])
            if (i // (64 * 1024)) % 8 == 7:
                say(f"sent {i + 64 * 1024 >> 10} / {len(data) >> 10} KiB")
        c.s.flush()
        r = c.wait("flash: ", 60)
        want = f"{zlib.crc32(data):08x}"
        if not r or "done" not in r or f"crc {want}" not in r:
            say(f"FAILED: board said {r}, expected crc {want}"); sys.exit(1)
        say(f"board: {r} (crc matches)")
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


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] not in ("flash", "stt"):
        print(__doc__); sys.exit(2)
    if sys.argv[1] == "flash":
        args = sys.argv[2:] or [f"0x20000={os.path.join(HERE, 'build_mosaico', 'stackchan-next.bin')}"]
        flash([(int(a.split("=", 1)[0], 16), a.split("=", 1)[1]) for a in args])
    else:
        stt(sys.argv[2:])
