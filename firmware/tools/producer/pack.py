"""Producer のループ 6 本を、本体の区画 loops の形（agent/main/net/loops.cpp）に詰める。Python 3.11+、numpy、av（PyAV）。

    python pack.py [素材のフォルダー] [loops.bin]
    python ../../agent/mosaico_usb_send.py flash 0xf10000=loops.bin

素材は D1solo.wav D2solo.wav（ドラム）B1solo.wav B2solo.wav（ベース）K1solo.wav K2solo.wav（鍵盤）。
各 48 kHz、モノラル 16 bit PCM、8 秒（120 BPM の 4 小節）で、小節の頭をそろえる。
本体はループを 20 ms ずつ解いて、頭に戻ってはまた解く。戻り目でも Opus の前の続きが合うよう、3 周続けて符号にし、真ん中の 1 周を取る。
"""
import struct, sys, wave
from pathlib import Path
import av
import numpy as np

NAMES = ['D1', 'D2', 'B1', 'B2', 'K1', 'K2']   # groove.h の並び
FRAME, FRAMES, ROOM = 960, 400, 0xF0000          # 20 ms、8 秒、partitions.csv の loops の大きさ


def packets(pcm):
    enc = av.CodecContext.create('libopus', 'w')
    enc.sample_rate, enc.format, enc.layout, enc.bit_rate = 48000, 's16', 'mono', 96000
    enc.options = {'vbr': 'off', 'frame_duration': '20'}
    enc.open()
    out = []
    for i, part in enumerate(np.tile(pcm, 3).reshape(-1, FRAME)):
        a = av.AudioFrame.from_ndarray(part[None, :], format='s16', layout='mono')
        a.sample_rate, a.pts = 48000, i * FRAME
        out += [bytes(p) for p in enc.encode(a)]
    assert len(out) >= 2 * FRAMES, '符号が足りない'
    return out[FRAMES:2 * FRAMES]


def pack(folder):
    blob = bytearray(b'GRV1')
    for name in NAMES:
        with wave.open(str(Path(folder) / f'{name}solo.wav'), 'rb') as f:
            if f.getparams()[:4] != (1, 2, 48000, FRAME * FRAMES):
                raise SystemExit(f'{name}solo.wav は 48 kHz・モノラル・16 bit・8 秒にする（今は {f.getparams()[:4]}）')
            pcm = np.frombuffer(f.readframes(FRAME * FRAMES), '<i2')
        for p in packets(pcm):
            blob += struct.pack('<H', len(p)) + p
    if len(blob) > ROOM:
        raise SystemExit(f'{len(blob)} バイトで、区画（{ROOM} バイト）に入らない')
    return bytes(blob)


if __name__ == '__main__':
    folder = sys.argv[1] if len(sys.argv) > 1 else '.'
    out = sys.argv[2] if len(sys.argv) > 2 else 'loops.bin'
    blob = pack(folder)
    Path(out).write_bytes(blob)
    print(f'{out}: {len(blob)} バイト（区画の {len(blob) * 100 // ROOM}%）')
