# 再設計案2 — xiaozhi を外し、zclaw 由来のエージェント中心で組み直す

作成: 2026-11-30 / 状態: 設計案（未着手、決定事項は §10）/ 対象: `firmware/`（app・server・remote は §8）

> **構成は §15 の簡素版が正。** §4（4 層 + EventBus）、§5 のディレクトリ案、§14 の ActivityManager / ResourceArbiter / 3 領域 / 層の仕組みは、
> やりたいことに対して重すぎたので §15 で置き換えた（経緯として残す）。現状のコードの状態遷移と構造は [current-state-and-structure.md](current-state-and-structure.md)。
>
> **状態遷移の正は Quint の仕様 [`firmware/spec/`](../spec/README.md)**（`stackchan.qnt` 1 つ。C の中心部 `components/sc_core` はこれを写したもので、PC 上でトレースを再生して一致を確かめる）。
> §15.4 の「写真と音は Idle まで待たせる」は、仕様では `TBusy` を返す形に変えた。

行数は `wc -l` の実測、見積もりは構造からの概算（±30% 程度）。

---

## 1. 目的と前提

- StackChan を **本体だけで動く常駐エージェント**にする。中心は zclaw（tnm/zclaw v2.13.0, MIT, C）由来の
  エージェント核（LLM ループ・記憶・スケジューラ・ツール登録）。
- 音声会話（GPT / Grok Realtime）、Telegram、スマホアプリ、ESP-NOW リモコンを**同じ核の入出力チャンネル**として扱う。
- xiaozhi-esp32（約 9 万行、リポジトリ内に直接改変済みで同梱）への依存をなくし、必要な部分だけ自前化する。

## 2. 現状アーキテクチャの要点

```
app_main
 ├─ GetHAL().init()            … xiaozhi の Board::GetInstance() で HW 初期化
 ├─ Mooncake ループ (Launcher / AiAgent / Setup アプリ)
 │    └─ AI Agent を選ぶと isAgentRuntimeStartRequested() → ループを抜ける
 ├─ Mooncake を破棄
 └─ startRequestedAgentRuntime()  … Application::Run()（戻らない）
       xiaozhi Application = 状態機械 + AudioService + Protocol + McpServer + OTA + Display
```

問題点:
1. **2 フェーズ起動**。エージェントを起動すると UI シェルを捨てて戻れない。常駐エージェントと両立しない。
2. **中心が xiaozhi `Application`**。音声・通信・ツール・画面の所有者が全部そこにあり、zclaw の入れどころがない。
3. ツール登録が 2 系統（xiaozhi `McpServer`、Realtime 側の `AddStackChanFunctionTools`）に分かれている。zclaw を足すと 3 系統になる。
4. board 層（`main/hal/board/`, 約 4.1k 行）が xiaozhi の `Board` / `WifiBoard` / `LvglDisplay` / `Camera` / `AudioCodec`
   基底クラスの継承で書かれている。

## 3. xiaozhi が担っている機能と代替

| xiaozhi の機能 | 現在の使われ方 | 案2での扱い | 代替 / 新規量 |
|---|---|---|---|
| `Board` / `WifiBoard` | `stackchan.cc` が継承。PMIC(AXP2101)・AW9523・FT6336・バックライト | **自前 `Platform` に置換** | 新規 約 600 行（既存の I2C デバイスクラスはほぼ流用） |
| `LvglDisplay` + lvgl port | `StackChanAvatarDisplay` が継承。72 箇所で `Display` 参照 | **自前 `DisplayService`**（lvgl 9.4 + esp_lvgl_port 直） | 新規 約 500 行、`stackchan_display.cc` 改修 |
| `Camera` 基底 | `StackChanCamera` が継承（esp_video V4L2） | 基底を自前の小さな IF に | 改修 約 150 行 |
| `AudioCodec` | `CoreS3AudioCodec`（AW88298 + ES7210） | 基底を自前 IF に。esp_codec_dev 直 | 改修 約 100 行 |
| `AudioService` | マイク→AFE→WakeNet→Opus、再生キュー、リサンプル | **自前 `AudioPipeline`**（esp-sr 2.3 AFE+WakeNet、esp_audio_codec 直） | 新規 約 1,200〜1,500 行 |
| WakeNet カスタム語 | `CONFIG_SR_WN_WN9_HISTACKCHAN_TTS3`（Hi StackChan） | **そのまま**（esp-sr のモデル） | 0 |
| `Protocol` / websocket / mqtt | xiaozhi サーバー向け | **廃止**（xiaozhi.me 連携をやめる場合。§9 未決1） | −670 行 |
| `GptRealtimeProtocol` | GPT / Grok Realtime（WSS、Opus⇔PCM、function call） | **`VoiceChannel` として移植** | 1,493 行を移植・整理 → 約 1,200 行 |
| `McpServer` | `hal_mcp.cpp` の首・カメラ・LED・リマインダー | **統合 `ToolRegistry` に置換** | 新規 約 400 行 |
| `Application` 状態機械 | idle / listening / speaking / connecting | **`SessionManager`**（核の一部） | 新規 約 500 行 |
| `Settings` | NVS ラッパ（35 箇所） | 自前（ほぼ同 API、薄い） | 新規 約 120 行 |
| `Assets` | esp_mmap_assets（フォント・絵文字・音） | esp_mmap_assets 直 | 新規 約 150 行 |
| `Ota` | HTTP OTA | zclaw `ota.c` + esp_https_ota | 流用 約 200 行 |
| `WifiManager` / esp-wifi-connect | SoftAP 設定 | **78/esp-wifi-connect は単体コンポーネントとして残す** | 0〜100 行 |
| 各種ボード定義（95 種）、LCD/タッチドライバ多数 | 未使用 | **削除** | − |

`idf_component.yml` も CoreS3 に必要なものだけに絞る（lvgl, esp_lvgl_port, esp_lcd_ili9341, esp_lcd_touch_ft5x06,
esp_codec_dev, esp-sr, esp_audio_codec, esp_audio_effects, esp_video, esp32-camera?, esp_mmap_assets, led_strip,
cjson, esp-wifi-connect, button）。

## 4. 新アーキテクチャ

```
┌──────────────────────────── L4 チャンネル ────────────────────────────┐
│ VoiceChannel     TelegramChannel   AppChannel(WS)   RemoteChannel   Serial │
│ (GPT/Grok RT)    (zclaw 由来)      (hal_ws_avatar)  (ESP-NOW)       (dev)  │
└──────────┬───────────────┬──────────────┬───────────────┬──────────────────┘
           ▼               ▼              ▼               ▼
┌──────────────────────── L3 エージェント核 (agent_core) ───────────────────┐
│ EventBus ─ SessionManager ─ TextBrain(zclaw agent/llm) ─ Memory ─ Scheduler│
│            ToolRegistry（唯一のツール登録）  Policy / RateLimit / HttpGate │
└──────────┬────────────────────────────────────────────────────────────────┘
           ▼
┌──────────────────────── L2 ロボットサービス ──────────────────────────────┐
│ Avatar(+modifiers)  Motion/Servo  PersonTracker(UHD)  Beat  Led  Reminder │
└──────────┬────────────────────────────────────────────────────────────────┘
           ▼
┌──────────────────────── L1 プラットフォーム ──────────────────────────────┐
│ Platform(PMIC/IO/Touch/RTC/IMU) DisplayService AudioPipeline Camera Net   │
│ Settings Assets OTA                                                       │
└───────────────────────────────────────────────────────────────────────────┘
UI シェル（Mooncake アプリ群）は L2/L3 と常に共存し、破棄しない。
```

### 設計上の決定

**D1. 1 フェーズ起動。** `app_main` は Platform → サービス群 → agent_core → チャンネル → Mooncake の順に起動し、
どれも戻らない作りをやめる。「AI Agent アプリ」は核を起動するスイッチではなく、**音声セッションを前面に出す画面**になる。
Telegram と Scheduler は UI の状態に関係なく常駐する。

**D2. 頭脳は 2 つ、道具と記憶は 1 つ。**
- 音声は Realtime モデルが頭脳（低遅延のため）。テキスト（Telegram・アプリ・cron）は TextBrain（zclaw の agent/llm、
  Anthropic / OpenAI / OpenRouter / Ollama）が頭脳。
- 両者は **同じ ToolRegistry と Memory** を使う。Realtime のセッション開始時に Memory の要約を instructions に注入し、
  `memory_set` / `schedule_*` ツールも Realtime に公開する。音声で「明日 7 時に起こして」→ Scheduler に入る。
- cron 発火時: 音声セッション中なら `SendUserTextItem` で Realtime に話させる。非セッション時は TextBrain が処理し、
  結果を Telegram へ送る＋画面表示＋効果音（必要なら短い Realtime セッションを開いて読み上げる。§9 未決3）。

**D3. ToolRegistry（C++、C ABI 付き）。**
```cpp
struct ToolDef {
  const char* name; const char* description; const char* input_schema_json;
  uint32_t visibility;   // kVoice | kText | kUserOnly
  uint32_t exec;         // kInline | kWorker（重い処理: 撮影・首振り待ち）
  ToolFn fn;             // bool(const cJSON* in, ToolResult& out)
};
```
- xiaozhi `McpServer` 互換の薄いアダプタで `hal_mcp.cpp` の既存ツールを移す。
- zclaw 側の `tools_execute()` / `tools_get_all()` は C ABI でこの registry を呼ぶよう差し替える。
- Realtime の function 定義と zclaw の tools 配列は、どちらも registry から生成する。
- 実行はツール用ワーカタスク 1 本に直列化し、首・カメラの同時操作を防ぐ。

**D4. 保存先。** NVS（現在 16KB）は設定専用にして 64KB へ拡張。Memory・cron・ユーザー定義ツールは
**LittleFS パーティション（例 256KB）**へ移す（zclaw の memory/cron/user_tools の保存層を差し替え）。
パーティション変更なので USB 再フラッシュが 1 回必要（assets 0x1d0000 のうち未使用分 約 0.8MB から捻出）。

**D5. メモリ配置。** 内蔵 SRAM は Wi-Fi・DMA・LVGL 描画バッファ・AFE のために空ける。
zclaw の static 大バッファ（応答 16KB、要求 12KB、履歴など）と Realtime の音声バッファは `EXT_RAM_BSS_ATTR` /
`heap_caps_malloc(MALLOC_CAP_SPIRAM)` で PSRAM へ。mbedTLS はすでに PSRAM 確保（`MBEDTLS_EXTERNAL_MEM_ALLOC=y`）。

