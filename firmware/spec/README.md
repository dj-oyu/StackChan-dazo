# 状態遷移の仕様（Quint）と、それに合わせた開発の進め方

新しい StackChan（[zclaw-redesign-plan.md](../docs/zclaw-redesign-plan.md) §15）がとりうる状態と遷移は、すべて [stackchan.qnt](stackchan.qnt) に書きます。
C の中心部 [`components/sc_core`](../components/sc_core) は、この仕様を 1 対 1 で写したものです。
**仕様にない状態・遷移は実装しません。** 仕様を変えるときは、テスト → 仕様 → C の順に直します。

| ファイル | 中身 |
|---|---|
| [stackchan.qnt](stackchan.qnt) | 状態 `w`（1 つの記録）、方針の純粋な関数、遷移 72 個（`canX` と `fX` の組）、不変条件 42 個 |
| [stackchan_test.qnt](stackchan_test.qnt) | シナリオのテスト 137 本（成功の経路と、失敗のそれぞれの経路） |
| [../components/sc_core](../components/sc_core) | C の実装（`sc_can()` / `sc_apply()`）。入出力も ESP-IDF への依存もない |
| [../test/host](../test/host) | PC 上のテスト。Quint のトレースを C で 1 歩ずつ再生して、状態が一致するかを比べる。顔と首の動き（`next/main/robot/motion.cpp`）のテストもある |
| [../next](../next) と [../test/qemu](../test/qemu) | 新しいファームと、QEMU（ESP32-S3）上のテスト。同じトレースを UART で流し、状態と資源の切り替えを比べる |
| [../tools/harness](../tools/harness) | 過剰設計・過剰実装を止める検査（`budget.json` の上限と決まり） |

## 進め方（red → green）

1. **テストを書く。** `stackchan_test.qnt` にシナリオを足します。`quint test stackchan_test.qnt` で落ちることを確かめます（red）。
2. **仕様を書く。** `stackchan.qnt` の遷移・方針・不変条件を直し、`quint test` を通します（green）。そのあと、次の 2 つも通します。
   - `quint run --invariant=safety`：ランダムにたどって、不変条件が破れないこと
   - `quint verify`：深さを決めて、全通りを調べること
3. **C を直す前に、PC のテストを回す。** `bash firmware/test/host/run.sh` を回し、新しいシナリオのトレースで C が仕様と食い違うことを確かめます（red）。
4. **C を直す。** `sc_core.c` を直して、`run.sh` を通します（green）。`SIM=100` を付けて、ランダムなトレース 100 本でも確かめます。
5. **QEMU で確かめる。** `pwsh -File firmware/test/qemu/run.ps1` でファーム（`next/`）をビルドし、QEMU 上で同じトレースを流します。状態に加えて、ファームが資源と首・LED・表情を実際に切り替えたかも比べます。`mode.cpp` などファームの側を直すときは、ここで red → green にします。
6. **ハーネスを通す。** `run.sh` は、最初にハーネス（`check.py`）を回します。上限を超えたら、先に「要らないものを消せないか」を考えます。それでも必要なら `budget.json` を直し、`reasons` に理由を 1 行書きます。

```powershell
cd firmware/spec
quint test stackchan_test.qnt
quint run stackchan.qnt --invariant=safety --max-steps=50 --max-samples=1000
quint verify stackchan.qnt --invariant=safety --max-steps=4
```

```powershell
bash firmware/test/host/run.sh
```

- 必要なもの：Quint 0.34、Java 17 以上（`quint verify` 用。初回に Apalache が自動で取得されます）、Python 3、zig（`zig cc` を C コンパイラーとして使う）
- `quint run` の `--observation=seenSafeMode` などで、その状態に実際にたどり着けることも確かめられます

## とりうる状態

`w` の中身は次の 8 つの区分です。数は `budget.json` の `spec_variants` で固定してあり、増やすと検査で止まります。

| 区分 | 状態 |
|---|---|
| 画面 | Boot / Onboarding（入力 → 確認中 → 失敗。入力の間は Telegram の手順のページ `guide`）/ Avatar（ホーム）/ Settings / Updating / SafeMode / PowerOff。画面が消えているか（`asleep`）、ログの見え方（`log`・`logBack`）、返事の吹き出しの残りのページ（`bubble`）、写真の確認パネルが出ているか（`overlay`） |
| 起動と保存されている設定 | 設定済みか、起動が安定したか、起動直後の失敗の数（4 回でセーフモード）、更新の確定待ち、新しいファームか、電池（Ok / Low / Critical）、時刻合わせ済みか、定期実行の数 |
| 通信 | Wi-Fi ⊃ インターネット ⊃ Tailscale ⊃ アプリの遠隔操作 |
| モード | Idle / Talk / Announce |
| 会話（Talk の中） | 接続中 / 聞いている / 応答中。応答中の音声ツール呼び出し（1 つまで） |
| 資源 | WakeNet・追跡・待機の動き・ビート・Realtime・TTS・画面。(画面, モード, asleep) の表 `wantRes` で決まる |
| 首・LED・表情 | 要求元 6 つの要求の集合。優先度は 遠隔操作 > ツール > モードの表示 > 追跡 > 待機の動き・ビート |
| エージェント | Ready / AwaitLlm / Backoff / RunTool / Done。受信キュー（4）、一時停止、履歴、ツールの実行記録 |

