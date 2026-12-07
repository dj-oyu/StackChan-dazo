#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pyserial>=3.5", "numpy>=1.26"]
# ///
"""スピーカーからマイクへのエコーを測る（本体は devices/mic.cpp）。

本体は AEC の 1 回分（512 サンプル、16 kHz）ごとに、マイク・参照（スピーカーに送った音）・AEC の後（門の前）・門
（0 閉、1 開、2 鳴らしていない）を録って base64 で返す。

`echo`（掃引）: 200 Hz → 7 kHz の掃引音（1 秒）を 3 つの大きさで流し、次を出す
  - 遅れ: 参照に対してマイクがどれだけ遅れるか（AEC のフィルター 128 ms に入るか）
  - 大きさごとの マイク / 参照 の比と、線形のフィルター（128 ms）で消せる割合（dB）
  - 小さい音で求めたフィルターを大きい音に当てたときの消せる割合（大きさで経路が変わるか）

`echo talk`（喋りながら）: 1 静か 1 秒 → 2 声だけ 3 秒 → 3 スピーカー（声に似た音）だけ 3 秒 → 4 両方 5 秒。
区切りごとに、話す・黙るをここに出す。声だけ（2）とスピーカーだけ（3）を PC で足して、答えのわかった重なりを作り、
どの値のどのしきい値なら声とエコーを分けられるかを出す。

  uv run tools/echo_probe.py COM9            # 掃引
  uv run tools/echo_probe.py COM9 --talk     # 喋りながら（指示に従って話す）
`echo rec`（会話を録る）: Realtime で話している最中に 13 秒録る（鳴らすのは会話の返事）。0.25 秒ごとの大きさと門、
サーバーが話し始めたと判定した時刻を並べる。WAV の 4 つめの音はサーバーに送った音（門が閉じたところは 0）。

  uv run tools/echo_probe.py --file x.log    # 前に取ったログから（echo_probe.log に残る）
  uv run tools/echo_probe.py COM9 --rec      # 会話を録る（先に Realtime で話し始めておく）
"""
import argparse, base64, re, sys, time, wave
import numpy as np

RATE, TAPS, CHUNK = 16000, 2048, 512   # 2048 タップ = 128 ms（AEC の filter_length 4 と同じ）。CHUNK は AEC の 1 回分
AMPS = (1000, 4000, 12000)
SAY = {"1": "静かに", "2": "話して（声だけ）", "3": "黙って（スピーカーだけ）", "4": "話して（スピーカーに重ねて）"}


def capture(port, talk, rec=False):
    import serial
    s = serial.Serial(port, 115200, timeout=1)
    s.reset_input_buffer()
    s.write(b"echo rec\n" if rec else b"echo talk\n" if talk else b"echo\n")
    lines, t, total = [], time.time(), 0
    log = open("echo_probe.log", "w", encoding="utf-8")   # 1 行ずつ書く（途中で止めても残る）
    try:
        while time.time() - t < 180:
            ln = s.readline().decode("utf-8", "replace").strip()
            if not ln:
                if not lines:
                    print(f"  本体の返事を待っている（{time.time() - t:.0f} 秒）", flush=True)
                continue
            if "echo:" not in ln and not (rec and re.search(r"\(\d+\) (rt|mic|dev)", ln)):   # rec は会話のログも残す
                continue
            lines.append(ln)
            log.write(ln + "\n"), log.flush()
            m = re.search(r"echo: phase (\d)", ln)
            if m:
                print(f"--- {m.group(1)}: {SAY[m.group(1)]}", flush=True)
            if re.search(r"echo: rec \d+$", ln):
                print("--- 録っている（13 秒）。返事の途中で話しかけて", flush=True)
            if (m := re.search(r"echo: begin (\d+)", ln)):
                total = int(m.group(1))
                if not total:
                    sys.exit("1 秒も録れなかった。マイクが止まっていた（Realtime で話し始めてから実行する）")
                print(f"--- 録り終えた（{total / RATE:.1f} 秒分）。PC に送っている（30 秒ほど）", flush=True)
            if total and (m := re.search(r"echo: (\d+) ", ln)) and int(m.group(1)) % (RATE * 2) < 192:
                print(f"  送った {int(m.group(1)) * 100 // total} %", flush=True)
            if ln.endswith("echo: end"):
                return lines
    except KeyboardInterrupt:
        print("止めた。ここまでのログは echo_probe.log に残した（--file echo_probe.log で解析できる）")
        sys.exit(1)
    finally:
        log.close()
    sys.exit("echo: end が来なかった")


def decode(lines):
    x, clip, bad = None, None, 0
    for ln in lines:
        body = ln.split("echo: ", 1)[1]
        m = re.match(r"begin (\d+) clip (\d+)", body)
        if m:
            x, clip = np.zeros((int(m.group(1)), 4)), int(m.group(2))
            continue
        if body == "end" or re.fullmatch(r"phase \d|rec \d+", body):
            continue
        m = re.fullmatch(r"(\d+) ([A-Za-z0-9+/=]+)", body)
        try:   # USB のシリアルが字を落とした行は 0 のまま
            v = np.frombuffer(base64.b64decode(m.group(2), validate=True), dtype="<i2").reshape(-1, 4)
            x[int(m.group(1)):int(m.group(1)) + len(v)] = v
        except Exception:
            bad += 1
    if bad:
        print(f"字が落ちた行 {bad}（0 で埋めた）")
    return x, clip


