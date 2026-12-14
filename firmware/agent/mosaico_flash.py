#!/usr/bin/env python
"""ESP-Mosaico に、ビルドしたものを板の USB-C で書き込み、ログを見る（agent/flash_mosaico.ps1 が呼ぶ。esp-mosaico の tools/flash.py から）。

Flash a build to the ESP-Mosaico over its USB-C and show its log.

The board's USB-C goes to the HS USB OTG controller. While an app with
hw_kit's usb_console runs, the port is a TinyUSB CDC; the ROM downloader shows
up with the same VID/PID/serial, so on Windows it keeps the COM port, but the
port disappears for a moment in between, which esptool does not wait for. So:

  1. if the ROM downloader is not answering, send the DTR/RTS sequence that
     makes usb_console restart into download mode, and wait for the port;
  2. esptool write-flash (no reset before; watchdog reset after);
  3. optionally print the log for a few seconds.

Run it from an ESP-IDF shell:
  python mosaico_flash.py build_mosaico [--port COM7] [--monitor 10]

The first time (factory firmware, or an app without usb_console), put the
board in download mode by hand: switch it off with POWER, then hold BOOT while
pressing POWER. The battery can keep the board on, so replugging the USB-C may not be enough.
To update a running app, mosaico_usb_send.py flash needs no download mode.
"""

import argparse
import os
import subprocess
import sys
import time

import serial
from serial.tools import list_ports

VID, PID = 0x303A, 0x0020


def find_port():
    for p in list_ports.comports():
        if p.vid == VID and p.pid == PID:
            return p.device
    return None


def wait_port(port, timeout):
    t = time.time()
    while time.time() - t < timeout:
        found = find_port()
        if found and (port is None or found == port):
            return found
        time.sleep(0.2)
    return None


def esptool(args):
    return subprocess.call([sys.executable, "-m", "esptool", "--chip", "esp32s31"] + args)


def rom_answers(port):
    with open(os.devnull, "w") as null:
        return subprocess.call(
            [sys.executable, "-m", "esptool", "--chip", "esp32s31", "-p", port,
             "--before", "no-reset", "--after", "no-reset", "chip-id"],
            stdout=null, stderr=null) == 0


def request_download(port):
    """The sequence usb_console.c recognises: RTS alone, then DTR alone, then both off."""
    try:
        s = serial.Serial(port, 115200, timeout=0.1)
        for dtr, rts in ((False, True), (True, False), (False, False)):
            s.dtr = dtr
            s.rts = rts
            s.dtr = dtr  # Windows usbser.sys sends an RTS change only with the next DTR write (as esptool does)
            time.sleep(0.1)
        s.close()
    except serial.SerialException:
        pass  # the port can vanish under us: the board is restarting


def monitor(port, secs):
    t = time.time()
    while time.time() - t < secs:
        try:
            with serial.Serial(port, 115200, timeout=0.2) as s:
                while time.time() - t < secs:
                    data = s.read(4096)
                    if data:
                        sys.stdout.write(data.decode("utf-8", "replace"))
                        sys.stdout.flush()
        except serial.SerialException:
            time.sleep(0.2)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build", help="build directory (built with idf.py build)")
    ap.add_argument("--port", help="COM port (default: the first 303A:0020 port)")
    ap.add_argument("--monitor", type=float, default=0, help="seconds of log to print after flashing")
    a = ap.parse_args()

    build = a.build
    if not os.path.exists(os.path.join(build, "flash_args")):
        sys.exit(f"{build}/flash_args not found: run idf.py build first")

    port = a.port or find_port()
    if not port:
        sys.exit("no ESP-Mosaico port (303A:0020) found. First time: hold BOOT while plugging in the USB-C")

    if not rom_answers(port):
        print(f"{port}: app running, asking it to restart into download mode")
        request_download(port)
        time.sleep(1.5)  # the old port goes away before the ROM's comes up
        port = wait_port(a.port, 10)
        if not port or not rom_answers(port):
            sys.exit("the board did not come back in download mode (this happens about half the time). "
                     "Press POWER to switch it off (the battery keeps it on without USB), hold BOOT while "
                     "pressing POWER again, then run this again")

    print(f"{port}: flashing {build}")
    cwd = os.getcwd()
    os.chdir(build)
    rc = esptool(["-p", port, "--before", "no-reset", "--after", "watchdog-reset", "write-flash", "@flash_args"])
    os.chdir(cwd)
    if rc != 0:
        sys.exit(rc)
    if a.monitor > 0:
        time.sleep(0.5)
        port = wait_port(a.port, 10) or port
        monitor(port, a.monitor)


if __name__ == "__main__":
    main()
