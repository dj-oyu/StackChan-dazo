# 旧ファーム（xiaozhi 版、`firmware/main`）

このファイルは旧ファームの説明です。ESP-IDF は v5.5.4 を使います（下の Tool Chains）。

- 新しいファーム（zclaw 版）: [agent/README.md](agent/README.md)（ESP-IDF v6.0.1。ESP-Mosaico は v6.2）
- 状態と遷移の仕様: [spec/README.md](spec/README.md)。旧ファームの画面遷移は [docs/current-state-and-structure.md](docs/current-state-and-structure.md)

## Build

### Fetch Dependencies

```bash
python3 ./fetch_repos.py
```

### Tool Chains

[ESP-IDF v5.5.4](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32s3/index.html)

### Build

```bash
idf.py build
```

### Flash

```bash
idf.py flash
```

## GPT (OpenAI Realtime) provider

In addition to the default Xiaozhi server, this firmware can talk directly to
OpenAI's **Realtime API** (speech-to-speech). Get an API key from
<https://platform.openai.com/>.

### 1. Provide the OpenAI API key

There is **no on-device UI for the API key**; set it one of two ways:

- **Build time (menuconfig):**
  `idf.py menuconfig` → **Xiaozhi Assistant** →
  - `OpenAI API key` (`CONFIG_OPENAI_API_KEY`)
  - `OpenAI Realtime model` (default `gpt-realtime-2`)
  - `OpenAI Realtime voice` (default `alloy`)
  - `OpenAI Realtime instructions` (system prompt)

  ⚠️ The key is then baked into the firmware image. **Do not commit `sdkconfig`
  with a real key** (it would leak it). Prefer NVS below for real keys.

- **Runtime (NVS, no rebuild):** values in the NVS namespace **`openai`**
  override the build-time defaults. Keys: `api_key`, `model`, `voice`,
  `instructions`, `url`. NVS takes precedence; the `CONFIG_*` values are only
  fallbacks. This lets you ship firmware without an embedded key and provision
  per device.

### 2. Select the GPT provider on the device

Open the **Setup** app → **AI provider** → choose **GPT** → **Confirm**
(this writes NVS `agent/provider = "gpt"`; choose **Xiaozhi** to switch back).

Once selected and a key is present, say the wake word ("Hi, Stack-Chan") and talk;
the reply is streamed as speech and shown in the speech bubble. The model, voice
and instructions can be changed without reflashing by editing the `openai` NVS
namespace.

## Grok (xAI Voice Agent) provider

xAI's **Grok Voice Agent API** is OpenAI-Realtime-compatible and uses the same
speech-to-speech path as the GPT provider — only the endpoint
(`wss://api.x.ai/v1/realtime`), the API key and the session config differ. Get an
API key from <https://console.x.ai/>.

### 1. Provide the Grok API key

Same two options as the GPT provider, but in their own namespace:

- **Build time (menuconfig):**
  `idf.py menuconfig` → **Xiaozhi Assistant** →
  - `Grok (xAI) API key` (`CONFIG_GROK_API_KEY`)
  - `Grok voice model` (default `grok-voice-think-fast-1.0`)
  - `Grok voice` (default `eve`; also `ara`, `rex`, `sal`, `leo`, or a custom voice ID)
  - `Grok instructions` (system prompt)

  ⚠️ Same warning as above — the key is baked into the image; prefer NVS for real keys.

- **Runtime (NVS, no rebuild):** values in the NVS namespace **`grok`** override the
  build-time defaults. Keys: `api_key`, `model`, `voice`, `instructions`, `url`.

### 2. Select the Grok provider on the device

Open the **Setup** app → **AI provider** → choose **Grok** → **Confirm**
(this writes NVS `agent/provider = "grok"`).

The model is pinned via the URL query parameter; change it without reflashing by
editing `grok/model` (or `grok/url`) in NVS.

## 旧ファームの注意

- 首の向き（`person_track.h` の `kYawDir` `kPitchDir`、どちらも +1）が、人のほうを向く向きか、実機で確かめていない。逆なら符号を反転する。
- 人の検出は、まだ途切れやすい（モデルのスコアが 2 値に近い）。机の距離でも悪ければ、カメラの露出・ゲイン制御（V4L2）か、複数の切り出しでの検出を試す。
- アバターの表示を、通常・人の追跡・ビートの 3 つで取り合っている。表示の持ち主と優先度を決めて、`StackChanAvatarDisplay` の近くに集める。
- 追跡の重い処理（推論、プレビュー作り、LVGL の画像の差し替え）のフレーム時間とタスクの優先度は、まだ測って整えていない。
- 暗さの判定（`kFlatStd`＝10 付近）で、プレビューが出たり消えたりするかもしれない。入る・出るのしきい値を分けるヒステリシスは未実装。
- esp-dl 3.3.0 は ESP-IDF v6.0 でそのままではビルドできない。`managed_components` を作り直したら、ビルドの前に `python tools/patch_esp_dl_for_idf6.py` を実行する（何回実行してもよい）。
- `TIE728_BOOST` を消すと、推論が約 300 ms に落ちる。
- `idf.py monitor` は TTY が要るので、エージェントからは使えない。シリアルは COM3 を直接読む（DTR・RTS を false にして、リセットを避ける）。
- パーティションの配置を変えたときは、USB で全部書き直す（Wi-Fi の設定は NVS の位置が同じなので残る）。
