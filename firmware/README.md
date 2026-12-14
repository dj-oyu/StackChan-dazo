# StackChan のファーム

| フォルダー | 中身 |
|---|---|
| [agent/](agent/README.md) | ファーム本体。ビルド・書き込み・使い方はここ（CoreS3 は ESP-IDF v6.0.1、ESP-Mosaico は v6.2） |
| [spec/](spec/README.md) | 状態と遷移の仕様（Quint） |
| `components/` | 仕様を写した C（`sc_core`）、入出力（`sc_console`）、フォントの元（`jp_font`） |
| `test/` | PC のテスト（`host/run.sh`）、QEMU（`qemu/run.ps1`）、描画の測りもの（`mu_suite`・`mu_render`・`clock`） |
| `docs/` | 設計と調査の記録 |
| `patches/`・`repos.json`・`fetch_repos.py` | 外から取ってくる部品と、それに当てるパッチ |
| `tools/` | 行数などの検査（`harness/check.py`）、顔の道具（`face3d`）、エコーの測定（`echo_probe.py`） |

旧ファーム（xiaozhi 版、ESP-IDF v5.5.4）は、タグ `old-firmware` にあります。
