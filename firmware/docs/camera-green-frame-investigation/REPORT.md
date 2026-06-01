# 調査報告書: 会話中の写真撮影失敗とカメラ緑フレーム固着

- 対象機: StackChan (ESP32-S3, GC0308 カメラ, DVP)
- 調査日: 2026-06-01
- 関連変更: person_tracker の会話状態ゲート（会話中 UHD/preview をサスペンド）
- 生ログ: 本ディレクトリ `raw_photo_bg.log`(決定的), `raw_photo_idle.log`, `raw_live_wakeword.log`
  （原本は `%TEMP%\stackchan_*.log` にも保存）

---

## 1. 問題の背景

直近の作業で、消費電力/バス競合削減のために **person_tracker（UHD人物追尾タスク）を会話中は停止**する変更を入れた。設計:

- アイドル時(STANDBY): person_tracker が稼働 → カメラを連続キャプチャ（UHD推論＋camera preview＋首振り）
- 会話中(LISTENING/SPEAKING): `setActive(false)` で person_tracker を **`ulTaskNotifyTake` でブロック（CPU 0, カメラを一切 DQBUF/QBUF しない）**
- 会話終了→idle: `setActive(true)` で再開

この on/off は `stackchan_display.cc SetStatus` の idle 判定から `hal_bridge::board_set_person_tracking_active(is_idle)` 経由で駆動。会話中に preview が割り込む/戻らない問題を解消する目的だった。

カメラのハード的制約として **DVP は `req.count == 1`（mmap バッファ単一）**。GC0308 は以前から間欠的に「緑/破損フレーム」を吐く既知の癖があり、`captureFrame` は緑判定 `looks_like_bad_green_frame`（cov(R,G)符号 ＋ 緑優勢）で弾いて最大 **12回リトライ**（各 ~30ms 待ち、写真経路は warmup=2）。

写真機能は MCP ツール 2種:
- `look_and_take_photo`: 首を向けて `settle_ms`(既定800ms) 待ってから撮影
- `take_photo`: 首を動かさず即時撮影

---

## 2. ユーザーの報告（時系列）

1. 会話状態ゲートは「期待通りに遷移」した（アイドル: preview表示＋首振り / 会話中: preview消える / 長押し終了: preview復帰）。
2. **会話中に写真を頼んだら失敗し続けた。**「リトライ何回？」
3. （バックグラウンド録画中に）一度 **撮影成功してしまった**。
4. 直後に **また失敗した**。
5. **長押しで会話終了しても camera preview が表示されなくなった。**

---

## 3. ログ抜粋（`raw_photo_bg.log`）

### 3.1 写真前 — 正常フレーム（アイドル追尾）
```
[DIAG] frame 320x240 ... sumR=15478 sumG=32543 sumB=18235 cov=532293046 ...   ← cov 正(+5.3e8), sumG~32500 = 正常
[PERF] camera_capture(raw) ... total=10.07 ...                                 ← 高速・正常
```

### 3.2 `look_and_take_photo`（首 yaw=-90 ＋ settle 800ms）= 成功
```
GPT: Execute function call: ... look_and_take_photo args={"yaw":-90,"pitch":20,"settle_ms":800,...}
HAL-MCP: look_and_take_photo: yaw=-90, pitch=20, speed=250, settle_ms=800, ...
StackChanCamera: [PERF] camera_capture warmup=2 attempt=2 ... dq=99.93 ... total=172.59   ← 最初の検証フレームで一発成功
```

### 3.3 `take_photo`（即時・settle無し）= 12/12 緑で失敗、しかも連続
```
GPT: Execute function call: ... take_photo args={"question":"この写真に何が写っていますか？"}
StackChanCamera: discard suspicious green/uniform camera frame, retry 1/12
   ... (中略) ...
StackChanCamera: discard suspicious green/uniform camera frame 12/12
StackChanCamera: failed to capture a valid camera frame after retries
StackChanCamera: discard suspicious green/uniform camera frame, retry 1/12      ← 次の試行も全滅
   ...
StackChanCamera: failed to capture a valid camera frame after retries
```

### 3.4 緑フレームの中身 = 本物の緑（sumG が倍）
```
[DIAG] frame 320x240 ... first=0x6d4b n=1600 sumR=17732 sumG=64524 sumB=16942 ...
```
正常 sumG≈32500 に対し **sumG=64524（約2倍）**。検出器の extreme_green 条件 `sumG*2 > 3*(sumR+sumB)` (129048 > 104022) で正しく緑と判定。

### 3.5 固着 — 写真後、person_tracker も全キャプチャ失敗（preview が出ない正体）
```
PersonTracker: [PERF] tracker ... capture_total=1110.93 cb_delay=0.00 stats=0.00 gate=0.00   ← 12回緑リトライ(~1.1s)で失敗, callback到達せず
StackChanCamera: failed to capture a valid camera frame after retries
PersonTracker: [PERF] tracker ... capture_total=1098.82 cb_delay=0.00 ...
StackChanCamera: failed to capture a valid camera frame after retries
   ... これが連続（カメラが緑を吐き続ける固着状態）
```

