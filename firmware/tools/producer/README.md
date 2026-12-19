# USB Producer

Guition と ESP-Mosaico を同じ PC に USB 接続する。Mosaico はこのブランチのファーム、Guition は svglink v7・800×480・music 対応の Drawing を使用。PC で 120 BPM の音源を合成し、Guition へ Opus と描画データを送る。

## 準備

- Python 3.11 以上と Node.js 22 以上を用意。Windows の start.cmd は初回に仮想環境と numpy、av、pyserial を入れる。
- 同じ版の Guition プロジェクトを用意し、signage フォルダーの親を環境変数 GUITION_ROOT に指定。signage/tool/draw.mjs、lint.mjs と signage/bin の render.wasm、jp_sans.ttf が必要。
- このディレクトリに D1solo.wav、D2solo.wav（ドラム）、B1solo.wav、B2solo.wav（ベース）、K1solo.wav、K2solo.wav（鍵盤）を置く。各素材は 48 kHz、モノラル 16 bit PCM、8 秒。小節の頭をそろえる。
- シリアルモニターを閉じ、USB のシリアル番号を設定する。COM 番号は自動検索。

```powershell
python -m serial.tools.list_ports -v
$env:GUITION_ROOT = 'C:\path\to\Guition'
$env:GUITION_SERIAL = 'Guitionのシリアル番号'
$env:MOSAICO_SERIAL = 'Mosaicoのシリアル番号'
.\start.cmd --demo --seconds 26
```

通常起動は引数なし。Guition をタップすると、設定済みで待機中の Mosaico に文字入力が開く。「夜っぽい chill にして、3層で、文字は夜行」などと送信する。Ctrl+C で終了。

produce の引数は mood（funk、chill、pop、dream、stop）、energy（1 鍵盤、2 ベース追加、3 ドラム追加）、text（1〜12 文字）。変更する項目だけ指定する。約 328 秒ごとのストリーム再開で短く途切れる可能性がある。

素材と描画環境を用意した後、仮想環境で python check.py を実行すると実機を使わずタップ中継、連打抑制、停止を検査できる。
