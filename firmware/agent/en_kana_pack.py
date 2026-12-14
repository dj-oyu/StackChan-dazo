"""英単語 → カタカナの読みの辞書を、本体が mmap して引く形（en_kana.h の "EKZ1"）にまとめる。

    python en_kana_pack.py [--chunk 語の数] <出力> <入力>...

入力は VOICEVOX の kanalizer-dataset の dataset.jsonl（{"word": ..., "kata": [...]}。MIT）か、
「語<TAB>読み」の .tsv。あとの入力が前の入力を上書きする（agent/en_kana_extra.tsv で誤りを直し、足りない語を足す）。
語は英小文字だけ、読みはカタカナ（U+30A1〜U+30FC）だけ。--chunk 語ずつの塊を raw deflate で縮める（既定 256。
テストは塊の境目を試すため 16）。書く前に全部の塊を展開し直して確かめる。
"""
import json
import re
import struct
import sys
import zlib

MAX_WORD = 64     # en_kana.h の EN_KANA_MAX_WORD
RAW_MAX = 8192    # en_kana.h の EN_KANA_RAW_MAX


def read(path):
    with open(path, encoding="utf-8") as f:
        if path.endswith(".jsonl"):
            return [(r["word"], r["kata"][0]) for r in map(json.loads, f)]
        return [tuple(line.rstrip("\n").split("\t")) for line in f if line.strip() and not line.startswith("#")]


def entry(prev, word, kana):
    p = 0
    while p < min(len(prev), len(word)) and prev[p] == word[p]:
        p += 1
    return bytes([p, len(word) - p]) + word[p:].encode() + bytes([len(kana)]) + bytes(ord(c) - 0x30A0 for c in kana)


def unpack(raw):
    out, p, w = [], 0, ""
    while p < len(raw):
        pre, s = raw[p], raw[p + 1]
        w = w[:pre] + raw[p + 2:p + 2 + s].decode()
        kn = raw[p + 2 + s]
        out.append((w, "".join(chr(0x30A0 + c) for c in raw[p + 3 + s:p + 3 + s + kn])))
        p += 3 + s + kn
    return out


def main():
    args = sys.argv[1:]
    chunk = 256
    if args[:1] == ["--chunk"]:
        chunk, args = int(args[1]), args[2:]
    out, inputs = args[0], args[1:]
    words = {}
    for path in inputs:
        for w, k in read(path):
            if not re.fullmatch(r"[a-z]{1,%d}" % MAX_WORD, w) or not re.fullmatch(r"[ァ-ー]{1,255}", k):
                raise SystemExit(f"{path}: 使えない語か読み: {w!r} {k!r}")
            words[w] = k
    items = sorted(words.items())
    raws, heads = [], []
    for i in range(0, len(items), chunk):
        prev, raw = "", b""
        for w, k in items[i:i + chunk]:
            raw += entry(prev, w, k)
            prev = w
        if len(raw) > RAW_MAX:
            raise SystemExit(f"塊 {len(raws)} を展開すると {len(raw)} B（上限 {RAW_MAX}）。--chunk を小さくする")
        raws.append(raw)
        heads.append(items[i][0])
    comp = []
    for raw in raws:
        c = zlib.compressobj(9, zlib.DEFLATED, -15)
        comp.append(c.compress(raw) + c.flush())
    offs, head_offs, head_area = [0], [], b""
    for c in comp:
        offs.append(offs[-1] + len(c))
    for h in heads:
        head_offs.append(len(head_area))
        head_area += bytes([len(h)]) + h.encode()
    n = len(raws)
    blob = (struct.pack(f"<4s5I{n + 1}I{n}I", b"EKZ1", len(items), n, chunk, max(map(len, raws)), len(head_area),
                        *offs, *head_offs) + head_area + b"".join(comp))

    # 確かめる: 全部の塊を展開し直して、語と読みが元と同じ順・同じ中身か。頭の語が塊の先頭の語か
    back = []
    for c, h in zip(comp, heads):
        got = unpack(zlib.decompressobj(-15).decompress(c))
        if got[0][0] != h:
            raise SystemExit("頭の語が塊の先頭と合わない（書かない）")
        back += got
    if back != items:
        raise SystemExit("まとめた辞書が元と合わない（書かない）")
    open(out, "wb").write(blob)
    print(f"en_kana {len(items):,} 語 -> {len(blob):,} B（{chunk} 語ずつ {n} 塊、展開すると最大 {max(map(len, raws)):,} B）")


if __name__ == "__main__":
    main()
