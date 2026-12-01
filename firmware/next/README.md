# 新しい StackChan のファーム（zclaw 版、xiaozhi なし）

設計は [zclaw-redesign-plan.md](../docs/zclaw-redesign-plan.md) §15、状態と遷移は [spec/stackchan.qnt](../spec/stackchan.qnt) が正です。
QEMU（ESP32-S3）と実機（M5Stack CoreS3 + StackChan の胴体）で動きます。**声・エージェントはまだありません。** 3D の顔と首の連動は、実機で負荷と首の動きを測りました（画面の見え方は、まだ人の目で確かめていません）。 いま動くのは次のところです。
- 状態の遷移（`components/sc_core`）
- 資源を止める・始める順番と、首・LED・表情の持ち主の受け渡し（`main/mode.cpp`）
- 3D の顔（`components/face3d`）。Avatar 画面で、起きていて、セントリーモードではないときに出す。まばたきし、ときどき笑う。10 fps まで（実機で 1 枚 約 59 ms、通信中は約 67〜82 ms）。感情の指定、口の動き、電池の残量、ハッカーの服は、まだ状態とつないでいない（描画の部品にはある）
- 顔と首の連動（`main/robot/motion.cpp`）。待機中は左右と上を見る。1 つの狙いを、目、頭、首の順に追いかける
- 本体の画面（`main/apps/ui.cpp`）。いまは初期設定の画面で、Telegram の準備の手順を 1 ページずつ出す。320×240。LVGL は使わず、320×10 の帯ごとに描いて送る（実機は 2 枚を交互に使う）。日本語フォントは `../components/jp_font`（20 px、4,149 字。JIS 第 1 水準の漢字はすべて、第 2 水準は約 16%）

| 置き場所 | 中身 |
|---|---|
| `main/main.cpp` | 起動の順番と、UART の口（1 行 1 イベント。形式は `components/sc_console`）。画面には、2D の画面か顔を出す |
| `main/mode.cpp` | 状態が変わったら、何を止めて何を始めるか（§15.2 決まり 3） |
| `main/apps/ui.cpp` | 本体の画面。状態を見て描く。初期設定の入力待ちの間は Telegram の手順（7 ページ）。ページ送りは、いまは UART の `guideNext` / `guidePrev` だけ（タッチは未対応） |
| `main/apps/text.cpp` | 帯に矩形と文字を描く。フォントのデータの形は `components/ui_font` |
| `components/face3d/` | 3D の顔の描画。形を作る道具と PC での確かめ方は [tools/face3d](../tools/face3d/README.md) |
| `main/devices/` | ハードの入口。実機は `cores3.cpp`（電源・液晶・タッチ・カメラ・首のサーボ）、QEMU は `qemu.cpp` |
| `main/net/` | 実機の通信。Wi-Fi と設定（`net.cpp`）、ブラウザのページと映像（`web.cpp`）、Telegram の写真（`tg.cpp`）、Tailscale（`tailnet.cpp`） |
| `main/voice/` `main/robot/` | 音声・ロボットの入口。`robot/motion.cpp` が顔と首の動きを決め、`robot.cpp` が持ち主に合わせて両方に伝える（下の「動きを足す」）。ほかは空の実装で、切り替えるたびに `dev: <名前>=<値>` をログに出す |

## 動きを足す

動きは `main/robot/motion.cpp` の表に書きます。**顔と首は、別々に書きません。** 1 行が動きの 1 区切りです。

```cpp
// 秒, 左右, 上下, 首を使う割合, 表情
{4, -26, 6, 0.5f, FACE_NEUTRAL},   // 向かい合って見て左・少し上を、頭と首で半分ずつ使って見る
{2, 16, -4, 0, FACE_NEUTRAL},      // 首は動かさず、顔と目だけでちらっと見る
```

- 角度は、動きの中心からの度数です。左右は、向かい合って見たときの右が正、上下は上が正です。中心は、スマホで最後に決めた首の向きです（再起動すると正面に戻ります）。
- 首がまだ届いていない分は、顔が先に向きます。首が届くと、その分だけ顔は正面に戻ります。スマホで首を動かしたときも同じです。
- 首と表情は、仕様で決まった持ち主だけが動かします。今の待機の動きは、持ち主が `IdleAnim` のものだけを動かします。新しい動きを足すときは、`MotionClip` と表に加え、`robot.cpp` でいつ使うかを決めます。
- 首の範囲は、左右 ±90°、上下 14〜30° です。**上下は 14° より下げないでください。** この本体の首は約 12° で止まり、それより下を目標にすると、サーボが押し続けて負荷がかかります。別の本体で使うときは、測り直してください。
- 見張りを始めると、首は動きの途中の向きから、決めた向きに戻ります（見張り中の首の指令は、これとスマホの操作だけ）。映像の比べは、始めてから 3 秒後に始めます。
- 動きを変えたら、`bash firmware/test/host/run.sh` を回します（動きのテスト `motion_test.cpp` も一緒に動きます）。

## 実機で動かす

```powershell
pwsh -File firmware/next/flash.ps1 -Port COM9
```

