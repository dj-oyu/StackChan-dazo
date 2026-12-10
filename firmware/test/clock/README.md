# 実機のクロックで face3d を測る（ESP32-S3 = CoreS3 / ESP32-S31 = ESP-Mosaico）

esp-emu の時間は PSRAM やキャッシュ、分岐の遅れを写さないので、速さの判断は実機のクロックで行う。

```powershell
pwsh -File firmware/test/clock/build.ps1 -Chip esp32s3 -Port COM9      # ビルドして CoreS3 に書く
python firmware/test/clock/run.py esp32s3 COM9                         # 次の 1 周を読み、results/esp32s3.txt に保存してまとめる
python firmware/test/clock/run.py esp32s3 --file results/esp32s3.txt --show "fill<1>"   # 関数の全部の命令をクロックつきで
```

板は次の 3 つをくり返し出す（1 周 70 秒ほど）。

1. 命令ごとの遅れ: 同じ命令を 64 個並べた 1 個あたりのクロック（dep は前の答えを使う = 遅れ、ind は使わない = 間隔）。
2. 顔を 60 枚描くクロック（face3d_update と face3d_band）。S3 は性能カウンターで、命令数と止まった理由ごとのクロックも
   （分岐で空いた分 bubbles_cti、前の答えを待った分 bubbles_reg_dep、割り算 i_stall_div、メモリ d_stall_*）。
3. 描いている間、37.3 us ごとのタイマー割り込みで、そのとき実行していた命令の番地を集める（16 万個）。run.py が ELF と
   ROM の ELF で関数と命令に引き当て、1 枚あたりのクロックに直す。割り込みの分（1 割ほど）も含む。

顔は mu_suite と同じ決まった刻みで動かすので、毎回同じ絵を描く。帯は実機と同じ大きさ（S3 10 行、S31 8 行）で、コア 0 で描く。
CoreS3 は USB のシリアル（COM9）、Mosaico は UART0（GPIO58/59。COM4 の CH340）に出す（Mosaico の USB 端子は USB-Serial-JTAG に
つながっていない）。Mosaico に書くときは毎回 BOOT を押しながらリセットする（アプリから ROM の書き込み待ちに入れても、
USB も UART0 も応答しなかった）。
