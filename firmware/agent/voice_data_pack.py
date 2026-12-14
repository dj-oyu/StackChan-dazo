"""WakeNet のモデルを、esp-sr が読む srmodels.bin の形にまとめる（esp-sr の model/pack_model.py と同じ並び）。

    python voice_data_pack.py <モデルのフォルダーが並ぶフォルダー> <出力>

形: モデルの数 (u32)、モデルごとに [名前 char[32]、ファイルの数 u32、ファイルごとに [名前 char[32]、先頭 u32、長さ u32]]、
そのあとにファイルの中身を同じ順で続ける。数はリトルエンディアン。名前は 32 バイトに 0 で詰める。
"""
import os
import struct
import sys


def main():
    root, out = sys.argv[1], sys.argv[2]
    models = []
    for name in sorted(os.listdir(root)):
        d = os.path.join(root, name)
        if os.path.isdir(d):
            files = [(f, open(os.path.join(d, f), "rb").read()) for f in sorted(os.listdir(d), key=str.upper)]   # Windows で pack_model.py を回したときと同じ順
            models.append((name, files))
    pos = 4 + sum(36 + 40 * len(files) for _, files in models)
    head, body = struct.pack("<I", len(models)), b""
    for name, files in models:
        head += name.encode().ljust(32, b"\0") + struct.pack("<I", len(files))
        for f, data in files:
            head += f.encode().ljust(32, b"\0") + struct.pack("<II", pos, len(data))
            pos += len(data)
            body += data
    with open(out, "wb") as o:
        o.write(head + body)


if __name__ == "__main__":
    main()