```powershell
pwsh -File firmware/next/provision.ps1 -Port COM9
```

1 つ目でビルドして書き込み、2 つ目で設定（Wi-Fi・Telegram・Tailscale）を入れます。設定は自分で打ちます。空のまま Enter を押した項目は変わりません。Wi-Fi は、元のファームの設定が残っていればそれを使います。
値は本体の NVS に暗号化せずに入ります。

ブラウザで `http://<本体の IP>/` を開くと、映像を見たり、首を動かしたり、見張り（セントリーモード）を始めたりできます。見張りの間は、本体の画面にこの URL の QR コードが出ます。
**ページにパスワードはありません。** 同じ Wi-Fi にいる人と、tailnet の ACL で許した人は誰でも使えます。ルーターのポートは開けないでください。

### Tailscale

1. Tailscale の管理画面の Settings → Keys で auth key を作る。1 回だけ使える（Reusable を付けない）、期限の短いものでよい。Ephemeral は付けない（本体の電源を切ると登録が消えるため）
2. `provision.ps1` を動かし、「Tailscale の auth key」に入れる
3. 管理画面の Machines で `stackchan` の key expiry を無効にする
4. 管理画面の Access controls で、使う人から本体への TCP 80（ページと操作）と 81（映像）を許す。タグを使うなら、先に `tagOwners` に書いてから、Machines で本体に付ける（すべての機器に許しているなら要らない）

   ```json
   "tagOwners": { "tag:stackchan": ["autogroup:admin"] },
   "grants": [
     { "src": ["autogroup:member"], "dst": ["tag:stackchan"], "ip": ["tcp:80-81"] },
   ],
   ```

   すでにある `tagOwners` と `grants` には、中身だけを足す。許可は足し算なので、ほかに広い許可があればそれも効く
5. Tailscale を入れたスマホで、Machines に出ている `100.x.x.x` を使って `http://100.x.x.x/` を開く

部品は [microlink](https://github.com/CamM2325/microlink) 2.3.0（ベータ版）です。microlink の設定用サーバーと OTA は入れていません。auth key が空なら Tailscale は動きません。
tailnet につながったかは `http://<本体の IP>/state` の `tailnet` で分かります。再起動してから開けるようになるまで、15 秒ほどかかります。
`tailnet` が `true` なのに開けないときは、80 と 81 の許可を確かめてください。許可のない通信は、エラーを返さずに捨てます。

## PC で確かめる

```powershell
pwsh -File firmware/test/qemu/run.ps1
```

次の 3 つを順に行います。どれか 1 つでも食い違えば落ちます。
1. PC のテスト（`test/host/run.sh`）
2. このファームのビルド
3. QEMU で起動して、Quint のトレースを UART で流す。比べるのは次の 2 つです
   - 状態が仕様と一致すること
   - `dev:` のログが状態の資源と首・LED・表情の持ち主に一致すること。`ui:` のログが、手順のページと、顔を出すかどうかに一致すること

`$env:SIM=100` を付けると、ランダムなトレース 100 本も流します。
`$env:QEMU_SHOTS` にフォルダーを指定すると、手順の各ページの画面を PNG で保存します。

画面に出す字は、先に `test/qemu/check_glyphs.py` がフォントにあるかを確かめます（ない字は画面で消えるだけで、エラーにならないため）。
元のフォントになかった半角スペース・`"`・全角スペースなどは、`jp_font` の中で同じ書体から補っています（`components/jp_font/CMakeLists.txt`）。

手で動かすときは `-Interactive` を付けます。QEMU が起動して、本体の液晶が窓に出ます。この端末から UART にイベントの名前を打てます。後ろの引数は省略できます（`wake`、`otaDone 1`）。手順のページは `guideNext` / `guidePrev` で送ります。

```powershell
pwsh -File firmware/test/qemu/run.ps1 -Interactive
```

- 必要なもの：ESP-IDF v6.0.1（`C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1` を読み込む）と、QEMU
- QEMU は `python $env:IDF_PATH\tools\idf_tools.py install qemu-xtensa` で入ります
- 起動したときは未設定として扱うので、最初は Onboarding 画面です。QEMU では設定（NVS）を読みません
- QEMU の仮想液晶は、1 枚に約 350 ms かかります。イベントを待たせないように、QEMU では入力が 1 秒途切れてから顔を描きます。顔の速さは QEMU では分かりません
- QEMU を `-nographic` で起動すると、画面の描き込みで止まります。仮想液晶は、QEMU が画面を更新するまで次の描き込みを待つからです。テストでは SDL を表示先なし（`SDL_VIDEODRIVER=dummy`）で使っています

## Telegram

初期設定の画面に、手順を 7 ページで出します（`main/apps/ui.cpp`）。詳しい図入りの手順書は [docs/telegram-setup.html](../docs/telegram-setup.html) です。2 つは同じ流れにそろえています。トークンと chat ID は `provision.ps1` で入れます。いま Telegram でできるのは、見張り中に動きが止まったことを写真つきで知らせることだけです。