**D6. TLS 同時接続の管理。** zclaw の `http_gate` を全体共通にして、TextBrain と Telegram の HTTPS を直列化する。
Realtime の WSS は別枠で常時 1 本。上限は **同時 2 本**（WSS 1 + HTTPS 1）を目標に計測する。
Telegram ロングポーリングは音声セッション中は間隔を延ばす。

**D7. タスクとコアの割り当て（目標）。**

| タスク | コア | 優先度 | 備考 |
|---|---|---|---|
| AudioPipeline 入力（AFE/WakeNet） | 0 | 8 | 内蔵 SRAM 必須 |
| Audio 出力 / Opus | 0 | 7 | |
| VoiceChannel（WSS） | 0 | 5 | |
| agent_core（TextBrain） | 0 | 4 | スタック 8KB → PSRAM スタック可 |
| Telegram / Scheduler | 0 | 3 | |
| ToolWorker | 1 | 4 | |
| PersonTracker（UHD） | 1 | 2 | 現状どおり |
| stackchan 更新 / LVGL | 1 | 3 | 現状どおり |

**D8. 設定項目の一本化。** APIキー・モデル・Telegram トークン・許可する chat ID は、Kconfig を初期値として
NVS に保存する。設定画面（`app_setup`）・アプリ・シリアルのどこからでも書き換えられるようにする。
zclaw の `provision.sh` は使わない。

## 5. ディレクトリ構成案

```
firmware/
  main/
    main.cpp                    … 1 フェーズ起動
    platform/                   … L1: board/ を置換（pmic, io_expander, touch, backlight, rtc, imu）
      display/                  … DisplayService + StackChanAvatarDisplay
      audio/                    … AudioPipeline, CoreS3AudioCodec, wake word
      camera/                   … StackChanCamera
      net/ settings/ assets/ ota/
    robot/                      … L2: 旧 stackchan/（avatar, motion, modifiers, vision, addons）をそのまま移動
    agent/                      … L3: session_manager, tool_registry, tools/（robot_tools.cpp 等）, memory_store
    channels/                   … L4: voice/（realtime 移植）, telegram/, app_ws/, remote_espnow/
    apps/                       … UI シェル（Mooncake）。app_ai_agent は「音声画面」に
    drivers/                    … BMI270, FTServo, PY32, Si12T, PCF8563（現 hal/drivers を移動）
  components/
    zclaw_core/                 … zclaw の agent/llm/memory/cron/ratelimit/http_gate/telegram を選択ビルド（repos.json + patch）
    uhd_detect/ jp_font/ esp-now/ mooncake*/ smooth_ui_toolkit/ ArduinoJson/
  （xiaozhi-esp32/ は削除）
```

## 6. 変更量

### 自前コード（`firmware/main`、約 2.4 万行）の行き先

| 区分 | 対象 | 行数 |
|---|---|---|
| **ほぼ無変更（移動のみ）** | `stackchan/`（アバター・動作・modifiers・人物追跡）、`hal/drivers/` 自前分、`uhd_detect` | 約 7,500 |
| **軽い改修**（include と HAL 呼び出しの付け替え） | `apps/`（setup 以外）、`hal_servo/imu/rtc/io_expander/head_touch/espnow/ezdata` | 約 6,000 → 変更 約 800 |
| **大きく改修** | `hal/board/*`（display・camera・codec・stackchan.cc）、`hal.cpp/.h`、`hal_mcp.cpp`、`hal_network`、`hal_ota`、`hal_ws_avatar`、`audio.cpp`、`app_setup`（3.2k）、`app_ai_agent` | 約 8,500 → 変更 約 5,000 |
| **削除** | `agent_runtime/`（3 runtime）、`utils/bleprph`（既にビルド対象外）と `hal_ble` の BLE スタブ部分（NVS ヘルパーは Settings へ移す）、`compat/` | 約 1,500 |

### 新規コード

| モジュール | 見積もり |
|---|---|
| platform（Board 置換、DisplayService、Settings、Assets） | 約 1,400 |
| AudioPipeline（AFE+WakeNet+Opus+再生キュー+リサンプル） | 約 1,300 |
| VoiceChannel（Realtime 移植・整理） | 約 1,200 |
| agent_core（SessionManager、ToolRegistry、EventBus、MemoryStore の LittleFS 化） | 約 1,500 |
| ロボット用ツール（既存 MCP ツールの移植＋表情・ダンス・LED パターン・追跡 ON/OFF） | 約 700 |
| zclaw 改変パッチ（保存層、ツール ABI、http_gate 共通化、初期化分離、名前空間） | 約 800（patch） |
| Telegram / App / Remote チャンネルの接続部 | 約 500 |
| **合計** | **約 7,400（±30%）** |

**zclaw から流用する部分**（自分で書かなくて済む量）: agent / agent_prompt / llm / llm_auth / memory / cron / cron_utils /
ratelimit / http_gate / telegram* / tools_memory / tools_cron / tools_persona / user_tools / json_util / text_buffer、約 5,000 行。
外す: main.c、channel.c（USB）、local_admin.c、gpio_policy・tools_gpio/i2c/dht、boot_guard、wifi_credentials。

**削除される依存**: xiaozhi-esp32 約 9 万行、未使用のLCD/タッチ/モデム系コンポーネント約 20 個。

### ビルド・設定ファイル
`main/CMakeLists.txt`（全面）、`idf_component.yml`（大幅縮小）、`sdkconfig.defaults`（xiaozhi 系の CONFIG を整理）、
`partitions.csv`（NVS 拡張・LittleFS 追加）、`repos.json`（xiaozhi を外し zclaw を追加）、`patches/`（xiaozhi パッチ削除・zclaw パッチ追加）。

## 7. 移行フェーズ（各フェーズの終わりで実機が動く状態を保つ）

段階的に置き換える（strangler 方式）。xiaozhi を一気に消さず、各フェーズで実機確認してから次へ進む。

| # | 内容 | 終わったときに動くもの | 規模 |
|---|---|---|---|
| P0 | **計測の土台**: 内蔵 SRAM・PSRAM・最大連続ブロック・タスク別 CPU を定期ログ。現状の基準値を `docs/` に記録 | 現状どおり | 小 |
| P1 | **ToolRegistry 導入**: `hal_mcp.cpp` を registry に移し、xiaozhi `McpServer` と Realtime 定義は registry から生成 | 現状どおり（ツール定義が 1 か所に） | 中 |
| P2 | **zclaw_core 組み込み（テキストのみ）**: component 化、保存層 LittleFS、PSRAM 化、http_gate。Telegram で首・LED・撮影・記憶・cron | xiaozhi 音声 + Telegram 常駐 | 中〜大 |
| P3 | **1 フェーズ起動**: Mooncake を破棄せず、音声セッションを開閉できる SessionManager。まだ下は xiaozhi `Application` | UI と音声と Telegram が共存 | 中 |
| P4 | **Platform/Display 自前化**: `Board`/`LvglDisplay`/`Camera`/`AudioCodec` 基底を自前 IF に。xiaozhi の Board を使わない | 同上 | 大 |
| P5 | **AudioPipeline 自前化**: AFE+WakeNet（Hi StackChan）+Opus。xiaozhi `AudioService` を外す | 同上（音声品質の回帰確認） | 大 |
| P6 | **VoiceChannel 移植**: GPT/Grok Realtime を自前チャンネルに。xiaozhi `Application`/`Protocol` を外す | 同上 | 大 |
| P7 | **xiaozhi 削除と整理**: ディレクトリ・コンポーネント・Kconfig の掃除、OTA/Assets/Wi-Fi 設定の自前化、パーティション確定 | xiaozhi なしで全機能 | 中 |
| P8 | アプリ・サーバー側の追随（§8） | | 小〜中 |

P1〜P3 は案1とほぼ同じ作業なので、**案1で始めて案2に乗り換えても無駄にならない**。案2固有の重い部分は P4〜P7。

## 8. app / server / remote への影響

- **remote（ESP-NOW リモコン）**: 変更なし。受信側は RemoteChannel に載せ替えるだけ。
- **app（Flutter）**: 変更は小さい。追加するとよいもの: エージェント設定（LLM・Telegram・記憶の閲覧/削除・cron 一覧）画面。
  デバイスとの通信方式（`hal_ws_avatar` 経由のサーバー中継）を維持するなら既存画面は無変更。
- **server（Go）**: エージェント動作には不要。アカウント・アプリストア・アバター中継が中国の固定 IP
  （`47.113.125.164:12800`、平文 HTTP）を向いている。使い続けるか、自前ホストに移すか、切るかは別途判断（§9 未決2）。
  `server/internal/xiaozhi` は案2では不要になる。

## 9. リスク

1. **音声品質の回帰（最大）**: xiaozhi の AFE 設定・AEC・VAD・バッファ調整は長年のチューニングの結果。
   P5 で同じ esp-sr を使っても挙動差が出やすい。→ P5 の前に現行の録音サンプル・遅延・誤起動率を P0 で記録して比較する。
2. **内蔵 SRAM**: AFE と Wi-Fi と LVGL で現状すでに逼迫。zclaw の追加分を全部 PSRAM に寄せても、TLS ハンドシェイクの一時確保が
   内蔵 SRAM に来ることがある。→ P2 で TLS 同時数の上限を実測で決める。
3. **作業量**: P4〜P6 はそれぞれ 1,000 行超の書き換えで、音声・表示・カメラの全経路に触れる。
4. **xiaozhi 本家の改良を取り込めなくなる**: 新しい Realtime 機能や esp-sr の更新は自分で追う。
5. **zclaw 本家への追従**: パッチを最小にし、保存層・ツール ABI・初期化だけを差し替える。

## 10. 決定事項（2026-11-30）

