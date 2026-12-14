# lipsync

音から口の形を決め、それが画面に見える時刻に合わせます。何で描くかは決めないので、3D の顔でも、2D の絵でも、サーボの口でも使えます。ESP-IDF・画面・音のドライバーには依存せず、PC でもそのままコンパイルできます。

出てくるのは、`FaceMouth` の 6 つの数（開き・横幅・丸さ・唇の合わせ・歯・舌）です。描けないものは無視してかまいません（サーボなら `open` だけなど）。

| ファイル | 役割 |
|---|---|
| `include/mouth.h` | 口の形（6 つの数）と、音ごとの形の表 |
| `include/lips.h` | 音素の並び・声の大きさ・乱数から、口の形を作る |
| `lips_sanotts.cpp` | sanoTTS-jp の音素の番号ごとの口。ほかの合成エンジンでは、同じ形の `LipPhones` を 1 つ作る |
| `include/lip_aim.h` | 描く遅れを測り、見える間に鳴る音の区間を返す |

## 使い方

**音素の分かる声**（読み上げ）

1. 合成の前に `lips_track` で、音素の番号と長さから、音と同じ刻みの口の並びを作る
2. 音をためるたびに `lip_tape_put` で、その所の口を覚える。開きは声の大きさで決まる
3. 描く直前に `lip_aim` で音の区間をもらい、`lip_tape_pick` で口を取り出して描く
4. 画面に見えたら `lip_seen` に時刻を渡す。遅れを覚え、次からの狙いに使う

**音しかない声**（Realtime など）は、声の大きさを毎回 `lips_babble` に渡すだけです。

見えた時刻は、mu なら `mu_watch_row` で口の行を決めておくと、フレームの知らせ（`mu_frame_stats_t` の `watched`）に入ります。

例は、読み上げが `agent/main/voice/tts.cpp`、描く側が `agent/main/main.cpp` の `aim_mouth`、Realtime と待機が `agent/main/robot/motion.cpp` です。テストは `test/host/lips_test.cpp`。
