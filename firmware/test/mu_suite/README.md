# mu の測りもの（ESP32-S3 / ESP32-S31）

StackChan と同じ mu（`agent/components/mu`, `mu_ttf`）と face3d を、液晶の代わりの panel に描いて、
場面ごとの時間と絵の CRC をエミュレーター（esp-emu）で取る。mu に手を入れたら、これで遅くなっていないか・絵が変わっていないかを見る。

```powershell
pwsh -File firmware/test/mu_suite/build.ps1      # S3（IDF 6.0.1）と S31（IDF 6.2）をビルドし、merged_flash.bin を作る
python firmware/test/mu_suite/run.py             # esp-emu で S3 core 1、S31 core 0 / core 1 を動かし、baseline.json と比べる
python firmware/test/mu_suite/run.py --trace     # タスクごとの CPU 時間と重い関数（results/trace_*.json、Perfetto で開く）
python firmware/test/mu_suite/run.py --update-baseline   # 絵を変えたと分かっているとき
```

- 場面: 塗り・縦のグラデーション・角丸・半透明・字（色だけ変える / 文を入れ替えて折り返し直す）・一部だけ動く・顔・フードと手を振る顔。
  大きさは S3 が CoreS3 と同じ 320x240（帯 10 行）、S31 が ESP-Mosaico と同じ 480x480（帯 8 行、2 画素そろえ）。
- 液晶の代わりの panel は、帯を PSRAM の写し絵に写すだけ。mu は実機と同じ GRAM の道（帯を描いて、バイトを入れ替えて送る）を通る。
  CRC はその写し絵の最後の 1 枚のもの。
- 時間は esp-emu の中の時間。ESP-Mosaico の顔は実機の 35〜37 ms に対して 30.8 ms と 15% ほど速いが、毎回ほぼ同じなので、
  前との比べには使える。実際の速さは実機で見る。
- S31 は mu のタスクを core 0（PIE なし）と core 1（PIE で幅の広い塗り）で 1 回ずつ動かし、絵が同じことも確かめる。
- esp-emu は WSL の Ubuntu に入れる（Linux 版しかない）。置き場所が違えば `MU_SUITE_EMU` に書く。
