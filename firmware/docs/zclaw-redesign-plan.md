# 再設計案2 — xiaozhi を外し、zclaw 由来のエージェント中心で組み直す

作成: 2026-11-30 / 対象: `firmware/agent/`

> **今の形は §15 と §16（実装済み）。** それより前の節は経緯で、git の履歴にある。
> 状態遷移の正は Quint の仕様 [`firmware/spec/`](../spec/README.md)（`stackchan.qnt`）。C の中心部 `components/sc_core` はこれを写したもの。
> 使い方とビルドは [agent/README.md](../agent/README.md)。旧ファーム（xiaozhi 版）は [current-state-and-structure.md](current-state-and-structure.md)。

---

## 1. 目的と前提

- StackChan を **本体だけで動く常駐エージェント**にする。中心は zclaw（tnm/zclaw v2.13.0, MIT, C）由来のエージェント核。
- 音声会話、Telegram、ブラウザのページを、同じ核の入出力として扱う。
- xiaozhi-esp32 への依存をなくし、必要な部分だけ自前化する。

## 10. 決定事項（2026-11-30）

| # | 項目 | 決定 |
|---|---|---|
| 1 | xiaozhi.me 経由のエージェント | 廃止 |
| 2 | M5 アカウント・アプリストア・EzData | 廃止 |
| 2' | 遠隔操作 | 残す。経路は Tailscale（§11 A） |
| 3 | 通知 | 端末内 TTS（sanoTTS-jp）で喋らせる（§11 B） |
| 4 | LLM | Anthropic (Claude)。既定のモデルは `patches/zclaw.patch`（`config.h`）で決める |
| 5 | テキスト窓口 | Telegram のみ |

## 11. 採用している外部部品

### A. Tailscale — microlink（[CamM2325/microlink](https://github.com/CamM2325/microlink) 2.3.0）

- 取り込みは `agent/main/idf_component.yml` の `override_path`（`agent/microlink`。`patches/microlink.patch` で cJSON を jscan に置き換える）。コードは `agent/main/net/tailnet.cpp`。
- WireGuard の口は lwIP の通常の netif なので、esp_http_server が待ち受ければ tailnet からも LAN からも届く。
- ACL に許可がないポートは、黙って捨てられる。TCP 80 と 81 の許可が要る（[agent/README.md](../agent/README.md)「Tailscale」）。
- `CONFIG_ESP_NETIF_BRIDGE_EN=y` が要る（ESP-IDF 6.x の `netif_callback_fn` と、microlink が `netif->state` に置くものがぶつかるため。`sdkconfig.defaults.cores3` / `.mosaico`）。
- ノード鍵の期限切れは本体から更新できない。管理画面で key expiry を無効にする。

### B. 日本語 TTS — sanoTTS-jp（[ayutaz/sanoTTS-jp](https://github.com/ayutaz/sanoTTS-jp)）

- 漢字かな交じり文をそのまま入力でき、形態素解析も端末内。使い方は `agent/main/voice/tts.cpp`。重みと辞書は flash の区画（`tts_model` `tts_dict`）を mmap して読む。
- **ライセンス**: コードは MIT。モデルの重みは独自ライセンス（LicenseRef-sanoTTS-jp-Model-1.0）。再配布のときはクレジット表記が要り、出力音声の用途制限が利用者に伝わる。ファームを配るなら利用規約に書く。詳しくは `agent/sanotts/LICENSE-MODEL.md`。

## 12. メモリと flash

数字は変わるので、ここには書かない。flash の配分は [agent/partitions.csv](../agent/partitions.csv)。内蔵 RAM の空きは、本体の `/state`（`heap` `heap_block` `heap_min`）で測る（[agent/README.md](../agent/README.md)）。

---

## 15. 簡素版の構成（今の形）

層の番号、汎用のイベントバス、汎用の資源調停は作らない。やりたいことは 4 つだけ: 声で会話する、Telegram で頼まれて動く、決めた時刻に喋る、人を見て首を向ける。

```
main/
  main.cpp        起動の順番だけ
  mode.cpp        資源を止める・始める順番（enter / exit を 1 か所に書く）
  devices/        板の初期化とドライバー
  robot/          首・顔・LED の動き
  voice/          マイク・スピーカー、文字起こし、Realtime、sanoTTS
  brain/          zclaw（component）と Claude とのやりとり
  apps/           本体の画面
```

### 15.2 決まり

1. **依存は一方向。** `apps` と `brain` → `mode` → `voice` と `robot` → `devices`。下から上へ知らせるのは `mode_post(event)` の 1 本だけ。
2. **ハードへの入口は `devices/` の関数。** 基底クラスの継承は使わない。
3. **本体の方針は `mode.cpp` にだけ書く。** 今の状態に合わせて、止めてから始める順で資源を切り替える。
4. **首・顔・LED の持ち主は 1 つ。** 仕様が決め、`mode.cpp` が `robot_give` で渡す。
5. **LVGL は使わない。** `apps/` が 320×20 の帯に描き（`text.cpp`、`ui.cpp`）、`devices/` が液晶に送る。画面の字は mu の TrueType で描く（`agent/font/jp_sans.ttf`。区画 `font`）。
6. **zclaw から使うのは、通信（`llm.c`）・Telegram・回数制限だけ。** 会話の進め方（`agent.c`）は使わない。状態は仕様（`sc_core`）が、会話は `components/zclaw/zc_json.c`（2026-12-11 までは `brain/chat.cpp`）が持つ。zclaw の `http_gate`（HTTPS を 1 本ずつにする鍵）はかけない（Telegram を受ける間、最大 30 秒持つため）。
7. **ツールは `robot_motion`・`robot_outfit`・`robot_draw`・`robot_slides`・`robot_doc` だけ**（`components/zclaw/zc_json.c`）。写真・記憶・予定はまだつないでいない。

内蔵 RAM は足りないので、新しい機能を足すときは、空きの合計と `heap_block` の両方をくり返し動かして測る。フォントにない字は、何も描かれず幅も取らない（第 2 水準の漢字は一部だけ）。

flash の区画（`agent/partitions.csv`）: アプリ 4 MB（0x20000〜）、`skk_dict` 0x420000、`stt` 0x620000、`tts_model` 0xa50000、`tts_dict` 0xaf0000、`model`（WakeNet）0xcd0000、`en_kana` 0xd20000、`font` 0xde0000。

### 15.4 状態遷移

モードと遷移は [../spec/stackchan.qnt](../spec/stackchan.qnt) を見る。ここには書かない。

### 15.6 内蔵 RAM のアリーナの共有（実装済み）

同時に動かない処理（読み上げ、文字起こし、ウェイクワード・追跡、カメラ、Realtime）は、起動の最初に取った内蔵 RAM の領域（アリーナ）を順に使う（`agent/main/devices/arena.cpp`）。

- 使うものは仕様の `arenaUsers` で数えて 1 つまで。不変条件 `arenaOneOwner` で検査する。
- `mode.cpp` が「止めてから始める」順で渡す。借りた塊が全部返るまで、次の持ち主に渡さない。
- 小さな塊（1 KB 未満）や PSRAM は、ふつうのヒープから取る。

## 16. セントリーモード（3D プリンターの見張り）

スマホのブラウザから tailnet 越しに映像（MJPEG）を見て、首を動かし、止まったら Telegram に写真つきで知らせるモード。始める・終えるイベント、資源の表、止まったと見なす回数（`SC_STALL_CHECKS`）は仕様（`stackchan.qnt` の `Sentry`）と `components/sc_core` が正。ページは `agent/main/net/web.cpp`。使い方は [agent/README.md](../agent/README.md)。