| # | 項目 | 決定 | 設計への影響 |
|---|---|---|---|
| 1 | xiaozhi.me 経由のエージェント | **廃止** | Protocol（websocket/mqtt）は移植しない。`server/internal/xiaozhi`、アプリの MCP 画面（`mcp_page.dart`）も不要 |
| 2 | M5 アカウント・アプリストア・EzData | **廃止** | `hal_account`・`hal_app_center`・`hal_ezdata`・`app_app_center`・`app_ezdata` を削除（約 1,600 行減） |
| 2' | アプリからのアバター遠隔操作 | **残す。経路は Tailscale** | 端末が WebSocket サーバーになり、アプリは tailnet 越しに直接つなぐ。中継サーバー（`server/`）は不要に。§11 A |
| 3 | 非セッション時の通知 | **端末内 TTS（sanoTTS-jp）で喋らせる** | AudioPipeline に TTS の再生経路を追加。§11 B |
| 4 | TextBrain の既定 LLM | **Anthropic (Claude)** | zclaw の `anthropic` バックエンドを既定に。既定のモデルは、`next/` では Kconfig ではなく `patches/zclaw.patch`（`config.h`）で決める |
| 5 | テキスト窓口 | **Telegram のみ** | Web relay・アプリ内チャットは作らない |

## 11. 採用する外部部品（2026-11-30 調査）

### A. Tailscale — microlink（[CamM2325/microlink](https://github.com/CamM2325/microlink)）

- C の ESP-IDF コンポーネント（Component Registry `camm2325/microlink ^2.3.0`）、MIT（同梱の wireguard_lwip は BSD-3）。
  ts2021、WireGuard、DERP、DISCO による直結、STUN。Headscale にも対応。ESP32-S3 + PSRAM が推奨。
- **WG の口は lwIP の通常 netif**（`ml_wg_mgr.c`: `netif->input = tcpip_input`。コメントに esp_http_server の TCP 用と明記）。
  なので **esp_http_server の WebSocket を 0.0.0.0 で待ち受ければ、tailnet の 100.x からも LAN からも届く**。
  公開 API に listen/accept は無いが、BSD ソケットで足りる（※実機で要確認）。
- tailnet の ACL による受信フィルタあり（`CONFIG_ML_PACKET_FILTER_ENFORCE` が既定）。最初のポリシーを受け取るまで新規の受信は拒否。
- 制約: MagicDNS サーバーなし（端末側の名前解決は peer 表のみ。アプリ側は普通に MagicDNS 名で引ける）、IPv4 のみ、peer 表 16（最大 64）、ベータ。
- 認証: auth key を NVS に（端末の鍵も NVS に残るので、登録したあと再起動しても同じ 100.x でつながる）。**ノード鍵の期限切れは自分で更新できない**ので、管理画面でこの端末の key expiry を無効化する。
  NVS は暗号化されないので、配布時は flash/NVS 暗号化を検討。
- メモリ: タスクスタック計 42KB（coord 12 / derp_tx 14 / net_io 8 / wg_mgr 8）+ UDP ソケットごと 4KB。
  制御用バッファ 512KB×2 は PSRAM。内蔵 SRAM の総量は作者いわく約 100KB（要実測）。コードは flash 約 105〜130KB。
- IDF: CI は 5.3 / 5.5 / 6.1。このリポジトリの 6.0.1 でも、手直しなしでビルドできる。ただし `CONFIG_ESP_NETIF_BRIDGE_EN=y` が要る（下の「実機で測った結果」）。
- **実機で測った結果（2026-11-30、CoreS3、microlink 2.3.0、`next/main/net/tailnet.cpp`）**: 本物の鍵で tailnet に入り、同じ LAN の PC から 100.x でページ・操作・映像（60 秒、約 2.6fps）が使えた（直結）。
  再起動すると約 12 秒でつながり、約 15 秒でページが開く（2 回。つながった直後の数秒は開けないことがある）。
  スマホや外出先からの利用、DERP だけの経路での通信、長時間の動作、Wi-Fi の切断からの復帰は未確認（DERP サーバーへの接続はできた）。
  - **登録の直後に毎回落ちた**: ESP-IDF 6.0.1 の `netif_callback_fn` は `netif->state` を `esp_netif_t` として読むが、
    microlink はそこに WireGuard のデータを置く。登録できて WireGuard の口を上げるまで通らないので、使えない鍵では出ない。
    `CONFIG_ESP_NETIF_BRIDGE_EN=y`（ブリッジは使わない）にすると、esp_netif は `client_data` を使うので落ちない。
  - **許可のないポートは、ハンドシェイクが成功しても黙って捨てられる**: TCP 80（ページと操作）と 81（映像）の許可が要る。
    `tag:stackchan` を付けて許可を足す前は開けず、あとは開けた。許可のない ICMP は、詳細ログで `no rule` として捨てられていた
    （足す前の TCP のログは取っていない）。`tailscale ping` は通っても、`--icmp` と `--tsmp` は通らない。
  - 内蔵メモリの空き: Tailscale なし 約 135KB、あり（登録を断られて再試行している状態）約 83KB（差は約 52KB）、映像の配信中の最低は約 75KB。
    つながったあとは約 82KB、セントリーと配信をしたときの最低は約 72KB。
  - LVGL の固定の 64KB をやめ（`LV_USE_CLIB_MALLOC`）、TLS を PSRAM に移した（`MBEDTLS_EXTERNAL_MEM_ALLOC`）。この前の空きは約 20KB しかなかった。
  - NVS が 16KB なので、覚えておく相手は 16 台。中継の地域は東京（7）。microlink の設定用サーバーと OTA は入れない。
