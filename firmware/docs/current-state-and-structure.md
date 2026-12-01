# 現状の画面遷移・状態遷移とコード構造（2026-11-30 時点、`4f4022b`）

zclaw 導入（[zclaw-redesign-plan.md](zclaw-redesign-plan.md)）の前に、今のファームがどう動いているかをコードから書き起こしたもの。
実機では確かめていない。実機で確かめるべき点には **要確認** と書いた。

## 1. 画面遷移

ビルドに入っているアプリは 3 つだけ（`main.cpp`）: Launcher、AI.AGENT、Setup。
`app_avatar` / `app_dance` / `app_espnow_ctrl` / `app_app_center` / `app_ezdata` はソースはあるが、
`main/CMakeLists.txt:25` でビルドから外されている。

```mermaid
stateDiagram-v2
    [*] --> BootLogo: 電源投入（warm reboot でなければ）
    BootLogo --> Startup: 初期設定が済んでいない（NVS app_config/is_configed = false）
    BootLogo --> Launcher: 初期設定済み

    state Startup {
        [*] --> Welcome
        Welcome --> ServoTest: Start
        ServoTest --> WifiSetup: 完了
        WifiSetup --> Welcome: 完了（※ もう一度 Welcome に戻る）
        Welcome --> [*]: Skip
    }
    Startup --> Launcher: Skip

    Launcher --> Screensaver: 30 秒無操作
    Screensaver --> Launcher: タッチ
    Launcher --> Setup: アイコン
    Setup --> Launcher: ホームインジケータ（設定を変えた場合は warm reboot して Launcher の位置を復元）
    Launcher --> AgentMode: AI.AGENT アイコン
    AgentMode --> [*]: 戻る手段なし（電源・リセットのみ）
```

### Setup のメニュー（`app_setup.cpp`）

| 区分 | 項目 | ワーカー |
|---|---|---|
| Wi-Fi | Change Wi-Fi | `WifiSetupWorker` |
| Device | Brightness / Volume / Timezone | `BrightnessSetupWorker` / `VolumeSetupWorker` / `TimezoneWorker` |
| AI.Agent | Provider / General / Power Saving | `AgentProviderWorker`（gpt / grok / xiaozhi）/ `XiaozhiGeneralWorker` / `XiaozhiPowerSavingWorker` |
| Hardware Test | Servo / Microphone / RGB Strip | `ZeroCalibrationWorker` / `MicTestWorker` / `RgbTestWorker` |
| Account | Unbind & Reset | `AccountWorker` |
| Firmware | Version / Check for Updates | `FwVersionWorker` / `SystemUpdateWorker` |

### 気になる点（要確認）

1. **Wi-Fi 設定画面が完了しないはず。** `WifiSetupWorker` は「スマホアプリを入れる → アプリが BLE でつないでくる → Wi-Fi 情報を受け取る」流れ
   （`AppDownload → WaitAppConnection → AppConnected → Done`）。ところが Bluetooth は外してあり、
   `Hal::startAppConfigServer()` は「Bluetooth disabled」と警告するだけ（`hal_ble.cpp`）。初回起動では Skip しか抜け道がない。
   実際の Wi-Fi 設定は、AgentMode に入ったときに xiaozhi の `WifiBoard` が SoftAP の設定モード（`WifiConfigModeEnter`）に入る経路で行われていると思われる。
2. **初回起動の流れが一周して Welcome に戻る。** Wi-Fi 設定が終わっても `_is_done` にならず、Welcome を出し直す（`startup.cpp`）。Skip を押すまで終わらない。
3. **AgentMode から戻れない。** Mooncake を破棄して `Application::Run()`（戻らない）に入るため。プロバイダーを変えるには、再起動して Setup に入り直す。
4. 使われていない 5 アプリの warm reboot 番号（1〜5）が残っている。

## 2. AgentMode の中の状態遷移

AgentMode に入ると、xiaozhi の `Application` の端末状態（`device_state.h`）が全体を動かす。

```mermaid
stateDiagram-v2
    [*] --> Starting
    Starting --> WifiConfiguring: Wi-Fi 未設定（SoftAP）
    Starting --> Activating: 接続後（OTA 確認・アクティベーション）
    Activating --> Upgrading: 新しいファームあり
    Activating --> Idle
    Idle --> Connecting: ウェイクワード / 画面タップ（toggle_xiaozhi_chat_state）
    Connecting --> Listening
    Connecting --> Idle: 失敗
    Listening --> Speaking: 応答の音声が来た
    Speaking --> Listening: 話し終わり（連続会話）
    Speaking --> Idle: 話し終わり（単発）/ 終了
    Listening --> Idle: タイムアウト / 切断
    Idle --> AudioTesting: （設定から）
```

この状態に**連動して**、表示側の `StackChanAvatarDisplay::SetStatus()` が次のことをまとめて行う。
判定は**表示用の多言語文字列**（`Lang::Strings::LISTENING` など）の比較で行っている。

