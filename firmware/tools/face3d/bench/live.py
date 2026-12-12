"""Read StackChan's 100-frame summaries over USB CDC without sending commands."""
import argparse
import re
import time
from statistics import mean

import serial


FACE = re.compile(
    r"main: face: 1 枚 (\d+) us（描く (\d+) us、送り待ち (\d+) us、"
    r"画面の (\d+)%。ほかに頂点の計算 (\d+) us）"
)


def summaries(port, deadline):
    pending = b""
    while time.monotonic() < deadline:
        pending += port.read(port.in_waiting or 1)
        *lines, pending = pending.split(b"\n")
        pending = pending[-4096:]
        for line in lines:
            match = FACE.search(line.decode("utf-8", errors="replace"))
            if match:
                yield tuple(map(int, match.groups()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--groups", type=int, default=6, help="100-frame groups")
    args = parser.parse_args()
    if args.groups < 1:
        parser.error("--groups must be positive")
    rows = []
    print("group,total_us,render_us,wait_us,redraw_pct,update_us,total_with_update_us")
    with serial.Serial(args.port, 115200, timeout=0.5) as port:
        for row in summaries(port, time.monotonic() + 15 * args.groups + 10):
            rows.append((*row, row[0] + row[4]))
            print(len(rows), *rows[-1], sep=",", flush=True)
            if len(rows) == args.groups:
                break
    if len(rows) != args.groups:
        raise SystemExit(f"Received {len(rows)}/{args.groups} groups. Check the avatar screen and USB port.")
    print("mean", *(f"{mean(col):.2f}" for col in zip(*rows)), sep=",")


if __name__ == "__main__":
    main()
