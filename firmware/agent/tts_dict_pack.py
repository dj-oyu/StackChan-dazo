"""読み上げの辞書（sanoTTS-jp の K1D1）を小さい形に詰め直す。

    python tts_dict_pack.py <配布の辞書> <出力>

1. レコード（records、1 件 9 B）を、sanoTTS-jp 自身が読める rec5（1 件 5 B）にする。展開は要らない。
   (class, chain, flags) の組を 12 bit の番号にまとめ、classes 表を 1 件 8 B から 10 B にする
   （形は sanoTTS-jp v1.2.0 の src/saanotts_jp/jdict.py の _pack_rec5 と同じ）。
2. 値プール（pool。読み・原形・アクセント）を、128 エントリごとに raw deflate した poolz にする。
   pool を引くのは 1 語の素性を作るときだけなので、1 回に展開するのは平均 1.1 KB。
   読む側は patches/sanotts.patch を当てた jdict.c（形はそこの jdict.h に書いた）。
ほかの区画は 1 バイトも変えない。書く前に元へ戻して突き合わせ、合わなければ何も書かない。
"""
import struct
import sys
import zlib

EPB = 128            # 1 塊のエントリ数（poolck の区切り 32 の倍数）
RAW_MAX = 8192       # 展開後の塊の上限（jdict.h の JDICT_POOLZ_RAW_MAX）


def sections(raw):
    magic, ver, n = struct.unpack("<4sHH", raw[:8])
    if magic != b"K1D1" or ver != 2:
        raise SystemExit(f"K1D1 の版 2 ではない: {magic!r} {ver}")
    out = []
    for i in range(n):
        name, off, ln = struct.unpack("<8sII", raw[8 + 16 * i:24 + 16 * i])
        out.append((name.rstrip(b"\0").decode(), raw[off:off + ln]))
    return out


def to_rec5(records, classes):
    """9 B のレコードと 8 B の classes 区画から、rec5 と 10 B の classes 区画を作る。"""
    ncls = struct.unpack("<I", classes[:4])[0]
    old = [classes[4 + 8 * i:12 + 8 * i] for i in range(ncls)]
    pos6tab = classes[4 + 8 * ncls:]
    cls2, recs = {}, bytearray()
    for i in range(len(records) // 9):
        cid, wcost, chid, flags, pl, el = struct.unpack("<HhHBBB", records[9 * i:9 * i + 9])
        if pl > 31 or el > 63 or chid > 255 or cid >= ncls:   # 切り詰めない。溢れたら辞書の作りが違う
            raise SystemExit(f"rec5 に入らない（entry {i}）: pron長 {pl} extra長 {el} chain {chid} class {cid}")
        c2 = cls2.setdefault((cid, chid, flags), len(cls2))
        if c2 > 0xFFF:
            raise SystemExit(f"(class, chain, flags) の組が 4,096 を超えた: {len(cls2)}")
        recs += struct.pack("<hHB", wcost, c2 | (pl & 0xF) << 12, pl >> 4 | el << 1)
    table = b"".join(old[cid] + bytes([chid, flags]) for cid, chid, flags in cls2)
    return bytes(recs), struct.pack("<I", len(cls2)) + table + pos6tab


def from_rec5(rec5, classes):
    """突き合わせ用に 9 B のレコードへ戻す。classes は (lc, rc, pos6, posid) の 8 B を返す。"""
    n = struct.unpack("<I", classes[:4])[0]
    c2 = [classes[4 + 10 * i:14 + 10 * i] for i in range(n)]
    out = []
    for i in range(len(rec5) // 5):
        wcost, packed, b4 = struct.unpack("<hHB", rec5[5 * i:5 * i + 5])
        c = c2[packed & 0xFFF]
        out.append((c[:8], wcost, c[8], c[9], packed >> 12 | (b4 & 1) << 4, b4 >> 1 & 0x3F))
    return out, classes[4 + 10 * n:]


def poolz(pool, poolck, n_entries):
    """値プールを EPB エントリずつ raw deflate する。塊の境目は poolck の値（エントリの境目）。"""
    ck = [struct.unpack("<I", poolck[4 * i:4 * i + 4])[0] for i in range(len(poolck) // 4)]
    nb = (n_entries + EPB - 1) // EPB
    starts = [ck[b * EPB // 32] for b in range(nb)] + [len(pool)]
    offs, data = [0], b""
    for b in range(nb):
        raw = pool[starts[b]:starts[b + 1]]
        if len(raw) > RAW_MAX:
            raise SystemExit(f"塊 {b} が展開後 {len(raw)} B で、上限 {RAW_MAX} を超える")
        c = zlib.compressobj(9, zlib.DEFLATED, -15)
        data += c.compress(raw) + c.flush()
        offs.append(len(data))
    return struct.pack(f"<4I{nb + 1}I", EPB, nb, len(pool), 0, *offs) + data


def from_poolz(z):
    epb, nb, raw_len, _ = struct.unpack("<4I", z[:16])
    offs = struct.unpack(f"<{nb + 1}I", z[16:20 + 4 * nb])
    data = z[20 + 4 * nb:]
    out = b"".join(zlib.decompress(data[offs[b]:offs[b + 1]], -15) for b in range(nb))
    return out if len(out) == raw_len and epb == EPB else None


def pack(secs):
    """区画を同じ順で並べ直す（本体は 16 B 境界。jdict.py の to_bytes と同じ）。"""
    head = 8 + 16 * len(secs)
    off = (head + 15) // 16 * 16
    table, body = b"", b""
    for name, data in secs:
        pad = -off % 16
        body += b"\0" * pad
        off += pad
        table += struct.pack("<8sII", name.encode(), off, len(data))
        body += data
        off += len(data)
    out = struct.pack("<4sHH", b"K1D1", 2, len(secs)) + table
    return out + b"\0" * (-len(out) % 16) + body


def main():
    src, dst = sys.argv[1], sys.argv[2]
    secs = sections(open(src, "rb").read())
    d = dict(secs)
    rec5, classes = to_rec5(d["records"], d["classes"])
    pz = poolz(d["pool"], d["poolck"], len(d["records"]) // 9)
    new = {"records": ("rec5", rec5), "classes": ("classes", classes), "pool": ("poolz", pz)}
    out = pack([new.get(n, (n, b)) for n, b in secs])

    back = dict(sections(out))
    if from_poolz(back["poolz"]) != d["pool"]:
        raise SystemExit("poolz を展開しても元の値プールに戻らない（書かない）")
    got, pos6tab = from_rec5(back["rec5"], back["classes"])
    ncls = struct.unpack("<I", d["classes"][:4])[0]
    want = [struct.unpack("<HhHBBB", d["records"][9 * i:9 * i + 9]) for i in range(len(d["records"]) // 9)]
    want = [(d["classes"][4 + 8 * c:12 + 8 * c], w, ch, f, pl, el) for c, w, ch, f, pl, el in want]
    if got != want or pos6tab != d["classes"][4 + 8 * ncls:] or \
            any(back[n] != b for n, b in secs if n not in new):
        raise SystemExit("詰め直した辞書が元と合わない（書かない）")
    open(dst, "wb").write(out)
    print(f"tts_dict {len(open(src, 'rb').read()):,} B -> {len(out):,} B（records -> rec5 {len(rec5):,} B、"
          f"classes {ncls:,} -> {struct.unpack('<I', classes[:4])[0]:,} 種、pool {len(d['pool']):,} -> poolz {len(pz):,} B）")


if __name__ == "__main__":
    main()