| 端末状態 | 表示 `SetStatus` がやっていること |
|---|---|
| Idle（STANDBY） | 口パクを止める / LED 消灯 / idle motion と idle expression の modifier を追加 / **UHD 人物追跡を ON** / カメラボタンを破棄 |
| Listening | 口パクを止める / LED を緑 / idle motion を外す / **追跡 OFF** / カメラボタンを出す |
| Speaking | 口パクの modifier を追加 / LED を青 / idle motion を外す / **追跡 OFF** |
| それ以外 | ステータス文字列を吹き出しに表示 |

ほかに表示の上に重なるもの:
- 追跡中のカメラプレビュー + 顔の PiP（`SetDetectionPreviewImage`）
- 写真の確認パネル（`ShowImageConfirmation`。MCP の撮影ツールと画面のカメラボタンから）
- 通知（`ShowNotification`）、チャットのテキスト（`SetChatMessage`）

ビート検出（待機中に音楽に合わせて LED と顔が動く）は、xiaozhi の `AudioService` の中で「ウェイクワード待ちかどうか」を見て自分で動いたり止まったりする。

## 3. コード構造の振り返り

### 3.1 ハードに届く経路が 3 通りある

```
apps / stackchan ──► GetHAL()（Hal、61 メソッド、hal_*.cpp 20 ファイル）
                        │ 31 箇所で呼ぶ
                        ▼
                     hal_bridge::（自由関数 34 個、hal/board/hal_bridge.h）
                        │
                        ▼
                     Board::GetInstance() / Application::GetInstance()（xiaozhi）
                        ▲
hal/board/*.cc ─────────┘（逆に board から GetHAL() を 9 箇所で呼ぶ）
```

- `Hal` は xiaozhi を知らない世界（Mooncake アプリ用）、`hal_bridge` はその間をつなぐ橋、という役割分担だった。
  しかし、board 側からも `GetHAL()` を呼び返しているので、依存は一方向になっていない。
- **同じことをする経路が複数ある**: LED は `GetHAL().setRgbColor()` と MCP ツール、カメラは追跡タスクと撮影ツールの両方が `board_get_camera()` を直接使う（`27c1641` で「会話中は追跡が止まるので取り合わない」とし、mutex は使われなくなったが宣言は残っている）、
  画面は `hal_bridge::display_*` と `Board::GetDisplay()` の直接キャスト。

### 3.2 方針が「表示」に埋まっている

- 「会話中は追跡を止める」「待機中は idle motion を動かす」という**本体の振る舞いの方針**が、`StackChanAvatarDisplay::SetStatus()`（表示クラス）に書かれている。
- 判定が**多言語の表示文字列の比較**。言語を変えても今は同じ文字列表から引くので壊れないが、表示の文言を変えると振る舞いが変わる危うさがある。
- 各部品が互いの状態を見て自分で止まる（追跡の `setEngaged()` を見て idle motion が止まる、`is_xiaozhi_idle()` を見て各所が分岐する、AudioService が待機中だけビート検出する）。

### 3.3 置き場所がずれているもの

- `hal_ble.cpp`（324 行）: Bluetooth は無効なのに、初期設定済みフラグ（`isAppConfiged`）の NVS 処理がここにある。
- `hal_mcp.cpp`: ツール（AI に見せる機能）が HAL に入っている。
- `stackchan/vision/person_tracker.cpp`（ロボットの層）が `hal/board`（xiaozhi の板）を直接呼ぶ。
- ビート検出が xiaozhi の `AudioService` の中（リポジトリ内で直接改変）。

### 3.4 取り込んだライブラリの管理が二重

- `xiaozhi-esp32/`（1,451 ファイル）は **git で直接管理されている**。リポジトリ内で GPT Realtime の追加やビート検出などが直接改変されている。
- 一方で `repos.json` + `fetch_repos.py` + `patches/xiaozhi-esp32.patch`（273 行）という「取得してパッチを当てる」仕組みも残っている。
  `fetch_repos.py` は「ディレクトリが無ければ clone、あればパッチを当てる」なので、今の改変と食い違う。どちらが正なのかが分からない。

### 3.5 使われていないもの

- ビルドから外された 5 アプリ（約 2,300 行）と、その warm reboot 番号
- `hal/utils/bleprph/`（ビルド対象外）
- `hal_account.cpp` / `hal_app_center.cpp` / `hal_ezdata.cpp`（アプリが外されたので、ほぼ呼ばれていない。要確認）
- `server/` の固定 IP（`47.113.125.164:12800`）に向いたアカウント処理

### 3.6 よくできている部分（残す）

- `stackchan/`（アバター・動作・modifier）: modifier を足し引きして顔と首の動きを合成する仕組みは単純で強い。**これはそのまま使える**
- `person_tracker`（UHD）: 判定と調整値が整理されていて、計測も docs に残っている
- `hal/drivers/`: 各チップのドライバーが独立している