- 不採用: [adarshpadhan/tailscale-esp32](https://github.com/adarshpadhan/tailscale-esp32)（Rust、0 stars、ACL を強制しない）。

アプリとの接続: 端末の `AppChannel` が `/stackChan/ws` 互換の WebSocket サーバーを持つ。アプリ（`app/lib/network/urls.dart`）は
接続先を「端末の tailnet 名（MagicDNS）または IP」に変える。認証は今の `Authorization` トークン方式を端末側で検証する形に移す。

### B. 日本語 TTS — sanoTTS-jp（[ayutaz/sanoTTS-jp](https://github.com/ayutaz/sanoTTS-jp)）

- 559K パラメータの日本語 TTS。推論は依存なしの C99（malloc なし、呼び出し側が arena を渡す）。
  **漢字かな交じり文をそのまま入力でき、形態素解析とアクセント推定も端末内**。**M5Stack CoreS3 の実機で確認済み**。
  出力は 22.05kHz / 16bit PCM のストリーミング。声はつくよみちゃん 1 種。v1.2.0（2026-09）。
- 速度: CoreS3 で xRT 約 0.47（実時間の約半分で生成）、最初の音まで 369ms。長文（約 250 音素超）は句点で区切る。
- **flash**: 重み 654KB（.rodata）＋辞書。辞書は大きさで選べる: 13.7MB（44 万語）/ 6.8MB / 3.0MB（13.5 万語）/ 977KB（4.4 万語）。
- **内蔵 SRAM（最大の問題）**: CoreS3 の漢字版で静的 DIRAM 211KB、arena 139KB、1 発話のピーク 113〜115KB。
  `SANOTTS_ARENA_HEAP=1` で arena を実行時確保にできる。**PSRAM に置けるかは未検証**。
- ライセンス: コードは MIT。**モデルの重みは独自ライセンス**（LicenseRef-sanoTTS-jp-Model-1.0）:
  商用・改変・再配布は無料で可。ただし再配布時のクレジット表記（つくよみちゃんコーパス、LibriTTS-R、CML-TTS、AISHELL-3。
  AISHELL-3 は Apache-2.0 全文を同梱）が必須。**出力音声の用途制限**（人や団体への攻撃・批判、政治・宗教の主張、
  ゾーニングなしの過激な内容、素材としての再配布の禁止）が利用者に伝播する。ファームを配るなら利用規約に書く必要がある。
- ソースで確認した点（`f05d7ae`, 2026-11-02）:
  - **ESP-IDF コンポーネントあり**: `esp32/components/saanotts_core`。推論コアは `csrc/`（C99）。
  - C API: `saan_g2p(text, nbytes, ...)` で漢字かな交じり文を音素 ID 列に変換 → `saan_weights_open()` →
    `saan_stream_init()` → `saan_stream_pull()` を繰り返して float PCM を受け取る。
    `saan_stream_arena_peak(n_ids)` で必要な arena を事前に計算でき、arena は呼び出し側が渡す（`saan_arena_init(buf, size)`）。
  - 辞書は専用パーティションを `esp_partition_mmap` で貼る（`esp32/main/saan_dict.c`）。8MB を超える辞書は貼れない板があると注記あり。
  - **PSRAM**: 漢字経路の確保（`kj_alloc()`）は PSRAM を優先し、無ければ内部 RAM。Open JTalk 部分の一時ヒープを PSRAM に移す
    `oj_heap_psram.h` もある。公開されている計測は QEMU の都合で PSRAM 無効の構成なので、**PSRAM ありの実測は無い**。
  - IDF は v5.5 で確認（M-54）。**6.0 は未検証**。
  - 静的 DIRAM 211KB の大部分は arena（約 136KB）と見られるので、arena を実行時確保にして PSRAM の辞書・漢字経路と組み合わせれば
    常駐分は大きく減る見込み（要実測）。

## 12. メモリと flash の予算（追加部品を入れた場合）

内蔵 SRAM は ESP32-S3 全体で約 512KB、そのうち DRAM として使えるのは 300KB 台。ここに現状の Wi-Fi・LVGL・AFE（WakeNet）・
UHD 人物検出が載っていて、すでに逼迫している（handover 参照）。追加候補の内蔵 SRAM の目安:

| 部品 | 内蔵 SRAM | 備考 |
|---|---|---|
| sanoTTS-jp | 静的 211KB / arena 139KB | **常駐は不可能**。発話時だけ確保する必要がある |
| microlink | 約 100KB（スタック 42KB を含む） | 常駐。スタックを PSRAM に置けるか要検討 |
| zclaw 核 | 約 30KB → PSRAM 化で数 KB | D5 |
| 外れる xiaozhi | 数十 KB 減（要実測） | `Application`・未使用の protocol・display 分 |

方針:
1. **sanoTTS は「喋るときだけ」生かす。** `SANOTTS_ARENA_HEAP=1` にし、静的 DIRAM 211KB の内訳（arena 以外の表など）を
   PSRAM か flash へ逃がすパッチを当てる。発話の間は AFE（WakeNet）と UHD 推論を一時停止し、その分の内蔵 SRAM を arena に回す。
   cardputer-adv-pocketjs の `hal/sound.c` の「再生中だけ生きる opusdec / MP3 復号タスク」と同じ考え方。
   arena を PSRAM に置いた場合の xRT 悪化も計測する（xRT 0.47 なので約 2 倍の遅れまでは実時間に収まる）。
2. **microlink は常駐**。タスクスタックを PSRAM に置けるか（WG 暗号処理が PSRAM スタックで遅くならないか）を計測する。
3. P0 の計測で「アイドル時」「音声セッション中」「TTS 発話中」「追跡中」の 4 状態の空きと最大連続ブロックを記録し、
   部品を足すたびに差分を見る（§13 の memlog 方式）。

flash（16MB）の配分案。現状は OTA 7MB×2 + assets 1.8MB でほぼ満杯:

| 領域 | 現状 | 案2 |
|---|---|---|
| nvs | 16KB | 64KB |
| ota_0 / ota_1 | 7MB × 2 | **5MB × 2**（xiaozhi と未使用コンポーネントを外した後のアプリサイズを実測して決める。esp-dl があるので要注意） |
| assets | 1.8MB | 1.8MB |
| sanoTTS 辞書 | — | **3.0MB（13.5 万語）**。足りなければ OTA を 1 面にして 6.8MB 版 |
| LittleFS（記憶・cron） | — | 256KB |
| coredump | 64KB | 64KB |

アプリが 5MB に収まらない場合は「辞書を 977KB 版にする」か「OTA を 1 面にする（USB でしか戻せなくなる）」の二択になる。

## 13. cardputer-adv-pocketjs から取り入れるもの

同じ作者の ESP32-S3 ファーム（[dj-oyu/cardputer-adv-pocketjs](https://github.com/dj-oyu/cardputer-adv-pocketjs)、IDF v6.0.1、PSRAM なしで運用）から:

1. **責務と所有権の表**（`docs/platform/architecture.md`）。資源ごとに持ち主を 1 つに決め、「LCD への転送口は 1 つ」「描画タスクは 1 つ」と書く。
   StackChan の handover P0「アバター表示の取り合い（通常／追跡プレビュー／ビート）」はまさにこれで解く。
   案2の L1 `DisplayService` を唯一の転送口にし、各サービスは「表示モードの要求」だけ出す。
2. **状態遷移を図で決める**（Home → Starting → Running → Stopping → Home/Error）。SessionManager（音声セッション、TTS 発話、
   追跡）の遷移を同じ形式で書き、連打・二重起動・停止中の起動を明示的に禁止する。
3. **`tools/memlog.py` 方式の DRAM 記録**。ビルドごとに map から静的使用量をファイル別に記録し、実機の空きヒープも残す。
   「DRAM が 6KiB 増えた」ではなく「どの .obj が +1113」が読める。P0 でそのまま移植する。`check_flash.py` 相当で
   sanoTTS 辞書と assets 領域の侵食をビルド時に止める。
4. **ログの大文字マーカーをテストの契約にする**（`HOME_READY` など、バイト単位で固定）。USB シリアルの自動テスト
   （`smoke_device.py` 等）と組み合わせ、エージェントからも実機確認できるようにする（StackChan は `idf.py monitor` が使えず、
   COM3 の直読みに頼っている）。
5. **App control v1 のフレーム付きシリアル制御**（GS + 種別 + CRC32、セッション・lease・冪等な command ledger）。
   ToolRegistry の実行を外部（テストやブローカー）から安全に叩く口として流用できる。
6. **通知キュー `sys_notify`**（固定 9 枠、ヒープなし、重複排除・TTL・スヌーズ）。Scheduler の発火 → TTS 発話・画面表示・Telegram 送信の
   間に挟む「通知サービス」の雛形にする。
7. **ビルドディレクトリを作業ごとに分ける**、`sdkconfig.defaults` を重ねるときは `-DSDKCONFIG` も分ける、
   `assert()` に副作用を書かない、といった運用ルール。
8. （任意）QuickJS によるアプリ・ツールの実行。zclaw の「自然言語で定義するユーザーツール」より表現力が高い
   「LLM が JS でツールを書いて端末で動かす」方向もある。PSRAM 8MB があるので Cardputer より余裕はあるが、範囲が広がるので後回し。

## 14. 状態遷移と資源の持ち主

### 14.1 いまの問題

資源の使い分けのルールが、各所にばらばらに埋まっている。

| 資源 | 今の決め方 | 場所 |
|---|---|---|
| カメラ | 追跡タスクと撮影ツールの両方が直接使う（会話中は追跡が止まる前提。`27c1641` で mutex は不使用に） | `board_get_camera()` |
| UHD 追跡の ON/OFF | **表示**の `SetStatus()` が会話状態を見て切り替える | `stackchan_display.cc:847` |
| マイク（ビート検出） | AudioService が「ウェイクワード待ち中か」を見て自分で止まる | `audio_service.cc` `BeatDetectStep()` |
| 首サーボ | 追跡が `setEngaged()` を立て、idle motion が見て自分から譲る | `person_tracker.h`, `idle_motion.h` |
| 画面 | 追跡プレビュー・顔の PiP・ビート・写真確認が、それぞれ z-order と大きさを直接いじる | handover P0 #1, #2 |
| LED | ビートと `set_led_color` ツールが、それぞれ直接書く | `neon_light`, `hal_mcp.cpp` |

案2ではここに TTS 発話・Telegram からのツール実行・定期実行・Tailscale が加わるので、組み合わせが爆発する。
**判断する場所を 1 つにして、各部品は「要求を出す」「取り上げられたら従う」だけにする**
（cardputer-adv-pocketjs の「資源ごとに持ち主は 1 つ」「描画の転送口は 1 つ」と同じ考え方）。

### 14.2 登場人物

- **ActivityManager**（§4 の SessionManager をこう呼び直す）: 本体の「いま何をしているか」を持つ唯一のタスク。イベントキューを 1 本持ち、
  状態遷移の手順（資源の明け渡し → 確保 → 開始）を直列に実行する。他のタスクは状態を直接変えない。
- **ResourceArbiter**: 下の資源表に従って持ち主を決める。汎用の仕組みにはせず、資源も優先度も固定の enum。
  ActivityManager が持つ（別タスクにしない）。
- **各サービス**（AudioPipeline, PersonTracker, DisplayService, Motion, Led, VoiceChannel, Tts, TextBrain, Telegram）:
  `request(資源, 層, 期限)` と `release()` を呼び、取り上げられたら `on_revoke()` で止まる。自分の判断で他の資源を止めない。

### 14.3 本体の状態（領域 A: 声と耳）

声と耳（マイク・スピーカー・重い内蔵 SRAM）を使う活動は同時に 1 つだけ。

```mermaid
stateDiagram-v2
    [*] --> Boot
    Boot --> Idle: 初期化完了
    Idle --> Conversing: ウェイクワード / 頭タッチ / 画面ボタン / リモコン
    Conversing --> Idle: 終了の発話 / 無音タイムアウト / 頭タッチ / 切断
    Idle --> Announcing: 通知が発火（会話していない）
    Announcing --> Idle: 読み上げ完了 / 頭タッチで中断 / 失敗
    Announcing --> Conversing: 読み上げ後に「返事を聞く」通知だった場合
    Idle --> Dormant: 無操作タイムアウト（既存の idle shutdown）
    Dormant --> Idle: タッチ / 定期実行の時刻 / 充電開始
    Idle --> Busy: 前面アプリが声と耳を要求（ダンス・設定など）
    Busy --> Idle: アプリ終了
    Conversing --> Recovering: 内部エラー / メモリ不足
    Announcing --> Recovering: 内部エラー / メモリ不足
    Recovering --> Idle: 資源の解放を確認
```

| 状態 | マイク | スピーカー | カメラ | 重い内蔵 SRAM の枠 | 通信 |
|---|---|---|---|---|---|
| **Idle**（待機） | AFE + WakeNet + ビート検出 | 効果音のみ | UHD 追跡 | AFE、UHD | Telegram ロングポーリング（通常間隔） |
| **Conversing**（音声会話） | AFE → Realtime に送る | Realtime の音声 | 撮影ツールのみ（追跡は停止） | AFE、WSS（TLS） | WSS 1 本。Telegram は間隔を延ばす |
| **Announcing**（TTS 読み上げ） | **停止**（WakeNet も止める） | TTS | 停止 | **TTS の arena** | Telegram は止めない（HTTPS は PSRAM 側） |
| **Busy**（前面アプリ） | アプリ次第 | アプリ次第 | アプリ次第 | アプリ次第 | 通常 |
| **Dormant**（休眠） | 停止 | 停止 | 停止 | なし | 定期実行のためのタイマーだけ（Wi-Fi は省電力） |
| **Recovering** | 停止 | 停止 | 停止 | 解放待ち | 通常 |

ポイント:
- **Announcing では WakeNet を止める**。TTS の arena（約 115〜139KB）を内蔵 SRAM から取るには、AFE と UHD の分を空けるしかないため。
  その代わり、読み上げ中に話しかけても反応しない。中断は頭タッチ（タッチセンサーは常に生きている）。
- **TextBrain（Telegram・定期実行のテキスト処理）は領域 A に入らない**。HTTPS と PSRAM しか使わないので、どの状態でも裏で動く。
  ただしそこから呼ばれる**ツール**は、下の資源表に従う。
- AFE を止めたときに内蔵 SRAM が本当に返るか（esp-sr の AFE を destroy / create し直すのに何 ms かかるか）は **P0 で実測**。
  返らないなら、TTS の arena は PSRAM に置く案（§12）に切り替える。

### 14.4 前面の表示（領域 B）と通信（領域 C）

領域 A と独立に動く 2 つの領域。

- **領域 B（前面）**: `Avatar`（アバター全画面）/ `App`（Mooncake アプリが画面を持つ）/ `Overlay`（通知バナー・写真確認・エラー）。
  Overlay は Avatar と App のどちらの上にも出る。
- **領域 C（通信）**: `Offline` → `WifiUp` → `Online`（時刻同期済み）→ `TailnetUp`。
  Telegram と TextBrain は `Online` 以上、AppChannel（アプリからの遠隔操作）は `WifiUp`（LAN）か `TailnetUp`、
  Realtime は `Online` 以上で動く。通信が落ちたら、その通信を使っている活動に `on_revoke` が届く（Conversing → Idle など）。

### 14.5 資源表（持ち主と優先度）

資源は 2 種類ある。**排他**（同時に 1 人だけ）と、**重ね合わせ**（層ごとに要求を出し、一番上の層が勝つ）。

| 資源 | 種類 | 持ち主になれるもの（優先度が高い順） | 取り上げのルール |
|---|---|---|---|
| マイク | 排他 | Conversing の AudioPipeline > Busy のアプリ > Idle の AFE（WakeNet + ビート検出） | 領域 A の遷移でのみ切り替わる |
| スピーカー | 重ね合わせ | 警告音 > Realtime / TTS（どちらか一方、領域 A が決める） > 効果音 | 効果音は上の層が鳴っている間は捨てる（待たせない） |
| カメラ | 排他 | 撮影ツール > UHD 追跡 | 撮影ツールが来たら追跡を一時停止し、撮影が終わったら再開（今の mutex を置き換える） |
| 首サーボ | 重ね合わせ | 安全（持ち上げ検知・頭なでの反応）> ツールの指示（`set_head_angles`、保持 3 秒）> ダンス・アプリ > 人物追跡 > idle motion | 下の層は上の層が出ている間は**出力しない**（自分から譲るのではなく Arbiter が止める） |
| 画面 | 重ね合わせ | Overlay > App > 会話中の顔 > 追跡中の PiP（カメラ背景 + 顔）> 待機中のアバター | DisplayService だけが LVGL の z-order と大きさを変える。**モードが変わったときだけ**変える（handover #1 の修正を一般化） |
| LED | 重ね合わせ | 警告（通知の点滅）> ツールの指示（`set_led_color`、解除されるまで）> 状態表示（会話中の色）> ビート | 同上 |
| 重い内蔵 SRAM の枠 | 排他（枠ごと） | 枠 = {AFE, UHD, TTS arena, TLS ハンドシェイク}。同時に許す組は §14.3 の表のとおり | 枠の合計が予算を超える遷移は**始めない** |
| TLS の口 | 数で制限（WSS 1 + HTTPS 1） | Realtime（WSS） / TextBrain の LLM 呼び出し > Telegram のポーリング | HTTPS が埋まっていたら Telegram のポーリングを打ち切って譲る |

「層」は、各サービスが `request(資源, 層, 期限)` で出す要求で、期限が来たら自動で消える。
今の `PersonTracker::setEngaged()` と、それを見て idle motion が止まる仕組みは、この層の仕組みに置き換える。

### 14.6 遷移の手順

遷移は ActivityManager が直列に実行する。どの手順も「**止める → 解放を確認 → 確保 → 始める**」の順。
途中で失敗したら、逆順に戻して元の状態に帰る。

**Idle → Conversing**（ウェイクワードなど）
1. ビート検出を止める、UHD 追跡を止める（`PersonTracker::setActive(false)` の完了を待つ）、追跡の首の層を外す
2. TLS の口を確保（HTTPS が Telegram のポーリング中なら打ち切る）
3. VoiceChannel を開く（Realtime の WSS、Memory の要約を instructions に入れる）
4. マイクの行き先を Realtime に切り替え、画面を「会話中の顔」にする
5. 失敗した場合: 効果音を鳴らして画面に表示し、3 → 1 を逆順に戻して Idle に帰る

**Idle → Announcing**（通知の発火）
1. 通知キュー（§13 の `sys_notify` 方式）から 1 件取り出す。文章が長ければ句点で区切る
2. ビート検出を止める → AFE と WakeNet を止める → UHD 追跡を止める
3. 内蔵 SRAM の最大連続ブロックが `saan_stream_arena_peak(n_ids)` 以上あるか確認して、arena を確保する
   - 足りない場合: PSRAM に arena を取る → それも無理なら「効果音 + 画面の通知 + Telegram」だけにする
4. 画面に通知を出し（Overlay）、LED を点滅させ、`saan_stream_pull()` でスピーカーへ流す
5. arena を解放 → UHD → AFE → ビート検出の順に再開し、Idle に戻る

**Conversing 中に通知が発火した場合**: TTS は使わない。VoiceChannel に「通知として読み上げて」とテキストを差し込み（`SendUserTextItem`）、
Realtime の声で喋らせる。

**Announcing 中に起きたこと**
- 次の通知 → キューに積む（最大 8 件、重複は 1 件にまとめる）
- 頭タッチ → 読み上げを中断して Idle に戻る
- Telegram からのツール実行 → 首・LED・画面は層に従ってその場で実行。カメラと音を使うツールは読み上げが終わるまで待たせる（最大 30 秒、超えたら失敗を返す）

**Busy（前面アプリ）との関係**: アプリは起動時に必要な資源を宣言する（例: ダンスは「首: ダンス層、スピーカー」）。
声と耳が要らないアプリ（設定画面など）なら領域 A は Idle のままで、ウェイクワードも生きている。

### 14.7 今のコードからの置き換え

| 今 | 案2 |
|---|---|
| `StackChanAvatarDisplay::SetStatus()` から `board_set_person_tracking_active()` | ActivityManager の遷移手順 |
| `is_xiaozhi_idle()` で各所が分岐 | `activity::current()`（読むだけ） |
| `camera_capture_mutex()` | カメラの排他（撮影ツールが来たら追跡を一時停止） |
| `PersonTracker::setEngaged()` → idle motion が自分から譲る | 首の層（追跡層が出ている間は idle motion 層を Arbiter が出力しない） |
| AudioService の中でビート検出を待機中だけ動かす | マイクの持ち主が Idle の AFE のときだけ、ビート検出が動く |
| 追跡のプレビューと顔の PiP が z-order を直接いじる | DisplayService へのモード要求 |
| 2 フェーズ起動（AI Agent を開くと Mooncake を破棄する） | 領域 A と領域 B が独立に動く |

### 14.8 ログのマーカー（テストの契約）

§13 の方式で、自動テストが読むマーカーを固定する（書式はバイト単位で保つ）。

```
ACT <from>-><to> reason=<wake|touch|remote|notice|timeout|error|app>
RES <resource> owner=<name> layer=<n>
MEM act=<state> int_free=<B> int_largest=<B> psram_free=<B>
NOTICE id=<n> queued=<k> route=<tts|realtime|banner>
TTS start ids=<n> arena=<int|psram> / TTS done ms=<t> xrt=<x>
```

`MEM` は遷移のたびに出す。これで P0 以降、「どの状態で、何を足したら、どれだけ減ったか」を実機のログから追える。

### 14.9 P0 で測ること（この設計の前提）

1. Idle / Conversing / 追跡中それぞれの、内蔵 SRAM の空きと最大連続ブロック
2. esp-sr の AFE を destroy したときに返る内蔵 SRAM の量と、create し直す時間
3. UHD 推論を止めたときに返る内蔵 SRAM の量
4. TLS ハンドシェイク 1 回あたりの内蔵 SRAM のピーク（`MBEDTLS_EXTERNAL_MEM_ALLOC` が効いた状態で）
5. sanoTTS の arena を PSRAM に置いたときの xRT（0.5 を超えなければ PSRAM で確定し、Announcing で AFE を止める必要がなくなる）

## 15. 簡素版の構成（§4・§5・§14 を置き換える）

### 15.1 やりたいことから逆算する

やりたいことは 4 つだけ:
1. 声で会話する（Realtime）
2. Telegram で頼まれて動く・答える（zclaw）
3. 決めた時刻に喋る（zclaw の定期実行 + sanoTTS）
4. 人を見て首を向ける（UHD 追跡、既存）

これに必要な部品は 6 つで足りる。層の番号、汎用のイベントバス、汎用の資源調停、リース付きの要求 API は作らない。

```
main/
  main.cpp        起動の順番だけ
  mode.cpp        本体のモード（Idle / Talk / Announce）。各モードの enter / exit 関数だけ
  devices/        板の初期化とドライバー（PMIC, IO エキスパンダー, タッチ, LCD, codec, カメラ, サーボ, LED, IMU）
  robot/          今の stackchan/ をそのまま（avatar, motion, modifiers, person_tracker）
  voice/          マイク・スピーカー、AFE + WakeNet、Realtime、sanoTTS
  brain/          zclaw（component）と tools.cpp（ロボット用ツールを 1 ファイルで登録）
  apps/           Mooncake の画面（Launcher, Setup）
```

### 15.2 決まりは 5 つ

1. **依存は一方向。** `apps` と `brain` → `mode` → `voice` と `robot` → `devices`。下から上は呼ばない。
   下から上へ知らせることは `mode_post(event)` の 1 本だけ（ウェイクワード、頭タッチ、通知の発火、切断）。
2. **ハードへの入口は 1 つ。** 今の `GetHAL()`（Hal）/ `hal_bridge::` / `Board::GetInstance()` の三重をやめ、`devices/` の関数を直接呼ぶ。
   基底クラスの継承（`Board` / `WifiBoard` / `LvglDisplay`）は使わない。
3. **本体の方針は `mode.cpp` にだけ書く。** §14 の資源表は、フレームワークにせず、そのまま enter / exit 関数のコードにする:

   ```cpp
   void enter_idle()     { wakenet_start(); beat_start(); tracker_start(); robot_set_idle_motion(true); }
   void exit_idle()      { robot_set_idle_motion(false); tracker_stop(); beat_stop(); wakenet_stop(); }
   void enter_talk()     { realtime_open(memory_summary()); avatar_set_layout(Layout::Talk); }
   void exit_talk()      { realtime_close(); }
   void enter_announce() { if (!tts_say(next_notice())) show_banner_only(); }  // 終わったら mode_post(AnnounceDone)
   ```

   遷移は「今のモードの exit → 次のモードの enter」だけ。どの順で止めて何を始めるかは、この関数を読めば全部分かる。
   画面とアプリの前面（Setup を開いているか）は、モードではなく**フラグ 1 つ**（`ui_app_open`）。Setup を開いている間は `Talk` に入らない。
4. **首・顔・LED の取り合いは、既存の modifier に優先度を 1 つ足すだけ。** 同じもの（首・LED）を動かす modifier が複数あるときは、優先度が一番高いものだけ効く。
   今の `setEngaged()` を見て idle motion が自分から止まる仕組みは、これで要らなくなる。
   画面は `avatar_set_layout(Full | TrackPiP | Talk)` の 1 関数にして、レイアウトが変わったときだけ z-order と大きさを変える（handover #1 の修正をここに固定する）。
5. **カメラの持ち主は person_tracker だけ**（`27c1641` の方針を続ける）。撮影ツールは `tracker_take_photo()` で追跡タスクに頼む。
   会話中に追跡が止まっていても、撮影だけは追跡タスクが受けて撮る。

**追記（2026-12-01）: LVGL を外した（ユーザーの希望）。** 上の §1〜§14 の LVGL の記述（自前 `DisplayService`、z-order など）は、`next/` には当てはめない。

- `apps/` が 320×20 の帯に描き（`text.cpp` の矩形と文字、`ui.cpp` の画面と QR コード）、`devices/` が液晶に送る。`next/main` で LVGL を使うと harness が落ちる。
- QEMU: 139 件のテストに合格。12 画面は LVGL 版と最大で 9/255 の差。QR コードは、撮った画像から URL を読み取れた（誤り 0）。
- 実機（12/1 0:43 ビルド）: 起動、Tailscale、見張り、映像（LAN 約 2.7 fps、tailnet 約 2.1 fps）を確認。約 150 秒のシリアル監視でパニックと再起動は 0 件。再起動の繰り返しと長時間の動作は未確認。
- アプリの大きさは 2,351,824 → 2,094,816 バイト。**内蔵 RAM の空きは増えず、約 8 KB 減った**（待機中 約 82 → 74 KB、最小 約 72 → 65 KB）。帯を 2 枚（計 25.6 KB）持ったためと見ているが、1 枚の版では測っていない。
- **その後（12/1 1:44 ビルド）**: 帯を 1 枚にして、内蔵 RAM の空きは待機中 約 87 KB、最小 約 77 KB になった（LVGL 版より多い）。見張りの映像は、1 枚ごとの 300 ms の待ちを上限 10 fps に変え、カメラの並びを UYVY から YUYV にして入れ替えをなくし、約 10 fps になった（同じ LAN の PC から。tailnet も直結）。詳しい値は [draw-engine-design.md](draw-engine-design.md) §0。
- **古い画像の修正（12/1 2:39 ビルド）**: カメラが返すのは「前に返した直後に撮った 1 枚」なので、見張りを始めた直後や 1 分ごとの動き検知で古い画像を比べていた。前に返してから 0.5 秒以上たっていたら、1 枚捨てて撮り直す。首を動かす前の画像を捨て、動かしたあとの画像を使うことを実機で確かめた。Telegram の写真は同じ `capture()` を通るが、送るところまでは試していない。
- **通信の設定（12/1 5:21 ビルド）**: Wi-Fi の送信バッファーを使うときだけ確保する方式にし（`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`）、TCP の送信バッファーを 16 KB にした。送る大きさを 8 KB にそろえた測定用の版では、送信に 50 ms 以上かかった枚数が 26 → 3（3,000 枚中）に減った。測定用のコードなしの版で、内蔵 RAM の空きは待機中 約 120 KB、最小 約 111 KB。**時々 4〜8 fps まで落ちた原因は特定できておらず、直ったとは言えない。** QEMU 99 件とハーネスは合格。詳しくは [draw-engine-design.md](draw-engine-design.md) §0。
- **3D の顔と首の連動（12/1 午前）**: 顔のアニメと首のモーターを、1 つの定義（`next/main/robot/motion.cpp`）から動かす。首と表情の持ち主は仕様のままで、状態と遷移は増やしていない。実機で首が動くことと、見張りで決めた向きの近くに戻ること（約 2° ずれることがある）を確かめた。**首の下限は 14° にした**（それまでは、下へ押し続けてサーボに負荷がかかっていた）。顔は 1 枚 約 59 ms で、見積もりの約 2 倍。内蔵 RAM の最小は約 82 KB、見張りの映像は 10.4 fps。詳しくは [draw-engine-design.md](draw-engine-design.md) §0、動きの足し方は [next/README.md](../next/README.md)。
- **エージェントと顔・首（12/1 13:12 ビルド）**: Telegram か本体のキーボードで頼むと、Claude が答え、顔と首が動く。様子（`moodOf`）は仕様で決め、ツールは `robot_motion` だけ。
  - **zclaw から使うのは、通信（`llm.c`）・Telegram・回数制限だけ。** 会話の進め方（`agent.c`）と設定の保存（`memory.c`）は使わない。状態は仕様（`sc_core`）が、会話は `brain/chat.cpp` が持つ。`http_gate` の鍵はかけない（§15.3）。モデルは Kconfig ではなく、`patches/zclaw.patch` で決める。
  - **見つけて直した不具合**: 実行したツールの記録（64 件）がいっぱいになると、ツールを使う 17 回目のターンで状態が進まなくなっていた。古い記録から消すようにし、PC で 100 ターン続けて動くことを確かめた。
  - **実機**: キーがないときの返事は、書き込んだ版で確かめた。ツール → 動き → 返事は、決まった返事を返す測定用の版で確かめた。529 のあとに送り直すこと、知らない動き、断られたときも同じ版で試し、仕様どおりだった。首への指令は左 −23°、右 +23°、上下は 15〜22° だった（どちらも指令の値で、実際の角度は測っていない）。通信のタスクのスタック（8 KB）は、残りが最小 約 3.7 KB だった。**これは Claude と TLS で通信したときの値ではない。** 測定後、測定用のコードがない版に戻した。
  - **確かめていない**: 実際の Claude API（HTTPS）での返事、Telegram での会話、画面の見え方、動きが自然に見えるか。
  - 2 回再起動して測った（同じ LAN の PC から）。顔 1 枚は待機中 約 42〜47 ms、通信中 約 49〜63 ms（どちらも起動直後を除く）。見張りは 10.2〜10.3 fps。パニックと意図しない再起動は 0 件。前の版（帯 1 枚）は待機中 約 59〜61 ms だった。帯以外の変更も入っているので、差の全部が帯のおかげとは言えない。
  - **内蔵 RAM の空きは、待機中 約 95 → 72 KB に減った。** 増えたスタックは、通信のタスクが 8 KB、Telegram を受けるタスクが 10 KB（Telegram の設定があるとき）。固定領域の差し引きは約 1.3 KB 増（ELF の比較）。残りの小さな確保は、全部は測っていない。最小は、見張りの前が約 66〜67 KB、見張りのあとが 1 回目 約 47 KB、2 回目 約 59 KB。1 回目だけ低い理由は分からない。次の項目に続く。
- **内蔵 RAM の節約と断片化の対策（12/1）**: 512 バイト以上の内蔵 RAM の確保を、タスクと呼び出し元つきで記録する測定用の版で調べた（測定後、記録するコードは消した）。
  - **顔の描画は原因ではない。** 描画用に新しく増えた内蔵 RAM はない。帯は 20 行 × 1 枚から 10 行 × 2 枚になったが、合計は 12.8 KB のまま。z バッファは 12.8 → 6.4 KB に減っていた。帯は起動時に 1 回だけ取り、使い続ける。
  - **くり返し確保していたもの**: 見張りの映像では、1 枚ごと（毎秒約 10 回）に JPEG の符号器（内蔵 約 6.4 KB）と出力（PSRAM 64 KB）を確保していた。写真を送るときは、1 枚ごとに 8 KB のスタック（内蔵）でタスクを作っていた。Telegram の受信は、今も 1 回ごとに通信の準備で小さな確保をする。
  - **直したこと**: JPEG の符号器は開いたままにし、出力は使い回す。写真を送るタスクは 1 回だけ作り、スタックを PSRAM に置く。Telegram を受けるタスクのスタック（10 KB）も PSRAM に移した（どちらもフラッシュに書かない）。使わない Telegram の送信バッファー（4.1 KB）は取らず、Claude に送る文（1.6 KB）は PSRAM に置く。通信のタスク（`brain`）は回数制限を NVS に書くので、スタックは内蔵のまま。
  - **効果**（それぞれ 1 回起動。見張りと映像を 12 回くり返した。約 6 分）:

    | | 直す前 | 直した後 |
    |---|---|---|
    | 待機中の空き | 約 71〜72 KB | 約 80〜81 KB |
    | 最大の連続空き（待機中） | 32.8 KB | 43.0 KB |
    | 起動してからの最小の空き | 56.6 KB | 60.9 KB |

    最大の連続空きは、どちらの版でも減り続けなかった。直した後は、一度だけ 41.0 KB になった。映像はどちらも 2,000 枚以上を受け取り、壊れたものはなかった。**約 6 分の測定なので、何時間も動かしても断片化しないとは言えない。** 写真の送信、実際の Claude との通信、長い会話では試していない。
  - 映像を始めてから低くなるのは、Wi-Fi の送信バッファー（1 つ 約 1.6 KB、最大 32 個）を使う分だけ取るため。記録できた一番高い所では、3 個と JPEG の符号器（この版では開いたまま）が増えていた。測定用の版では、空きが一時的に 14〜15 KB 減った。**13:12 ビルドで 1 回だけ約 47 KB まで減った状態は、再現できていない。** 記録はそのときの版のものではないので、同じ原因とは言えない。
  - 前からあり、直していないもの: Tailscale（microlink）のタスク 4 つのスタックが計 43 KB、カメラの DMA など（見張っていないときも使う）が計 34 KB、main のスタックが 12 KB。Tailscale のスタックには余りがあるが、DERP 経由では測っていないので減らさない。カメラのメモリは、使うたびに取ると断片化の元になるので、取ったままにする。
  - `/state` の `heap_block` で、最大の連続空き（内蔵）が分かる。**新しい機能を足すときは、空きの合計と `heap_block` の両方を、くり返し動かして測る。** 大きな領域を先に取ると、連続した空きが減ることもある（cardputer-adv-pocketjs の `fb41a020` では、TLS 用に 20 KB を取ると悪くなった）。
- **本体のキーボードと設定画面（12/1）**: 本体だけで、Wi-Fi・Telegram・Tailscale・Claude の設定を入れられる（使い方は [next/README.md](../next/README.md)）。
  - 仕様に足したのは、打っている項目 `kbdItem` と保存した回数 `saves`。`kbdSetting` は項目の番号を受け取る。遷移の数は増えていない。1 字以上打って確定したときだけ `saves` が増え、`main` が `kbdItem` の項目を NVS に書く。動いたまま鍵を差し替えず、再起動して読み直す。
  - タッチは 10 ms ごとに `esp_timer` で読み、変わったときだけキューに入れる。描いている間の短いタップも見落とさないため。2D の画面は、たまったイベントを全部受けてから 1 回だけ描く。キーを打つたび、描くたびの確保はない。
  - シリアルの対策は、キーボードを使えるようにする前に、失敗するテストから作った（`secret_hidden`）。
  - 実機で確かめたもの: 取り消すまでの操作を 4 通り試し、打っている間は状態の行が一度も出なかった。描くのは 1 回 平均 32 ms（最大 50 ms、48 回）。内蔵 RAM の空きは約 80 KB、最大の連続空きは 41〜43 KB で、打っても減らなかった。
  - 一時的な試験版（試験後に消した）では、プログラムで作った指の動きで、長押しで設定を開き、108 字を打って確定し、再起動した。別の場所（NVS の `sctest`）に書いた値は、打ったものと同じで、読み返しても同じだった。試験用の値は消した。
  - **まだ確かめていないもの**: 指で触れたときの座標・向き・感度（FT6336 の値）、打ちやすさ、小さい字の読みやすさ、本物の設定の保存と、それを使った通信。
- **かな漢字変換（12/1）**: `skk_core` の辞書引きだけを使い、SKK の辞書を Flash から直接読む（使い方・辞書の入れ方・ライセンスは [next/README.md](../next/README.md)）。
  - 仕様に足したのは、見えている候補の番号 `sel` と、送りがなの始まり `okuri`（前は「始まったか」だけだった）。候補の最後は必ず読みのまま。遷移は増えていない。仕様と、PC・QEMU のテストは同じ小さな代わりの辞書を引き（`sc_console_dict`）、本物の辞書引きは `dict_test.cpp` で確かめる。
  - `sc_core` は辞書を知らない。遷移のすぐあとに、同じタスクで `main` が候補を渡す（`sc_kb_offer`）。確保はしない。
  - 送りがなの濁点と っ は、変換が始まってから「゛小」で直せる（前は直せず、ぐ・っ などで始まる送りがなを打てなかった）。
  - **音便は 1 つの行では引けない。** SKK-JISYO.ML では、ら行の 994 見出しのうち 930 に た行（取った）の見出しがなく、ま行の 469 のうち 449 に な行（飲んだ）がない。い音便も、か行の 628 のうち 569 にない。だから、元になりうる行を全部引く。
  - 辞書の領域 `skk_dict` は 0x620000 から 2MB。NVS とアプリの位置は変えていない。この本体では、書く前のこの範囲は空（全部 0xFF）だった。
  - 実機で確かめたもの（キーのイベントを流して）: 辞書なしでは、読みのまま打てた。ML を書くと、かんじ・取った・嗅ぐ・飲んだ・歩いた の漢字が候補に出た。辞書は起動のときに CRC まで確かめて 214 ms で開く。キーの返事は、中央値が約 16 ms で、候補を替えるキーと、辞書を引かないキーで同じ（交互に 200 回ずつ）。内蔵 RAM の空きは約 78 KB、最大の連続空きは 41 KB で、変換をくり返しても最大の連続空きは変わらず、空きの差は 1 KB より小さい。見張りの映像 167 枚も壊れていない。
  - キーの返事や描画は、まれに 100〜420 ms かかる。候補を替えるキーにも、辞書を引かないキーにも同じ回数（3 回ずつ）出るので、辞書引きのせいではない。約 30 秒おきに起き、そのころに HTTPS の接続のログが出ていた。定期的な通信の影響と考えられるが、原因は調べきっていない。
  - **まだ確かめていないもの**: 指で打ったときの使い心地、長い文章。
- **入力欄とキーボードの開け閉め（12/1）**: 入力欄や設定の項目をタップすると開き、▽ か、1 分さわらないと閉じる（ユーザーの選択。使い方は [next/README.md](../next/README.md)）。
  - 仕様に足したのは、入力欄が出ているか `field` と、頼みごとの下書き `draft`。`kbdAsk` は入力欄が出ているときだけ。遷移は増やさず、`touch` で入力欄を出し、`kbdCancel` でキーボードか入力欄を閉じる。設定を打っても混ざらないように、下書きは `kb` と別に持つ（起動後の空きは約 0.9 KB 減った。確保はしない）。
  - 時間は `apps/touch.cpp` が数え（キーボード 1 分、入力欄 5 秒）、PC の `touch_test.cpp` で確かめる。QEMU では動かさない。
  - 入力欄は、描いた顔の帯に重ねて描く（`ui_home`）。字を描く処理はキーボードと同じ。
  - 実機で確かめたもの（シリアルからイベントを流して）: 入力欄は 5.08 秒で消え、キーボードは 60.0 秒で閉じて下書きが残った。顔の描画は、入力欄がないとき 1 枚 42〜45 ms、出したり消したりしている間は 41〜45 ms。内蔵 RAM の空きは約 77 KB、最大の連続空きは 41 KB で、10 回開け閉めしても最大の連続空きは変わらなかった。
  - **まだ確かめていないもの**: 指で顔・入力欄・▽ に触れたときの動き、実機の液晶での入力欄の見え方。
- **Claude と会話できなかった原因（12/1〜12/2、実機で会話できることを確かめた）**: 原因は 2 つ重なっていた。どちらも、設定を変えて直した（`sdkconfig.defaults.cores3`）。
  - **証明書を確かめられなかった**（`-0x3000`）。`api.anthropic.com` が送ってくる GTS Root R4 には、ESP-IDF の一覧にない古いルート（GlobalSign Root CA）が署名していた。`CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY` を入れ、一覧にある GTS Root R4 の鍵で確かめるようにした。証明書の確認は切っていない。
  - **約 1.4 KB を超える要求が送れなかった。** PC から測った回線の上限は 1,460 バイトで、本体のパケットは 1,480 バイトだった。`LWIP_TCP_MSS` を 1440 → 1360 にした。
  - キーが違うときの 401 は、ESP-IDF がつながらないのと同じエラーにするので、番号を残すように直した（`patches/zclaw.patch`）。**本体に出る最後の文までは、間違ったキーで試していない。**
  - **1 つ目の設定で、つなぐたびに内蔵 RAM が漏れた**（ESP-IDF 6.0.1 が写した認証局の名前を、mbedTLS が解放しない）。Telegram を受けるために約 30 秒ごとにつなぎ直すので、何もしなくても空きが毎分 622 バイト減り（10 分間）、起動から約 50 分で約 43 KB になっていた。写しを消し、相手の証明書の中の名前を指すようにして止めた（`net/net.cpp` の `__wrap_mbedtls_ssl_conf_ca_cb`）。直した版は、12 分で毎分 -38 バイト、そのあとの 20 分で毎分 +0 バイトで、起動から約 30 分後の空きは約 73 KB だった（何時間も放置したときの値は、まだ測っていない）。**通信の設定を変えたら、直後の空きだけでなく、10 分以上放置したときの減り方も測る。**
- **ログの画面と、返事の吹き出し（12/2）**: 使い方と、伏せる範囲は [next/README.md](../next/README.md)。ユーザーの選択は、要点と全部を切り替える、会話の文は残さない、吹き出しを作る。
  - 仕様に足したのは、ログの見え方 `log`（消えている・要点・全部）、さかのぼった数 `logBack`、残りのページ数 `bubble` と、遷移 5 つ。画面（`Screen`）は増やさず、ホームに重ねる。画面やモードが変わるとログは閉じる。吹き出しは閉じずに隠れる。
  - ログは `esp_log_set_vprintf` で受け、シリアルにも今までどおり出す。PSRAM に 1 回だけ取った 60 KB（300 行）を使い回す。鍵の形をした並びは、ためる前に伏せる。伏せる処理を外すと、`log_test.cpp` が 293 件失敗することを確かめた。返事は、最初の返事のときに PSRAM に 1 回だけ取る 64 KB に写し、ページの位置は描く前に 1 回だけ求める。
  - ログを見ている間は、描き終わりの行をログに出さない（その行でまた描き直すため）。新しい行が続いても、描き直すのは 0.5 秒に 1 回まで。
  - 実機で確かめたもの（シリアルからイベントを流して）: 開く・切り替え・さかのぼる・閉じる。本体から実際の Claude に 1 回頼み、2.9 秒で返事が吹き出しに出て、閉じられた。顔 1 枚は、マークだけのとき 約 45〜48 ms、吹き出しが出ているとき 約 44 ms（起動直後を除く）。ログを 30 回開け閉めしても、内蔵 RAM の空きは 73.0〜73.5 KB、最大の連続空きは 36.9 KB のままだった。**最大の連続空きは、前の版の 41.0 KB より小さい**（それぞれ 1 回の起動で比べた値。原因は調べていない）。
  - QEMU のテストは、最後の版で 126 件、途中の版で 136 件（ランダムなトレース 10 本を含む）に合格した。途中の版では、その前に 1 回、QEMU が途中で終了した。同じビルドでも最後の版でも再現せず、原因は分かっていない。
  - **まだ確かめていないもの**: 本物のマークを指で長押しすること、本体の液晶でのマーク・ログ・吹き出しの見え方、ページが多い長い返事、失敗の理由が吹き出しに出ること、メモリが足りないときの行。
- **着替え（12/2、今の版）**: 設定画面と会話から、普段の姿とハッカーの服を切り替える。使い方は [next/README.md](../next/README.md)。
  - 仕様に足したのは、服装 `outfit`、遷移 `outfitNext`（設定画面だけ）、ツール `WearBare` / `WearHacker`。再起動しても残り、初期化すると普段の姿に戻る。保存は、服が替わったときだけ `main` が NVS に書く。Claude に見せるツールは `robot_outfit` の 1 つで、引数で服を選ぶ。
  - PC のテスト（ランダムなトレース 40 本を含めて 175 件）と、QEMU のテスト（133 件）に合格した。仕様の安全性の検査（4 回）でも違反はなかった。
  - 実機で確かめたもの（シリアルからイベントを流して）: 設定画面のイベントでの着替え、どちらの服も再起動後に残ること、実際の Claude に 1 回頼んだ着替え（頼んでから返事まで 6.1 秒。Claude に 2 回送った）。
  - 顔 1 枚（100 枚の平均の中央値）は、待機中の普段が 44.9 ms（43.3〜48.6）、ハッカーの服が 51.4 ms（48.8〜53.9）。ハッカーの服で、PC から `/state` を続けて読んでいる間は 57.2 ms（56.8〜61.8。3 回だけの測定）。今の上限の 10 fps（100 ms）には収まるが、20 fps の目安（50 ms）は超える。
  - 20 回着替えても、内蔵 RAM の空き（約 72〜73 KB）と最大の連続空き（34.8 KB）は変わらなかった。パニックと意図しない再起動は 0 件。
  - **まだ確かめていないもの**: 指での「服装」ボタンの操作、本体の液晶での見え方、保存できないときの警告、見張り中の着替え（実機）、Telegram から頼んだ着替え、会話で普段の姿に戻すこと、長い時間での RAM の減り方。
- **mbedTLS が送信バッファーを余分に取る不具合は、この版には当てはまらない。** ESP-IDF 6.0.1 の動的バッファーは、レコードの付加分を 2 回足す（Cardputer ADV の設定では、確保 1 回につき 333 バイト。漏れではなく、解放すると戻る）。この処理は `CONFIG_MBEDTLS_DYNAMIC_BUFFER=y` のときだけビルドに入る。この版では無効で、書き込んだ ELF にもその関数がないことを確かめた。mbedTLS が通常の確保で使うメモリも PSRAM から取る（AES の DMA 用などは別）。**この設定を有効にするときは、cardputer-adv-pocketjs の `main/pocket/pocket_tls_txfix.c` と同じ対応が要る。** 記録は、そのリポジトリの `docs/platform/idf-tls-txbuffer-report.md`（コミット `fb41a020` の 674 バイトは誤りで、333 バイトに訂正されている）。
- 本体での画面の見え方（顔と首の向きがそろって見えるかも）、QR コードのスマホでの読み取り、長押しは、この版でもまだ確かめていない。
- フォントにない字は、何も描かれず幅も取らない。JIS 第 1 水準の漢字はすべて入っているが、第 2 水準は 551/3,390 字（約 16%）だけ。

### 15.3 §14 からなくすもの

| §14 にあったもの | 簡素版 |
|---|---|
| ActivityManager（専用タスク + イベントキュー） | `mode.cpp` の関数。`mode_post()` は小さなキューで main ループが処理する |
| ResourceArbiter、`request(資源, 層, 期限)` / `release()` / `on_revoke()` | なし。止める・始めるは enter / exit に直接書く |
| 状態 6 つ（Boot / Idle / Conversing / Announcing / Busy / Dormant / Recovering） | **3 つ**（Idle / Talk / Announce）。休眠は今の idle shutdown をそのまま Idle の中で扱う。失敗したら Idle に戻るだけ |
| 領域 B（前面）・領域 C（通信）の状態機械 | `ui_app_open` フラグと、`wifi_up` / `online` / `tailnet_up` のフラグ |
| TLS の口の数の管理 | なし。`next/` では zclaw の `http_gate`（HTTPS を 1 本ずつにする鍵）をかけない（Telegram を受ける間、最大 30 秒持つので、返事が送れなくなるため）。Realtime の WSS を足すときに、内蔵 RAM を測り直す |
| L1〜L4 の層、`platform/` 以下の細かいディレクトリ、DisplayService | §15.1 の 6 ディレクトリと `avatar_set_layout()` |
| ToolRegistry の visibility ビット・実行方式の指定 | ツール 1 つにつき「名前・説明・スキーマ・関数・音声から呼べるか（bool）」だけ |

残すもの: §14.3 の「Announce 中はウェイクワードと追跡を止めて TTS にメモリを回す」という判断、§14.6 の通知の扱い、§14.8 のログマーカー、§14.9 の計測項目。

### 15.4 状態遷移（簡素版）

```mermaid
stateDiagram-v2
    [*] --> Idle: 起動完了
    Idle --> Talk: ウェイクワード / 画面タップ / 頭タッチ
    Talk --> Idle: 終了 / 無音タイムアウト / 切断 / 失敗
    Idle --> Announce: 通知が発火
    Announce --> Idle: 読み上げ完了 / 頭タッチ / 失敗
```

- Talk 中に通知が来たら、Realtime にテキストで差し込む（モードは変えない）
- Announce 中に通知が来たら、キューに積む
- Telegram からの依頼は、どのモードでも裏で処理する。首・LED・表情のツールはその場で、写真と音のツールは Idle に戻るまで待たせる

### 15.5 量の見込み

§6 の新規コード約 7,400 行のうち、ActivityManager / ResourceArbiter / EventBus / DisplayService / ToolRegistry の汎用部分がなくなるので、
**約 5,000〜5,500 行**に減る見込み（概算）。既存の改修量はほぼ同じ（`hal_bridge` と `Hal` を `devices/` に畳む分が増え、modifier まわりが減る）。

### 15.6 モードでメモリを共有する案（2026-12-01 追加、未実装）

音声などを足すとき、同時に動かない処理どうしで内蔵 RAM の 1 つの領域（アリーナ）を共有し、順番に使うことを検討する。確保と解放をくり返さず、必要な内蔵 RAM の合計も減らすため。**今は、共有できる処理が 2 つそろっていないので入れない。** 音声と TTS はまだ空の実装で、人の追跡もない。

共有できるかどうかは、仕様の資源の表（`wantRes`）で決める。モードは 1 つだけなので、行が違う処理は同時に**始めない**。

| モード | 使うもの |
|---|---|
| Idle | ウェイクワード（AFE）、ビート検出、人の追跡。**3 つは同時に動くので、3 つの間では共有しない** |
| Talk | Realtime の音声 |
| Announce | sanoTTS（アリーナのメモリを、使う側が渡せる）。`sramExclusive` で、AFE・追跡と同時に動かないことを検査している |
| Sentry | 映像の配信と比べ。`cameraOneOwner` で、追跡と同時に動かないことを検査している |

一番の候補は、sanoTTS のアリーナ（見積もり 約 139 KB）と、AFE・追跡の作業領域。ただし、**今の空き（約 80 KB、最大の連続空き 約 43 KB）では、139 KB を内蔵 RAM に取れない。** 先に、PSRAM に置いたときの速さと、AFE と追跡のライブラリに外からメモリを渡せるかを確かめる。

共有するための条件（**全部**満たすこと）:
1. 同時に動かないことを、仕様の不変条件で検査できる。
2. 前の処理が止まり、**DMA・割り込み・ほかのタスクもその領域を使っていないと確かめてから**、次に渡す。`mode.cpp` は「全部止めてから始める」順番で、渡す所もここだけにする。ただし、**止める関数が戻っても、処理が終わったとは限らない。** たとえば今の `devices_camera(false)` は旗を下ろすだけで、撮影中の 1 枚は続く。止める側で、終わるまで待つようにする。
3. 使う側がメモリを渡せる。または、終えるときに領域全体を捨てられる。ライブラリが中で `malloc` するものや、次のモードに残すデータは入れない。
4. 待つ時間の上限が決まっている。前の処理が止まらなければ、渡さずに次をあきらめる（読み上げなら文字だけ出す）。
5. 大きさは、どのモードでも足りる最大に決める。共有する前と後で、空きの合計・`heap_block`・最小の空きを測り、3 つとも今より悪くならないときだけ入れる。

共有しないもの:
- **JPEG の符号器（内蔵 約 6.4 KB）**: 仕様では、見張り以外のときも、エージェントや音声から写真を撮ることがある。メモリもライブラリが自分で取る。
- **顔の z バッファー（6.4 KB）と LCD の帯（12.8 KB）**: モードが違っても、画面を描くたびに使うことがある。
- **`brain`、`tg_poll`、`tg_photo` のスタックとバッファー**: Telegram を受けながら返事を送り、見張りの知らせも送るので、同時に動く。直列にすると、Telegram を受ける間は最大 30 秒、Claude を待つ間は最大 120 秒、ほかが遅れる。
- **会話の JSON**: 次のターンに残す（PSRAM）。

## 16. セントリーモード（2026-11-30 追加。3D プリンターの見張り）

元のファームの「CAMERA」画面（アプリ `app/lib/view/home/monitoring_camera.dart`。中継サーバー経由で 0x05 で配信を始め、350 ms ごとの JPEG、0x04 で首）と同じことを、**スマホのブラウザから tailnet 越しに直接**行う。アプリの入れ直しは要らない。状態と遷移は `spec/stackchan.qnt` の `Sentry`（Mode の 4 つ目）が正。

| 決めたこと | 中身 |
|---|---|
| 見る手段 | 端末の esp_http_server（tailnet と LAN の両方で待ち受け）がページを返す。映像は MJPEG（`multipart/x-mixed-replace`）、首は上下左右のボタン（→ `remoteCmd`） |
| 始める・終える | ページの「見張りを始める」（`sentryStart`。スマホがつないでいること）／ページの「終える」か本体の画面の長押し（`sentryStop`） |
| 本体の振る舞い | 見張り専念。資源の表で、ウェイクワード・人の追跡・待機の動き・ビートは止まり、カメラ（`res.camera`）がつく。画面は暗めにして、「セントリーモード」と本体のページの QR コード（`http://<IP>/`）だけを出す。消灯しない。首を動かすのはスマホだけ（エージェントの Motion は Busy） |
| そのまま動くもの | Telegram の受信とエージェント（写真ツールは撮れる）。「喋る」の通知は読み上げずに積み、終えたら読む |
| 止まったら知らせる | 1 分ごとに縮小した映像を前と比べる（`sentryFrame(changed)`）。動いていたものが 5 回（`STALL_CHECKS`）続けて変わらなければ、写真つきで Telegram に 1 回知らせる。止まったままなら知らせ直さず、また動いたら数え直す。始めから止まっていたものは知らせない。首を動かした直後は比べ直す。インターネットがない間は数えたまま待つ |
| スマホを閉じたら | 見張りは続く（止まったときの知らせは Telegram で届く）。tailnet が落ちても続く |

実機（CoreS3）で確かめたもの: 家の Wi-Fi のブラウザから始めること、映像（約 3 枚／秒）、首の左右、同じ LAN の PC から tailnet の 100.x 経由で始めて終えることと映像（§11 A）。まだ確かめていないもの: 本体の画面と QR コードの見え方、長押しで終えること、止まったときの Telegram の通知、tailnet 越しの首の操作、外出先からの利用。
