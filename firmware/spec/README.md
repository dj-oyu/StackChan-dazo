# 状態遷移の仕様（Quint）と、それに合わせた開発の進め方

StackChan（[zclaw-redesign-plan.md](../docs/zclaw-redesign-plan.md) §15）がとりうる状態と遷移は、すべて [stackchan.qnt](stackchan.qnt) に書きます。
C の中心部 [`components/sc_core`](../components/sc_core) は、この仕様を 1 対 1 で写したものです。
**仕様にない状態・遷移は実装しません。** 仕様を変えるときは、テスト → 仕様 → C の順に直します。

状態・遷移・不変条件の中身は、ここには写しません。`.qnt` の定義が正です。数（状態の選択肢、遷移、行数）は `budget.json` と `quint test` の結果が正です。

| ファイル | 中身 |
|---|---|
| [stackchan.qnt](stackchan.qnt) | 状態 `w`（1 つの記録）、方針の純粋な関数、遷移（`canX` と `fX` の組）、不変条件（`safety`） |
| [stackchan_test.qnt](stackchan_test.qnt) | シナリオのテスト（成功の経路と、失敗のそれぞれの経路） |
| [voice.qnt](voice.qnt) | 音声チャット（本体だけで聞いて、考えて、喋る）の段階と数。`stackchan.qnt` が読み込む |
| [kbd.qnt](kbd.qnt) | 本体のキーボード（4×4 のフリック + SKK）の中身。`stackchan.qnt` が読み込む |
| [slides.qnt](slides.qnt) と [slides_test.qnt](slides_test.qnt) | 押せるスライド（`robot_slides`）のページの進み方。`<a href="#name">` で移り、`#reply` のときだけ AI を呼ぶ。押せる所のないページは並び順で次へ（行き先のページでも）、`next` で合流、フリックは並び順の前後。読み込める組み方（`valid`）は、C の `deck_links`（`agent/components/draw/source.cpp`）が同じに確かめ、`draw_test.cpp` が試す。`stackchan.qnt` とは独立で、`run.sh` がテストとランダムな探索を回す |
| [../components/sc_core](../components/sc_core) | C の実装（`sc_can()` / `sc_apply()`）。入出力も ESP-IDF への依存もない |
| [../components/sc_console](../components/sc_console) | イベントの名前を読み、状態を JSON 1 行で出す（PC・QEMU・実機で共通） |
| [../test/host](../test/host) | PC 上のテスト。Quint のトレースを C で 1 歩ずつ再生して、状態と、その状態で許される遷移の一覧（`obs.can`）が一致するかを比べる |
| [../agent](../agent) と [../test/qemu](../test/qemu) | ファームと、QEMU（ESP32-S3）上のテスト。同じトレースを UART で流し、状態と資源の切り替えを比べる |
| [../tools/harness](../tools/harness) | 過剰設計・過剰実装を止める検査（`check.py` と、上限と決まりの `budget.json`） |

## 進め方（red → green）

1. **テストを書く。** `stackchan_test.qnt` にシナリオを足します。`quint test stackchan_test.qnt` で落ちることを確かめます（red）。
2. **仕様を書く。** `stackchan.qnt` の遷移・方針・不変条件を直し、`quint test` を通します（green）。そのあと、次の 2 つも通します。
   - `quint run --invariant=safety`：ランダムにたどって、不変条件が破れないこと
   - `quint verify`：深さを決めて、全通りを調べること
3. **C を直す前に、PC のテストを回す。** `bash firmware/test/host/run.sh` を回し、新しいシナリオのトレースで C が仕様と食い違うことを確かめます（red）。
4. **C を直す。** `sc_core.c` を直して、`run.sh` を通します（green）。`SIM=100` を付けて、ランダムなトレース 100 本でも確かめます。
5. **QEMU で確かめる。** `pwsh -File firmware/test/qemu/run.ps1` でファーム（`agent/`）をビルドし、QEMU 上で同じトレースを流します。状態に加えて、ファームが資源と首・表情を実際に切り替えたかも比べます。`mode.cpp` などファームの側を直すときは、ここで red → green にします。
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
- `quint run` の `--observation=seenMaxRounds` などで、その状態に実際にたどり着けることも確かめられます（`seen` で始まる定義）

## 仕様に書くのは、本体が実際に起こす出来事だけ

出来事を送る側（`agent/main`）がなく、計画にもないものは、仕様から消します。消したら、C・テスト・`budget.json` も同じに減らします。
計画にあって、まだ本体につないでいないものは次のとおりです。仕様とテストには入っています。

- 定期実行（`cronFire`・`CronSet`・`ntpSync` のあとの発火）、写真（`Photo`）
- 人の追跡（`personFound` / `personLost`）、ビート（`beatOn` / `beatOff`）。旧ファームの実装と測定は、タグ `old-firmware` の `firmware/components/uhd_detect`、`firmware/docs/person-tracking-perf.md`、`firmware/docs/music-beat-reactive.md` にある
- ウェイクワード（WakeNet。今の `wake` は顔のタップだけ）、無操作で画面を消す（`sleep`）

## どこを読めばよいか

| 知りたいこと | 見る所 |
|---|---|
| とりうる状態 | `stackchan.qnt` の「型」と `World`。選択肢の数は `budget.json` の `spec_variants` で固定してあり、変えると検査で止まる |
| 資源（WakeNet・追跡・TTS・文字起こし・カメラなど）をいつ動かすか | 表 `wantRes`。内蔵 RAM の作業領域を使うものが同時に 1 つまでなのは `arenaOneOwner` |
| 首・表情を誰が動かすか | `prio`・`mayDrive`・`ownerOf` |
| ツールを実行してよいか、結果の種類 | `precheck` と `ToolOutcome`。`TOk` は「受け付けて始めた」で、ほかはすべて `is_error: true` で LLM に返す |
| 守っている性質 | `safety` に並べた不変条件。それぞれの上にコメントがある |
| 再起動で消えるもの・残るもの | `fSettingsReboot`。消えたもの（積んだ通知・受信キュー・途中のターン）は数に残す |
| エージェントの様子（顔に出す） | `moodOf`（`Obs.mood`）。状態から計算するだけで、持ち主は変えない |
| 会話の履歴の上限 | `MAX_HISTORY` と `fAgentStart`。たまったら、次のターンの始めに全部忘れる（途中だけ消すと、返ってきた thinking を送り返せない） |
| 音声チャット（VChat）の段階 | `voice.qnt` の先頭のコメントと、`stackchan.qnt` の「VChat」 |
| キーボードの見えない状態 | `kbd.qnt` の先頭のコメント |
| ハーネスが止めるもの | `check.py` の先頭のコメント |

仕様と C で違うのは 1 つだけです。ツールの実行の記録（`execs`）は、仕様は全部残し、C は新しい `SC_EXECS_CAP` 件だけを残します。`replay.py` の `long_run` で確かめます。

## まだ仕様にないもの（ここを足すときも、テストから）

- 設定の項目ごとの検証と、画面の中の操作で状態には効かないもの
- 落ちて再起動すること・電源・電池・更新。本体が自分で起こす再起動（設定画面から）だけを書いています
- 時間。タイムアウトや期限は「起こった」というイベントとして扱い、何秒かは書いていません
- 「いつか必ずそうなる」という性質（キューの通知はいつか読み上げられる、など）。いまは上限の不変条件で代わりにしています
- `quint verify` で調べた深さは 4 歩までです。それより長い経路は、ランダムな探索と PC のテストで確かめています
