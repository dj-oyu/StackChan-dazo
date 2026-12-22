import sys,zlib
from types import SimpleNamespace
from unittest.mock import Mock
sys.modules.setdefault('serial', Mock())
sys.modules.setdefault('serial.tools', Mock())
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'agent'))
from mosaico_usb_send import read_snapshot

data = b'\xff\xd8' + bytes(range(256)) + b'\xff\xd9'
rows = [f'cam: jpeg {len(data)} {zlib.crc32(data):08x}']
rows += [f'cam: {i:04x} {data[i:i+128].hex()}' for i in range(0, len(data), 128)]

def recv(lines):
    it = iter(lines)
    return read_snapshot(SimpleNamespace(wait=lambda *_: next(it, None)))

assert recv(rows) == data
for bad in [rows[:-1], rows[:1]+rows[2:], rows[:2]+rows[1:],
            [rows[0],rows[1].replace('000102','000112'),*rows[2:]],
            ['cam: failed'], ['cam: jpeg 65537 ffffffff']]:
    try:
        recv(bad)
    except (RuntimeError, ValueError):
        continue
    raise AssertionError('bad image accepted')
print("camera USB: ok")
