# 描画エンジンと見張りの映像の設計メモ（2026-12-01 の設計を縮めたもの）

元は 400 行の設計書でした。PIE の見積もり、命令列、日付つきの測定ログは、今のコードと合わなくなったので消しました（git の履歴にあります）。ここには、コードで確かめられる決めごとだけを残します。

## 描画の作り

- 2D の画面と 3D の顔は、LVGL を使わず、液晶の帯に描いて送ります。描画は mu（`agent/components/mu`）が行い、帯の行数は `agent/main/devices/devices.h` の `kBandRows`（CoreS3 と ESP-Mosaico で違う）、帯は 2 本を交互に使います。
- 2D は `agent/main/apps/text.{h,cpp}` と `ui.cpp`。字は区画 `font` の TrueType を `mu_ttf` で描きます。3D の顔は `agent/components/face3d`。
- 共有するのは「帯」と「送り方」だけです。汎用のシーングラフ、描画命令のキュー、関数ポインターの差し替えは作りません。
- 描画は main のタスクだけで行います。2 コアに分けて描く方法は使いません（CPU の合計が減らないため）。コア 1 は音声と人物追跡のために空けます。
- PIE は、広い塗りとマスクに mu が使っています（`components/mu/src/mu_pie.S`、`g_mu_pie`）。
- 描画の時間は、見積もりでは決めません。1 つずつ変えて、同じバイナリで A/B を測ってから採用します。

## 見張りの映像（`agent/main/devices/cores3.cpp`、`agent/main/net/web.cpp`）

- カメラは YUYV（320×240）のまま JPEG に符号化します。UYVY からの入れ替えはしません。
- カメラのバッファは 1 枚です。取り出せるのは「前に返した直後の 1 枚」なので、0.5 秒以上たっていたら古い画像として捨て、撮り直します（`capture()`）。
- 映像は 10 fps までです（`web.cpp` の `kFrameMs`）。
- 内蔵 RAM を空けるため、カメラの DMA バッファを半分にし（`CONFIG_CAM_CTRL_DVP_DMA_BUFFER_SIZE`）、TCP の送信バッファーを 16 KB にしています（`CONFIG_LWIP_TCP_SND_BUF_DEFAULT`）。値と理由は `agent/sdkconfig.defaults.cores3` のコメントが正です。
- Wi-Fi の送信バッファーは固定（static）にしています。理由は `sdkconfig.defaults.cores3` のコメントを見てください。

## 内蔵 RAM

空きの数字はここに書きません。`/state` の `heap` `heap_block` `heap_min` で測ります（[agent/README.md](../agent/README.md)）。新しい機能を足すときは、空きの合計と `heap_block` の両方を、くり返し動かして測ります。上限の行数・ファイル数は `tools/harness/budget.json` が正です。

## まだ試していないこと

- DMA バッファをさらに小さくする案、バスの取り合い（PSRAM・カメラ・液晶・Wi-Fi）の測定、長時間の動作。
- 顔の上にカメラ映像を重ねる PiP（採用は決まっていません）。
