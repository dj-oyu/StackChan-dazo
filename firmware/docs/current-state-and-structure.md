# 旧ファーム（xiaozhi 版）の画面遷移と状態遷移

旧ファーム（`firmware/main`）の参考。新しいファームは [../agent/README.md](../agent/README.md) と [../spec/README.md](../spec/README.md)。

コードから書き起こしたもので、実機では確かめていない。

## 1. 画面遷移

ビルドに入っているアプリは 3 つだけ（`main.cpp`）: Launcher、AI.AGENT、Setup。ほかのアプリはソースだけあり、ビルドから外されている。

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

Setup のメニュー（`app_setup.cpp`）: Wi-Fi、Device（明るさ・音量・時刻）、AI.Agent（プロバイダー・一般・省電力）、Hardware Test（サーボ・マイク・RGB）、Account、Firmware。

AgentMode から戻れない（Mooncake を破棄して `Application::Run()` に入るため）。プロバイダーを変えるには、再起動して Setup に入り直す。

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

ビート検出（待機中に音楽に合わせて LED と顔が動く）は、xiaozhi の `AudioService` の中で「ウェイクワード待ちかどうか」を見て自分で動いたり止まったりする。
