# 3D の顔を作る道具

実機の顔は [next/components/face3d](../../next/components/face3d) にあります。このフォルダーは、その形を作り、PC で確かめるためのものです。
設計の経緯は [face-3d-study.md](../../docs/face-3d-study.md) と [face-3d-budget.md](../../docs/face-3d-budget.md) にあります。

| ファイル | 中身 |
|---|---|
| `golden/` | 決まったデザインの保存版（[説明](golden/README.md)）。書き換えない |
| `blender/` | 形を作る Blender のスクリプトと、はじめの顔（`stackchan_face.blend`） |
| `export_face.py` | ゴールデンから、実機用の形・色・表情・服の柄（`face3d_data.cpp`）を書き出す |
| `render.cpp` | 実機と同じ描画コードを PC で動かし、絵の書き出しと、表情のモーフの検査をする |
| `lod/` | 服を着た顔を、実機向けにどこまで軽くできるか試したもの |
| `blender/make_hands.py` | 手（ミトン）の形・骨・5 つの姿勢を作り、実機用の `hand_model.h` を書き出す（[手](#手)） |

## デザインを変えるとき

1. `.blend` を変える。ゴールデンは書き換えず、写してから編集し、決まったら次の版として足す。
2. `export_face.py` で `face3d_data.cpp` を書き出す（先頭の説明に引数がある）。
3. `render.cpp` で確かめる。

**目・口・まつ毛などの動く部品は、`export_face.py` では書き出しません。** 表情の値（`face_design.py` の `POSES`）は書き出しますが、形の式は `face3d.cpp` に写してあります。`face_design.py` の式を変えたら、`face3d.cpp` も直します。
61 と 64 の光は、ゴールデンにも Blender のスクリプトにもなく、実機の描画コード（`face3d.cpp` と `raster.cpp`）だけにあります。
柄は、軸を画面の左へ 16（1 周は 512）ずらして左右に折り返し、右半分だけを持ちます。今の柄は 55 番ですが、これは仮のものです。使う柄は、まだ決まっていません。

## PC で確かめる

Git Bash で、このフォルダーから実行します（C++ コンパイラーは `zig c++`）。

```bash
mkdir -p build/out
zig c++ -std=c++17 -O2 -I../../next/components/face3d/include -I../../next/components/jscan/include render.cpp ../../next/components/face3d/*.cpp -o build/render.exe
build/render.exe build/out sheet
build/render.exe build/out morph
build/render.exe build/out hands
```

`morph` は、普段の姿とフード姿で、表情 12 種の間の 132 通りずつの移り変わりを 1 ms ずつ描き、大きく変わった画素を数えます。
細かい柄は、頭が傾くだけでも多くの画素が変わります。そのため、多く変わった 1 ms は 16 に刻んで描き直し、それでも減らないときに失敗とします。まばたき、口、暗くなるエモートの動きも調べます。
頂点か三角形の入れ物が足りず、絵が欠けたときも失敗します。

## Blender で形を見る

`golden/stackchan_golden_v2.blend`（Blender 5.3）を写して開き、`FaceControl` を選ぶと、オブジェクトプロパティの「カスタムプロパティ」にあるスライダーで、表情、まばたき、口、視線を動かせます。頭の向きは、`FaceControl` を回して変えます。

`blender/make_parts.py`（部品と衣装）、`blender/face_design.py`（表情、まつ毛、通し番号）、`blender/cloth_paint.py`（服の柄）、`blender/make_face.py`（もとの顔）から、`.blend` を作れます。すでにある `.blend` は上書きしません。

- 頭の上の乾電池は、いつも出ます。ほかの部品は、電池が見えるように置いてあります。電池を頭の横に付ける案はボツになりました。
- 部品は、アウトライナーのコレクションのチェックで出し入れします。頭頂・横・外装は、それぞれ 1 つだけ選びます。くまフードとヘッドホンは横の部品と、ミニベレー帽は頭頂の部品と一緒には使いません。
- 表情、まつ毛、衣装は、`FaceControl` のスライダーで変えます。
  - `lash`: まつ毛（1〜9 が 17〜25 番、10〜12 が 52〜54 番）。10〜12 は、笑い目だけが違い、目を開けた形とまばたきは 24 番と同じです。はじめは 10（52 番）が出ます
  - `hood`: フーディー（0 はなし、1〜5 が 44〜48 番）。着ると、頂点と肩が画面に入るように、顔も含めた全体が 0.72 倍になります。47 番だけは、肩が入るように少し上げます。ほかの部品は付けません
  - `cloth`: フーディーの柄（0 は無地、1〜3 が 55〜57 番）。どのフーディーにも使えますが、柄は 47 番で確かめました
  - `shadow`: シルエットのエモート（0〜1）。目の光、電池の目盛り、ひも、服の柄は光って残ります。フーディー以外でも使えます
  - `mouth_l` / `mouth_r`: どの表情でも、口を左右にずらします
  - `wind`: ぜんまいの回転、`battery`: 電池の残量（4 段階）、`band`: 電池の帯の色（0 は赤、1〜3 は 58〜60 番。はじめは 59）
- 使っているものの通し番号が画面に出ます（左上は表情とまつ毛、右上は部品・衣装・エモート、右下は小物）。基本の電池（26 番）の番号は出ません。**決めた番号は変えず、新しいものは最後に足します。**

| 番号 | 中身 |
|---|---|
| 1〜6 | 普通、喜び、怒り、悲しみ、疑い、眠い |
| 7・8 / 9・10 / 11・12 | ニヤリ / ぷいっ / にっこり（口が左・右にずれた表情） |
| 13〜16 | まばたき、口を開ける、口を左へ、口を右へ |
| 17〜20 | 目じりから生えるまつ毛 |
| 21〜25 | 目の輪郭を太くするまつ毛。**24 を採用**（笑い目だけは 52 を使う） |
| 26 | 乾電池（基本） |
| 27〜32 | 頭頂: ぜんまい、ボルト、ボルト 2 本、ねこ耳、ふたば、つの |
| 33〜37 | 横: 音波マーク、ヘッドセット、フィン、たれ耳、横ぜんまい |
| 38・39 | 外装: パネルライン、くまフード（40 は欠番） |
| 41〜43 | 小物: 丸めがね、ヘッドホン、ミニベレー帽 |
| 44〜48 | フーディー: とんがりローブ、ゆったりパーカー、細く高い尖塔、**先が横にたれる（47、採用）**、コブラ |
| 49 | シルエットのエモート |
| 50・51 | 喜びの口を横に広げた形（中・大）。**51 を採用**（2 は形を残すだけで、実機の「喜び」には 51 を使う） |
| 52〜54 | 笑い目を、太さの変わる 1 本の線にしたもの（目じり寄りが太い / 真ん中が太い / 目じりへ太くなり丸く終わる）。外へはねる毛はない。**52 を採用** |
| 55〜57 | フーディーの柄: ピンクとミントグリーンの蛍光ドリップ、ハーフトーン、回路 |
| 58〜60 | 電池の帯の色: 金、金茶、茶（[比較](../../docs/face-3d/blender-band.png)。赤は電池切れの警告と紛らわしいため）。**59 を採用** |
| 61 | 暗くなるエモートのときの、光る瞳と、顔に映る光。**採用** |
| 64 | 電池の金属の光と、頭のふち光・つや。**採用** |

画像: [部品](../../docs/face-3d/blender-parts.png)、[表情とまつ毛](../../docs/face-3d/blender-faces.png)、[フーディー 5 案](../../docs/face-3d/blender-hoods.png)（上から正面・斜め・シルエット）、[47 とシルエットのエモート](../../docs/face-3d/blender-hacker.png)、[笑顔 2 と 51 の比較](../../docs/face-3d/blender-smiles.png)（2 枚ずつの組で、左が 2、右が 51）、[服の柄](../../docs/face-3d/blender-cloth.png)（上から 55・56・57）、段階的に暗くなるエモートの動き（[無地](../../docs/face-3d/blender-shadow.gif)、[蛍光ドリップ](../../docs/face-3d/blender-shadow-drip.gif)）。
動画の動きは `shadow` を動かして撮ったもので、`.blend` にアニメーションは入っていません。

## 手

腕のない、浮いたミトンの手が 2 つ。`FaceInput.gesture` でしぐさを選びます（`GESTURE_NONE` なら手は出ず、今までと同じ見た目です）。
実機の描画は [hands.cpp](../../next/components/face3d/hands.cpp)、形は `blender/make_hands.py` から書き出した [hand_model.h](../../next/components/face3d/hand_model.h) です。

- 形: 手首から指先までの輪と、横から出した親指でできた 1 つのかご。指は分かれていないが、3 か所の関節（それぞれ近い関節の組）で曲がり、にぎると四角い巻きずしのようにたたまれる。手のひらは人差し指の側へ寄り、親指の付け根は指を曲げるほど、折りたたんだ指の側へふくらむ（シェイプキー `ThenarBulge`）
- 姿勢: 開く・ゆるめる・半分・にぎる・親指を立てる の 5 つ。実機では骨ごとの回りを混ぜて曲げ、点を骨に乗せて動かす。左手は右手の鏡
- 手全体は、手のひらの中ほどから小指と手の甲の側へずらした点（`HAND_PIVOT`、`.blend` の `HandPivot`）のまわりで回る
- しぐさ: 休む・手を振る・ほっぺ・ばんざい・構え（空手。右手で突き、左手を引く）・あご・口をおおう・目をおおう・親指を立てる。手のひらをまっすぐ手前に向けると「止まれ」「いや」の手になるので、どのしぐさも腕をひねって、手のひらを内側へ向けている
- 位置は ESP-Mosaico（480x480 に 1.6 倍）の画面で決めた。320x240 では画面が低いので、休む・あご・構えの下の手は、ほとんど画面の下に隠れる

形を変えるとき（`blender/` で、Git Bash から）:

```bash
blender --background --factory-startup --python make_hands.py -- build/hands.blend build/renders
python hands_sheet.py build/renders build/hands.png   # 5 姿勢 x 4 向きの表（1A〜5D）
HANDS_EXPORT=../../../next/components/face3d/hand_model.h blender --background --factory-startup --python make_hands.py -- build/hands.blend build/renders
```

Microsoft Store の Blender は、`run_blender.ps1 make_hands.py build\hands.blend buildenders`（PowerShell）で動かします。`stackchan_hands.blend` は、決まった形を書き出したものです。