### ツールの結果は 7 つ

`TOk` は、実行して効いたことを確かめた（首が目標角度に届いた、写真が撮れた）ときだけです。それ以外の 6 つは、すべて `is_error: true` で LLM に返します。

| 結果 | 実行したか |
|---|---|
| `TOk` | した（効いた） |
| `TFail` | した（効かなかった） |
| `TTimeout` | した（期限切れ） |
| `TBadArgs` | しない（引数が違う） |
| `TUnknown` | しない（ないツール。音声に見せていないものもこれ） |
| `TDenied` | しない（cron のターンでの `cron_set`、定期実行が満杯） |
| `TBusy` | しない（今のモード・画面では使えない） |

実行してよいかは `precheck()` の表 1 つで決まり、Telegram・cron・音声の 3 つで共通です。

## 不変条件（42 個、`safety` にまとめてある）

| 区分 | 確かめていること |
|---|---|
| 資源 | 資源はいつも表どおり。TTS は WakeNet・追跡と同時に持たない（内部 SRAM）。Realtime はオンラインのときだけ。会話・読み上げ中は画面がついている。ホーム以外ではモードは Idle で、首・LED・表情を誰も動かさない |
| 通信 | Wi-Fi ⊃ インターネット ⊃ tailnet ⊃ 遠隔操作の順を崩さない。設定なしにつながらない |
| 首・LED・表情 | 要求は、出している側が生きているときだけ残る（追跡が止まれば追跡の要求も消える）。会話・読み上げ中は LED と表情をモードの表示が持つ |
| 通知 | 黙って消えない（発火した数 = 読み上げ + 中断 + 吹き出しだけ + 差し込み + 破棄 + キュー + 読み上げ中）。キューは 3 まで |
| エージェント | すべての tool_use に結果がある。`is_error` は `TOk` 以外で true。返事はターンの終わりにちょうど 1 回。失敗したターンは履歴に残さない。ラウンド 5・送信 3・受信 4・定期実行 16 まで。更新中・セーフモードでは動かない |
| ツール | 写真・音・`cron_set` は表が許したときだけ実行する。同じ呼び出しを 2 回処理しない |
| 起動 | セーフモードは失敗 4 回のあとだけ。更新の確定待ちは新しいファームで動いているときだけ |

再起動・電源断で消えたもの（キューの通知、受信キュー、途中のターン、音声ツールの呼び出し）は、数として残します（`dropped` / `inboxDropped` / `lostTurns` / `cancelledCalls`）。

## 過剰設計・過剰実装を止める検査（`tools/harness/check.py`）

| 検査 | 止めるもの |
|---|---|
| states | 仕様の状態の数が `budget.json` と違う（黙って状態を増やす） |
| events / parity | 遷移が上限を超える。C の遷移の表と仕様の遷移がずれる（仕様にない遷移の実装、実装し忘れ） |
| untested | シナリオのテストがない遷移 |
| unused-spec / unused-api | 使われていない仕様の定義。PC のテストから呼ばれていない C の公開関数 |
| size | ファイルと置き場所ごとの行数・ファイル数の上限（§15.5 の見込み 5,000〜5,500 行を割り振る） |
| forbidden | 中心部での動的メモリ・ESP-IDF・関数ポインター・ログ。汎用の仕組みの名前（Manager / Registry / Bus / Arbiter など） |
| layers | §15.2 の依存の向きに反する include |

わざと違反を入れた 5 通りで、どれも止まることを確かめてあります。
- 中心部での `malloc`
- `ToolManager` という名前
- 仕様にない遷移
- モードの追加
- 使われていない定義

使われていない static 関数は、コンパイラーが止めます（`-Wall -Werror`）。

## エージェントの様子と、会話の履歴

- **様子（`Obs.mood`）**: エージェントの状態から計算するだけの値で、待機中の顔と首の動きを選びます。考えている・送り直しを待っている・ツールを使っている間は `Thinking`、返事ができたら `Replying`、失敗したら `Sorry`、それ以外は `Calm` です。首・LED・表情の持ち主は変わりません。
- **会話の履歴（`MAX_HISTORY` = 24）**: ターンを始めるときに 24 件以上たまっていたら、全部忘れて始めます。返ってきた thinking は、同じ会話の中でそのまま送り返す決まりなので、古いものだけを消すことはできません。1 ターンで増えるのは最大 21 件なので、C の容量 64 を超えることはありません（コンパイルのときに確かめます）。
- **ツールの実行の記録（`execs`）**: 仕様は全部残し、C は新しい 64 件だけを残します。仕様のトレースは 64 件より短いので、比べても差は出ません。この違いは、`replay.py` の `long_run`（ツールを使う会話を 100 回続ける）で確かめます。

## まだ仕様にないもの（ここを足すときも、テストから）

- Onboarding の入力項目ごとの検証と、Settings の各画面。画面の中の操作で、状態には効かないものは書いていません
- 時間。タイムアウトや期限は「起こった」というイベントとして扱い、何秒かは書いていません
- 「いつか必ずそうなる」という性質（キューの通知はいつか読み上げられる、など）。いまは上限の不変条件で代わりにしています
- `quint verify` で調べた深さは 4 歩までです。それより長い経路は、ランダムな探索と PC のテストで確かめています