### 3.6 電源系
```
brownout / rst:0x / panic / under-voltage  → 一致なし（ログに無し）
```
**ブラウンアウト/リセットは記録されていない**。＝ 完全な電源断ではなく、センサーが緑状態に固着。

---

## 4. 原因の推測

### 主仮説（確度高）: 単一バッファ stall による緑誘発 + 固着
- DVP は `req.count==1`。person_tracker を会話中に**完全サスペンド**すると、会話の間ずっと **誰も DQBUF/QBUF しない** → センサーが単一バッファを stall（書き込み先が無い状態が継続）。
- 復帰直後（=冷えたカメラ）に撮ると緑を吐く。`look_and_take_photo` は **800ms の settle（DQBUF せず壁時計待ち）** が入るためセンサーが回復して成功。`take_photo` は即時撮影で緑を踏む。
- 重要な観察: **12回の DQBUF リトライ（各30ms待ち）では緑が晴れない**のに、**800ms settle では晴れる**。＝ リトライ回数を増やすだけでは無効。回復には壁時計時間（または連続ストリーミング）が要る。
- 変更前は person_tracker が会話中も連続キャプチャしていたため、単一バッファが常に回りセンサーが stall せず、写真も成功していた（＝今回の写真失敗は **person_tracker サスペンド変更の副作用**）。
- 連続した take_photo 失敗（rapid な DQBUF/QBUF/fail サイクル）後、緑が**固着**（person_tracker 再開後も全滅）。stall からの復帰失敗が固着に至った可能性。

### 副次的要因（要切り分け）
- `look_and_take_photo` は首を yaw=-90 → 戻すで**2回の大きなサーボ動作**を行う。既知の「サーボ電流スパイク → USB ブラウンアウト → 緑フレーム」連鎖の可能性（ただし今回ログにブラウンアウト痕は無し）。固着の引き金がサーボ電源変動か、stall 復帰失敗かは未確定。
- GC0308 のモード依存の緑（"YUV422"(0xa2)=正常 / "RGB565"(0xa6)=破損）に絡む固着の可能性。

### 否定された仮説
- 電源リセット/ブラウンアウトによる丸ごとリブート（ログに痕跡なし、uptime 連続）。
- 緑判定器の過検出（[DIAG] で sumG が実際に倍 ＝ 本物の緑、誤検出ではない）。
- §4 のトラッキング高速化が写真経路を破壊（写真経路は raw_forward=null で従来通り alloc+copy、緑 verdict も bit-identical を確認済）。

---

## 5. TODO

### 即時
- [ ] **リブート（電源入れ直し）でカメラ固着が回復するか確認**（ソフトで抜けない場合の回復手段の有無）。
- [ ] リブート後、写真**無し**の会話→長押し終了で preview が復帰するか再確認（会話ゲート単体の健全性確認 = 写真が引き金である裏取り）。

### 修正候補（優先度順）
- [ ] **A. サスペンドを「軽量カメラ keepalive」に変更**（本命）。会話中も person_tracker が **DQBUF/QBUF だけ低頻度で回す**（UHD推論・preview・首振りは停止）。単一バッファが回り続けセンサーが stall しない → 冷え/緑固着を根本回避。ユーザーの狙い（推論バス解放・首固定・preview無し）は維持。
- [ ] **B. `take_photo` にも settle を入れる**（`look_and_take_photo` 同様、撮影前に ~500-800ms の壁時計待ち）。Aの代替/併用。即時性は犠牲。
- [ ] **C. 緑固着の回復手段**: 連続 N 回失敗で **V4L2 ストリーム再起動（STREAMOFF→STREAMON）またはセンサ再init** を試みる回復パスを captureFrame に追加。
- [ ] **D. `req.count` を 2 に増やせるか検討**（DVP/esp_video が許せば、単一バッファ stall を構造的に解消）。

### 切り分け実験（原因確定用）
- [ ] リブート後、**首を動かさない take_photo だけ**を会話中に複数回 → 固着するか（=stall 復帰失敗が主因か）。
- [ ] **look_and_take_photo（首移動あり）だけ**を繰り返し → 固着するか（=サーボ電源変動が主因か）。
- [ ] 会話中に keepalive（試作A）を入れた状態で take_photo → 緑が出ないか（=stall 仮説の検証）。

---

## 6. 関連ファイル
- `main/stackchan/vision/person_tracker.cpp` / `.h` — setActive / 会話ゲート / taskLoop
- `main/hal/board/hal_bridge.cc` — `board_set_person_tracking_active`
- `main/hal/board/stackchan_display.cc` — `SetStatus` からのゲート駆動
- `main/hal/board/stackchan_camera.cc` — `captureFrame`（warmup/緑判定/12リトライ, req.count==1）
- `main/hal/hal_mcp.cpp` — `look_and_take_photo`(settle) / `take_photo`(即時)
