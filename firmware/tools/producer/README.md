# Producer のループ

Producer（Claude の道具 `produce`）は、ESP-Mosaico が 6 本のループを混ぜて Opus にし、Guition のスピーカーで鳴らす。画面も ESP-Mosaico が作って送る。PC は、ループを区画に書くときにだけ使う。混ぜ方と画面は `agent/components/draw/groove.cpp`、鳴らすのは `agent/main/net/loops.cpp`。

## ループを書く

- 素材: D1solo.wav、D2solo.wav（ドラム）、B1solo.wav、B2solo.wav（ベース）、K1solo.wav、K2solo.wav（鍵盤）。各 48 kHz、モノラル 16 bit PCM、8 秒（120 BPM の 4 小節）。小節の頭をそろえる。
- Python 3.11 以上で `pip install numpy av` を入れ、次を実行する。

```powershell
python firmware/tools/producer/pack.py <素材のフォルダー> loops.bin
python firmware/agent/mosaico_usb_send.py flash 0xf10000=loops.bin
```

区画 `loops`（0xf10000、960 KB）は `agent/partitions.csv` にある。この区画を足す前のファームが入っているときは、一度 `flash_mosaico.ps1` で区画の表ごと書く。ループがなければ、`produce` は Claude に渡さない。

## 使う

Guition を Drawing（svglink v7・music 対応）で ESP-Mosaico と直につなぐ（`agent/README.md` の「Guition と直につなぐ」）。「夜っぽい chill にして、3層で、文字は夜行」のように頼むと、Claude が `produce` を呼ぶ。mood は funk、chill、pop、dream、stop、energy は 1（鍵盤）、2（ベースも）、3（ドラムも）、text は 1〜12 字。鳴っていれば次の小節の頭で替わる。Producer の画面を触ると、本体の入力欄とキーボードが開く。

約 328 秒ごとに曲を頭から作り直すので、そこで短く途切れる。`robot_music` で曲を頼むと、ループは止まる。
