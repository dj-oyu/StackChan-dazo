# AGENTS.md — StackChan（firmware/agent）

本体だけで動くエージェントの StackChan。将来は電子工作のお供にする（隣の画面に図や動く絵を出して説明する）。
今開発しているのは `firmware/agent/`（CoreS3 と ESP-Mosaico）。`firmware/main/` と `xiaozhi-esp32/` は旧ファーム、`app/` `server/` `remote/` `hardware/` は元の M5Stack のもの。

## 1. 公理
1. **状態の正本は仕様。** 状態と遷移は `firmware/spec/stackchan.qnt` にだけ書き、C（`components/sc_core`）はそれを写す。棄却: 各画面・各機能が自分で状態を持つ（停止と開始の競合が見えなくなるため）。
2. **持ち主は 1 つ。** 首・顔・LED・内蔵 RAM のアリーナは、仕様が決めた 1 つだけが使う。止めてから始める。棄却: 汎用の資源調停やイベントバス（§15.3）。
3. **依存は一方向。** `apps`・`brain` → `mode` → `voice`・`robot` → `devices`。向きは `check.py` が検査する。
4. **考える部分は PC で試せる。** 計算と読み取りは ESP-IDF に依存させず、ハードに触る薄い部分と分ける。
5. **小さく保つ。** 行数・ファイル数・状態の数には上限がある（`firmware/tools/harness/budget.json`）。増やすなら理由を書く。
6. **秘密は NVS だけ。** 公開リポジトリなので、鍵・URL・トークンをコード・コメント・ログ・コミットに書かない。
7. **絵は変換までが StackChan。** SVG は `components/draw` で中間の形（IR）にして送り、描くのは相手の画面。SVG とプロトコルの公理は `firmware/agent/svg/AGENTS.md` が正本で、ここに写さない。

設計の細部と経緯は `firmware/docs/zclaw-redesign-plan.md` §15、使い方は `firmware/agent/README.md`。

## 2. 進め方
1. 触る領域のスキルを先に読む。考え方のスキルは `.claude/skills/`（いつ使うかは `skill-evolution`）。SVG・描画・ノード間の通信は `firmware/agent/svg/.claude/skills/`（取得: `firmware` で `python fetch_repos.py agent/svg`）。
2. 順番は **テスト（赤）→ 仕様 → C**。状態に触らない変更も、テストを先に足す。
3. `bash firmware/test/host/run.sh` を通す（先頭で `check.py` も走る）。仕様は Quint の検査まで通す。
4. CoreS3 は `pwsh -File firmware/agent/flash.ps1 -Port <COM>` で書き込む（ESP-IDF 6.0.1）。CoreS3 と Mosaico を同時にビルドしない。
5. 不具合が出たら `invariant-mining` で再発防止のテストか不変条件にする。`agent/svg` の不具合はライブラリの issue にする。
6. 報告では、確かめたことと確かめていないことを分ける。測っていない数字は書かない。