def delay(mic, ref):
    n = 1 << int(np.ceil(np.log2(len(mic) * 2)))
    c = np.fft.irfft(np.fft.rfft(mic, n) * np.conj(np.fft.rfft(ref, n)), n)
    lags = np.r_[0:RATE // 2, n - RATE // 2:n]   # ±0.5 秒
    k = lags[np.argmax(np.abs(c[lags]))]
    return k if k < n // 2 else k - n


def design(mic, ref):
    """mic ≈ ref * h（h は TAPS 個、遅れ 0〜128 ms）を最小二乗で解く"""
    X = np.lib.stride_tricks.sliding_window_view(np.r_[np.zeros(TAPS - 1), ref], TAPS)[:, ::-1]
    R = X.T @ X + 1e-3 * np.eye(TAPS) * np.trace(X.T @ X) / TAPS
    return np.linalg.solve(R, X.T @ mic)


def erle(mic, ref, h):
    e = mic - np.convolve(ref, h)[:len(mic)]
    return 10 * np.log10(np.sum(mic ** 2) / max(np.sum(e ** 2), 1e-9))


def rms(v):
    return float(np.sqrt(np.mean(v ** 2)))


def frames(v):
    n = len(v) // CHUNK
    return np.sqrt(np.mean(v[:n * CHUNK].reshape(n, CHUNK) ** 2, axis=1))


def sweep(mic, ref):
    d = delay(mic, ref)
    print(f"遅れ: マイクは参照より {d / RATE * 1000:+.1f} ms（AEC のフィルターは 0〜128 ms。外れていれば消せない）")
    print(f"静かなときのマイク {rms(mic[:int(0.25 * RATE)]):.0f}")
    h0 = None
    for k, amp in enumerate(AMPS):
        s = int((0.3 + 1.3 * k + 0.3) * RATE)
        m, r = mic[s:s + RATE], ref[s:s + RATE]
        h = design(m, r)
        h0 = h if h0 is None else h0
        peak = int(np.argmax(np.abs(h)))
        print(f"大きさ {amp:5d}: 参照 {rms(r):6.0f} マイク {rms(m):6.0f}（比 {rms(m) / max(rms(r), 1):.2f}、最大 {np.max(np.abs(m)):.0f}）"
              f" 線形で消せる {erle(m, r, h):5.1f} dB  小さい音のフィルターで {erle(m, r, h0):5.1f} dB  山 {peak / RATE * 1000:.1f} ms")
    print("目安: 線形で 20 dB 以上消せれば AEC で足りる。大きい音で落ちるならスピーカーの音量かマイクのゲインを下げる")


def best(feat_echo, feat_speech, name):
    """エコーだけの 1 回分で開くのを 1 % に抑えるしきい値と、そのとき声のある 1 回分のうち開く割合"""
    if len(feat_echo) == 0 or len(feat_speech) == 0:
        print(f"  {name}: 足りない")
        return
    th = float(np.quantile(feat_echo, 0.99))
    hit = float(np.mean(feat_speech > th)) * 100
    print(f"  {name:22s} しきい値 {th:7.2f} → 声のある 1 回分の {hit:5.1f} % で開く（エコーだけで開くのは 1 %）")


def talk(x):
    mic, ref, out, gate = x[:, 0], x[:, 1], x[:, 2], x[:, 3]
    cut = lambda a, b: slice(int((a + 0.3) * RATE), int(b * RATE))   # 区切りの頭 0.3 秒は捨てる
    p1, p2, p3, p4 = cut(0, 1), cut(1, 4), cut(4, 7), cut(7, 12)
    floor = rms(mic[p1])
    th = max(4 * floor, 20)
    fm2 = frames(mic[p2])
    voiced = fm2 > th
    voice = float(np.sqrt(np.mean(fm2[voiced] ** 2))) if voiced.any() else 0.0
    echo = rms(mic[p3])
    print(f"静か {floor:.0f}  声 {voice:.0f}（声のある 1 回分 {voiced.mean() * 100:.0f} %）"
          f"  スピーカーの音がマイクに {echo:.0f}（参照 {rms(ref[p3]):.0f}、比 {echo / max(rms(ref[p3]), 1):.2f}）")
    if voice:
        print(f"声 / エコー（マイクで）: {20 * np.log10(voice / max(echo, 1)):+.1f} dB（0 dB なら同じ大きさ）")
    print(f"本体の AEC: スピーカーだけのとき {20 * np.log10(echo / max(rms(out[p3]), 1e-3)):.1f} dB 消した。"
          f"AEC の後の大きさ スピーカーだけ {rms(out[p3]):.0f} / 両方 {rms(out[p4]):.0f}")
    print(f"本体の門: スピーカーだけで {np.mean(gate[p3] == 1) * 100:.0f} % 開いた（0 がよい）、両方で {np.mean(gate[p4] == 1) * 100:.0f} % 開いた")
    if not voiced.any():
        print("声だけのところに声がなかった。--- 2 が出たら話す")
        return
    # 声だけ（2）とスピーカーだけ（3）を足して、答えのわかった重なりを作る（マイクは線形なので足し算でよい）
    n = min(p2.stop - p2.start, p3.stop - p3.start) // CHUNK * CHUNK
    m2, m3, r3 = mic[p2][:n], mic[p3][:n], ref[p3][:n]
    h = design(m3, r3)
    lin3 = m3 - np.convolve(r3, h)[:n]   # 線形のフィルター（128 ms）でエコーを消した残り（よくできた AEC の代わり）
    fr = frames(r3)
    frx = np.maximum(fr, np.r_[0, fr[:-1]])   # 本体と同じく前の 1 回分の参照も見る
    play = frx > 100
    fm3, fl3 = frames(m3), frames(lin3)
    g = float(np.median(fm3[play] / frx[play]))
    v = frames(m2) > th
    print(f"重ねて試す（エコーの経路の比 {g:.2f}。スピーカーが鳴っている 1 回分だけ。線形のフィルターは {erle(m3, r3, h):.1f} dB 消す）:")
    for gain, label in ((1.0, "そのままの声"), (0.5, "半分の声（-6 dB）")):
        fmx, flx = frames(m3 + gain * m2), frames(lin3 + gain * m2)
        sp = play & v
        print(f" {label}:")
        best(fm3[play] / (g * frx[play]), fmx[sp] / (g * frx[sp]), "マイク / エコーの見込み")
        best(fl3[play] / frx[play], flx[sp] / frx[sp], "AEC の後 / 参照")
        best(fl3[play] / fm3[play], flx[sp] / fmx[sp], "AEC の後 / マイク")


def recorded(x, lines):
    mic, ref, out, gate = x[:, 0], x[:, 1], x[:, 2], x[:, 3]
    t0 = next((int(m.group(1)) for ln in lines if (m := re.search(r"echo: rec (\d+)", ln))), None)
    events = []
    for ln in lines:
        m = re.search(r"\((\d+)\) (?:rt|dev): (.*)", ln)
        if m and t0 is not None and 0 <= int(m.group(1)) - t0 <= len(x) * 1000 // RATE + 500:
            events.append(((int(m.group(1)) - t0) / 1000, m.group(2)[:50]))
    q = RATE // 4
    fm, fr, fo = (np.sqrt(np.mean(v[:len(v) // q * q].reshape(-1, q) ** 2, axis=1)) for v in (mic, ref, out))
    g = gate[:len(gate) // q * q].reshape(-1, q)
    play = fr > 100
    k = float(np.median(fm[play] / fr[play])) if play.any() else 0
    print(f"マイクに戻る比（鳴っているところの中央）{k:.2f}")
    print("  秒   参照  マイク  AEC後  マイク/見込み  門")
    for i in range(len(fm)):
        gs = "鳴らしていない" if np.all(g[i] == 2) else f"{np.mean(g[i] == 1) * 100:3.0f} % 開"
        r = f"{fm[i] / (k * fr[i]):6.2f}" if fr[i] > 100 and k else "     -"
        print(f"  {i * 0.25:5.2f} {fr[i]:5.0f} {fm[i]:6.0f} {fo[i]:6.0f}       {r}     {gs}")
        for t, e in events:
            if i * 0.25 <= t < (i + 1) * 0.25:
                print(f"  {t:5.2f}  ** {e}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port", nargs="?")
    ap.add_argument("--file")
    ap.add_argument("--wav", default="echo_probe.wav")
    ap.add_argument("--talk", action="store_true")
    ap.add_argument("--rec", action="store_true")
    a = ap.parse_args()
    lines = open(a.file, encoding="utf-8", errors="replace").read().splitlines() if a.file else capture(a.port, a.talk, a.rec)
    x, clip = decode([ln for ln in lines if "echo:" in ln])
    print(f"録った長さ {len(x) / RATE:.2f} 秒、マイクが割れた数 {clip}")
    with wave.open(a.wav, "wb") as w:
        w.setnchannels(4), w.setsampwidth(2), w.setframerate(RATE)   # マイク・参照・AEC の後・送った音（門の後）
        sent = np.where(x[:, 3] == 0, 0, x[:, 2])
        w.writeframes(np.c_[x[:, :3], sent].clip(-32768, 32767).astype("<i2").tobytes())
    if any(re.search(r"echo: rec \d+$", ln) for ln in lines):
        recorded(x, lines)
    elif any(re.search(r"echo: phase \d$", ln) for ln in lines):   # base64 の中にも phase の字が出ることがある
        talk(x)
    else:
        sweep(x[:, 0], x[:, 1])


if __name__ == "__main__":
    main()
