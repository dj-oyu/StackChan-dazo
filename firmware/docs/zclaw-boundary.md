# zclaw との境界 — 考える部分は zclaw、見せ方は調停役

作成: 2026-12-10 / 対象: `firmware/agent/`（CoreS3 と ESP-Mosaico）/ ブランチ: `feat/zclaw-next`

> これは設計の文書。8 章の段 1・2・3 は済んだ（2026-12-11。実際と違った所は、その場所に「段 2:」「段 3:」と書いた）。行番号は、今の `agent/zclaw/main`（`repos.json` の e3ad271 に `patches/zclaw.patch` を当てたもの）と、今の `agent/main`・`spec` のもの。ただし `agent.c` の行番号だけは、段 3 のパッチを当てる前（上流のまま）のもの。
> 「見積もり」と書いた数は、測っていない。

**なぜ変えるか。** 今は zclaw の通信だけを使い（`agent/components/zclaw/CMakeLists.txt:1-3`）、ループは仕様（`stackchan.qnt` の `Phase`・`fLlm`・`fRunTool`）と `sc_core` と `brain/` に書き直している。
「状態は全部仕様に書く」を zclaw の中身にまで広げたのが原因で、zclaw の記憶・定期実行・人格を落とした。これからは、仕様が見るのは zclaw が外に出す少ない出来事だけにする。

## 1. 原則 — 3 つの役

| 役 | 持つもの | 知らないもの |
|---|---|---|
| zclaw（考える） | ループ（`agent.c`）、ツールの表、履歴、記憶（NVS）、定期実行（`cron.c`）、送り直し、回数制限、Claude と Telegram の通信 | 体・画面・声。今どの画面か |
| 調停役（決める） | 出来事を「誰に・どの出口で・どの細かさで」見せるか。ツールを今動かしてよいか。入力をいつ zclaw に渡すか | zclaw の段階（何回目か、送り直し中か、履歴の長さ） |
| 体と画面（出す） | 顔・首・画面の領域・短い声・吹き出し・字幕・Telegram への送信 | なぜ出すのか |

- StackChan の側のコードは、薄い包み（`agent/components/zclaw`）と調停役だけにする。調停役の決まりは仕様（Quint）に書く。zclaw のループは書かない。出口の取り合いは、今の仕様の仕組みを広げる。今あるのは首と表情の 2 つ（`stackchan.qnt:43-45` の `Channel`・`ReqSrc`、`prio` 196 行、`mayDrive` 206 行、`ownerOf` 216 行）。ここに「画面の領域」と「短い声」を足す。

## 2. 境界の口

### 2.1 入力（StackChan → zclaw）

今の zclaw は、キューを 1 つ持つ。中身は `channel_msg_t`（`messages.h:14-18`。`text[1536]`・`source`・`chat_id`）。
入れるのは、シリアル（`channel.c:205-208`）、Telegram（`telegram_start(queue, …)`）、定期実行（`cron.c:549-554`）の 3 か所。エージェントのタスクが 1 つずつ取り出し、終わるまで戻らない（`agent.c:768-780`）。
`source` は今 3 つ（`messages.h:7-11`）。CHANNEL は USB の管理コマンドを通す（`agent.c:317`）ので、キーボードには使わない。

足すもの（パッチ）:

```c
// messages.h の message_source_t に MSG_SOURCE_VOICE, MSG_SOURCE_KEYBOARD を足す。下は包み（zclaw.h）
bool     zclaw_start(const zc_hooks_t *hooks);                    // agent・cron・Telegram を始める
uint32_t zclaw_submit(message_source_t source, const char *text); // ターンの番号。渡せなければ 0
void     zclaw_cancel(uint32_t turn);                             // 2.4
```

- Telegram と定期実行は、渡すキューを引数で受ける（`telegram_start`・`cron.c:571`）。包みが「手前のキュー」を渡し、調停役が、始めてよいときだけ zclaw の入力キューへ移す。パッチは要らない。
- これで「喋っている間はターンを始めない」（今の `canAgentStart`、`stackchan.qnt:695`）を、定期実行にも守らせられる。今の受信キュー（`MAX_INBOX` 4）は、調停役の状態として残る。
- 段 3: `messages.h` は component の外に見せていないので、`zclaw.h` には同じ値の `zc_source_t`（`ZC_FROM_VOICE` など）を置き、`zclaw_submit` はそれを受ける。ターンの番号は `channel_msg_t` に足した `turn` で運ぶ（`messages.h` のパッチは 3 行）。`zclaw_start` が始めるのはエージェントだけ。Telegram は今の `zclaw_listen` のまま（ネットにつながってから）、定期実行は段 6。`zclaw_submit` は待たない。入力キュー（8 通）がいっぱいなら 0 を返す。

### 2.2 出来事（zclaw → 調停役）

```c
typedef enum { ZC_TURN_START, ZC_THINKING, ZC_SEARCHING, ZC_TOOL, ZC_WAITING, ZC_REPLY, ZC_TURN_END } zc_kind_t;
typedef struct {
    zc_kind_t kind;
    uint32_t turn; message_source_t source;   // turn は zclaw_submit が返した番号
    js_val text;                // 考えの断片 / 検索の言葉 / ツールの名前 / 返事。呼び出しの間だけ読める
    js_val args;                // ZC_TOOL の引数
    int seconds;                // ZC_WAITING
    bool ok; const char *reason;// ZC_TURN_END
} zc_event_t;
typedef enum { ZC_ALLOW, ZC_BUSY } zc_verdict_t;
typedef struct { zc_verdict_t (*on_event)(const zc_event_t *e, void *ctx); void *ctx; } zc_hooks_t;
```

答えを使うのは `ZC_TOOL` だけ。ほかは一方通行。`agent.c` のどこで出すか:

| 出来事 | 出す場所（`agent.c`） | 備考 |
|---|---|---|
| TURN_START | 501-505 行（履歴に足す直前） | その前で黙って捨てる道が 2 つある（9 章） |
| WAITING | 595-598 行（`vTaskDelay` の前）。`delay_ms` を渡す | 2 秒・4 秒…最大 10 秒（`config.h:71-73`） |
| THINKING・SEARCHING | 628 行のあと（返事を読めたところ） | 第 1 段階は、返事の content の中の `server_tool_use` の `query` と、ツールの前の `text` |
| TOOL | 643-670 行（`tools_execute` の前） | 答えが BUSY なら実行せず、結果に「今は動けない」と書く |
| REPLY | 696-702 行（`send_response` の代わり） | 5 章の注 |
| TURN_END | 終わる所の全部: 527・541・612・634・711・728 行 | 出口を 1 つにまとめるパッチにする |

- 文の範囲が手に入る所: 第 1 段階は、1 回ごとに返事の置き場（`agent.c:563` の `llm_request` が埋めたもの）の中。`text` に `js_val` で渡す。第 2 段階は、ストリーミングで届くひとかたまりごと。背景の点の流れ（3.4）も、同じ出来事の同じ範囲から作る。
- 呼ばれるのはエージェントのタスク。包みは中身を写して主のタスクへ渡す。`ZC_TOOL` だけは、主のタスクの答えを待つ（待つ上限を過ぎたら BUSY）。
- `send_response` は今、シリアルと Telegram の両方へ必ず送る（`agent.c:175-179`）。声の返事まで Telegram に出てしまうので、`ZC_REPLY` に置き換え、宛先は調停役が決める。
- 段 3（実際の形は `zclaw.h`）: `source` は `zc_source_t`。`text` は、REPLY だけがエスケープを直した文で、THINKING・SEARCHING・TOOL は返事の本文の中の JSON の文字列（`js_str` で読む）。`status`（最後の HTTP の番号）を足した。失敗のときは文を REPLY で出さず、TURN_END の `reason` だけを出す（cancelled・paused・duplicate・rate_limited・no_key・unreachable・truncated・bad_response・refused・rejected・too_long・max_rounds）。受け取った 1 通ごとに TURN_END が必ず 1 回出る。コマンド（`/stop` など）は TURN_START なしで REPLY と TURN_END、捨てたものは TURN_END だけ。THINKING・SEARCHING は、道具を呼ぶ返事と途中で止まった返事（`pause_turn`）のときだけ出す。
- 段 3 でまだしていないこと: 包みは出来事を写さない。`on_event` は、エージェントのタスクからそのまま呼ばれる。主のタスクへ渡すことと、`ZC_TOOL` の答えを待つ上限は、段 5 でつなぐときに作る。

### 2.3 ツール（ロボットの動き）と門

今の表は、`tools.c:22-24` が `builtin_tools.def` を読み込んで作る、変えられない配列。関数の形は `tools.h:8` で、変えない（引数の `cJSON` は 4 章のにせもの）。`tools.c`（58 行）は、同じ `tools.h` の口を持つ自前のファイルで置き換え、表を自分で持つ（5 章）。

```c
// 自前の表（tools.c の置き換え）。関数の形は tools.h:8 のまま: bool (*)(const cJSON *input, char *result, size_t result_len)
TOOL_ENTRY("robot_motion", "…", s_motion_schema, zc_robot_motion)   // スキーマは起動のときに motion_name() から作る
TOOL_ENTRY("robot_outfit", "…", OUTFIT_SCHEMA,   zc_robot_outfit)
```

- 門は `agent.c:668` の 1 か所に置く。ロボットのツールだけでなく、全部のツールが通る。記憶や定期実行のツールも、調停役が表示のために知る。
- 今の `precheck`（`stackchan.qnt:227`）のうち、動きの検査（Settings・文字入力中・見張り）が門の中身になる。定期実行のターンで `cron_set` を断る決まりは zclaw が持っている（`agent.c:662-666`）。仕様からは消す。
- zclaw は 1 回の返事でツールを 1 つしか読まない（`json_util.c:227-254`。後の `tool_use` が前を上書きする）。今の `zc_json.c`（元の `chat.cpp`）は複数を受ける（`read_calls`）。Web のツールと一緒だと並列を禁止できない（`zc_json.c` の `tool_choice` のコメント）。`agent.c:643-693` を「全部を順に」に直す。
- 段 3: 1 回の返事の呼び出しの数に上限はない（表に写さず、返事の本文から順に引く。`zc_json.c` の `chat_call`）。門を通るのは、実際に動かす道具だけ。ユーザーの道具（文を返すだけ）と、定期実行のターンで断る `cron_set` は、動かさないので門に聞かない。門が断った結果は「今は動けない。」で、`is_error` を付ける。

### 2.4 取り消し

`agent.c` は 1 つのタスクで止まって待つ。送り直しの待ちは `vTaskDelay`（598 行）、通信は `llm_request`（563 行。上限 120 秒、`config.h:69`）。

- パッチ: 取り消しの印（ターンの番号）を置く。見る所は、ループの頭（510 行）、`llm_request` から戻った直後、`vTaskDelay` の代わりの「通知つきの待ち」、ツールの前。
- 取り消したら、履歴をターンの前まで戻し（今ある `history_rollback_to`、`agent.c:97`）、`TURN_END(ok=false, "cancelled")` を出す。通信の途中では止められない（第 1 段階）。調停役は、取り消したターンの出来事を、その場で全部捨てる。見た目はすぐ止まる。通信を途中で切るのは、ストリーミング（第 2 段階）で入れる。
- 段 3: 覚える番号は、最後に言われた 1 つだけ。まだキューにあるターンを取り消すと、始めずに `TURN_END(cancelled)` だけを出す。返事（REPLY）を出したあとの取り消しは効かない（そのターンは `ok` で終わり、履歴に残る）。

### 2.5 会話は 2 つ（決定: Telegram と本体で分ける）

- zclaw の履歴は 1 つ（`agent.c:45-46` の `s_history`・`s_history_len`）。今の brain も 1 つ（`brain.cpp:20` の `s_chat`）。これを 2 つにする: **本体の会話**（声・キーボード・定期実行）と **Telegram の会話**。`process_message`（`agent.c:400`）の頭で、`source` から会話を選ぶ。履歴の関数（4 章）は、選んだ会話の置き場に書く。巻き戻しも取り消しも、その会話だけに効く。
- 定期実行は本体の会話に入れる。理由: 定期実行の表には、誰が頼んだかがない（`cron.h:20-29` の `cron_entry_t`）。定期実行のターンは本体で喋り、動く。あとで声で「今のは何」と聞けば続きになる。Telegram へは知らせを送るだけにする。
- 置き場は PSRAM に 256 KB を 2 つ（今より +256 KB）。返事の置き場（128 KB）は 1 つを共用する（ターンは同時に 1 つ）。上限と切り方は 5.1。

## 3. 調停役

### 3.1 入力と、持つ状態

- 入力: 2.2 の出来事。体と画面の今（`screen`・`mode`・`kbd`・`log`・`bubble`・`res.tts`・`voice.phase`）。指（タップ）と割り込み。時間（「1 秒たった」などは出来事として受ける。仕様に秒は書かない）。
- 状態: 手前のキュー（発信元の列）、今のターン、出口ごとの要求の集合（今の `req` を広げる）、「黙って消えない」ための数。くわしくは 3.3。

### 3.2 方針の表

| 出来事 | 状況 | 見せ方 |
|---|---|---|
| TURN_START と、短い待ち（約 1 秒まで） | どれでも | 顔を「考え中」に（今の `moodOf`）。ほかは何も足さない |
| 待ちが続く | ホーム・喋っていない | しぐさ → 短い 1 行 → 断片、の順に上げる |
| 同上 | 声のターンだけ | 小さな声のつぶやき（3.5）も出す。Telegram・定期実行のターンでは出さない（頼んだ人が前にいるとは限らない） |
| THINKING・SEARCHING・TOOL | ホーム / 喋っている・Settings・文字入力中・ログ表示中 | 思考の背景（3.4）と短い 1 行（URL・鍵・長い文・内部の英語は出さない）/ 画面を取らない。顔だけ |
| TOOL（門） | 動きのツールで、Settings・文字入力中・見張り | BUSY を返す |
| REPLY にコードがある | どれでも | 読み上げない。短い 1 行だけ言い、コードは吹き出しか Telegram へ（3.4） |
| REPLY | 取り消したターン | 出さない。読み上げない。Telegram にも送らない |
| REPLY | 声 / 本体 / Telegram・定期実行 | 読み上げ / 吹き出しと読み上げ / Telegram と読み上げ（今の `fFinish` と同じ） |
| TURN_END（失敗） | どれでも | 決まった文を 1 回だけ（今の `brain.cpp:93-109`）。読み上げない |
| タップ・割り込み | ターンの途中 | `zclaw_cancel`。表示をすぐ片づける |

### 3.3 Quint に書く範囲（決定: 体との境目の操作・時間切れ・誤り。zclaw のループは書かない）

状態（足すもの）:
- ターン: 番号・発信元・段（なし / 開いている / 取り消した）・待ちを何段上げたか。会話ごとの中身は持たない。
- 出口: `Channel`（今は `Head`・`Face`）に、画面の領域と声を足す。`ReqSrc` に、思考の表示・返事・スクリプトを足す。持ち主は今と同じ `ownerOf` で決める。画面の領域の優先度（案）: 操作の画面（設定・キーボード・ログ）> 字幕 > 返事の吹き出し > 思考の表示 > 待機。
- 画面: 吹き出し（今ある `bubble`）、思考の背景（出ているか）、短い 1 行。声の出口: 黙っている / 読み上げ / つぶやき。
- 数: 取り消した・時間切れ・zclaw が捨てた・門が断った（「黙って消えない」を数で確かめる）。

遷移（足すもの）:
- zclaw から: ターンの始まり、断片、ツールの問い合わせ（答えは許す / BUSY）、返事（コードがあるか）、ターンの終わり（成功 / 誤り / 捨てた / 取り消した）。
- 時間切れ（秒は書かず、「起こった」という出来事にする）: 待ちを 1 段上げる、Claude の返事が来ない、ツールやスクリプトが終わらない（今の `toolLeaseExpire` を広げる）、門の答えが遅い、つぶやきの間隔。
- 誤り: ターンの途中でネットが切れた（今の `wifiDown`）、読み上げを始められない（今の `ttsOk` が偽）、送っている途中の取り消し、zclaw が黙って捨てた、zclaw が終わりを言ってこない（調停役が自分で閉じ、遅れて届いた出来事は番号で捨てる）。
- 指: タップは、読み上げ中なら黙らせる、ターンの途中なら取り消す、吹き出しがあれば次のページ（この順）。

不変条件（候補）:
1. 喋っている間・Settings・文字入力中・ログ表示中は、画面の領域を思考の表示が持たない。
2. 取り消したターンと、調停役が閉じたターンの返事は、どの出口にも出ない。
3. ツールとスクリプトの動きは、必ず門を通る。動いたのは、門が許したときだけ（今の `execsFollowPolicy` の後継）。
4. 開いたターンは、返事・失敗の知らせ・取り消し・時間切れのどれか 1 つで必ず閉じる（今の `exactlyOneReply` の後継）。開いたまま残らない。
5. 思考の表示とつぶやきは、ターンが開いている間だけある。閉じれば必ず消える。つぶやきは声のターンだけで、読み上げが始まる前に必ず止まる。
6. 内蔵 RAM のアリーナの持ち主は 1 つ（今の `arenaOneOwner`。つぶやきも読み上げと同じに数える）。
7. 喋っている間は、新しいターンを zclaw に渡さない（今の `agentQuietWhileSpeaking` の後継）。
8. 首は、文字入力中と見張りの間は、遠隔操作のほかは動かない（今の `headStillWhileTyping`・`sentryHeadOnlyPhone`。スクリプトにも効く）。時間切れのあと、出口に要求が残らない。
9. コードのある返事は読み上げに積まない。
10. 数が合う: 通知（今の `noticeConserved`）、声の頼みごと（今の `voiceNothingLost`）、ターン（開いた数 = 閉じた理由ごとの数の合計 + 開いている数）。

### 3.4 見せ方への入力 — バイトの標本（短く。描く側は別の文書）

考えている間の背景に、字に見える小さな点の流れを出す。元は、zclaw が扱う本物のバイト（2.2 の `text`）。全部は読まない。手間は、標本の数に比例させる。文の長さには比例させない。
作るのは、jscan の隣に置く、C だけの独立した部品（例: `agent/components/jscan/jsample.c`）。face3d には置かない。調停役が呼び、結果を描く側へ渡す。

- **標本**: 範囲は `js_val {p, n}`（`jscan.h:20`）で写さずに受ける。等しい間隔で飛び、近い UTF-8 の字の頭に合わせ直す。先頭のバイトで字の種類を決める（ASCII / ひらがな / カタカナ / 漢字 / 記号）。飛ばした分は「バイト数 ÷ その種類の 1 字のバイト数」字とみなす。
- **区切りの印**: 改行（JSON の文字列の中では `\n` の 2 バイトで届く）、和文と ASCII の句読点、括弧、全角の空白。先頭をそろえない Bitap（Shift-And）で探す。表は 256 個のマスク、状態は全部の型で `uint64` 1 つ。見るのは、標本の先の限った窓（8〜16 バイトまで）だけ。先に jscan の 1 段目の分類（`jscan_cls.h`。実機は PIE）を 16 バイトの窓にかけてもよい（`bs` のマスクでエスケープが分かる）。印は覚えておき、流れの形にする。改行は流れを切る。文の終わりは長い間。読点と空白は 1 字分の間。流れる量は、実際に届いたバイト数に合わせる（`llm.c` の受信の数を外から読めるようにする。第 1 段階は返事 1 つごとの長さでもよい）。
- **コード**: 安く見分ける。記号の濃さ（分類の `op`・`sep` のマスクの立っているビットの数）、Bitap が当たる `;` `=` `()` `->` とバッククォート 3 つ、字下げ。見せ方は色分け（予約語・文字列・数・コメント・記号・名前。予約語は 2 つ目の Bitap の状態で探す）。コードは読み上げない。調停役は短い 1 行だけを言い、コードは吹き出しか Telegram へ回す。

### 3.5 考えている間のつぶやき（決定）

- 中身: 3.4 の標本から、区切りの印と印の間にある、かな・漢字の 2〜6 字のかたまりを拾う。元は、第 1 段階は検索の言葉・ツールの引数・途中の返事、第 2 段階は思考の文。あいだに短いつなぎ（「えーと」「うーん」）を混ぜる。
- 出し方: 本体の読み上げ（sanoTTS、`voice/tts.cpp`）で、小さな音で出す。声のターンだけ。本物の読み上げには重ねない。間隔に下限を置く。音量を変える口は `tts.cpp` にまだないので足す。
- アリーナ: 読み上げは内蔵 RAM のアリーナを丸ごと使う（`arena.cpp` の頭のコメント、`tts.cpp:331`）。声のターンで考えている間（`VThinking`）は、ほかの使い手（文字起こし・待ち受け・カメラ）は止まっている（`wantRes`、`stackchan.qnt:173-188`）ので、取り合いにはならない。ただし今は「考えている間は 3 つとも止める」と決めてある（`voice.qnt` の頭）。この決まりと `wantRes` の `tts` の行を変える。合成はコア 1 で、優先度は CoreS3 が 5、Mosaico が 8（`tts.cpp:338-344`）。エージェントは 4。合成の間は zclaw の処理が待たされる（通信の待ちそのものは CPU を使わない）。返事が来たら、つぶやきを止めてから読み上げを始める。遅れは実機で測る。

### 3.6 コードの見せ方（決定）

- コードは読み上げない。声は「コードは画面に出したよ」の一言だけ。長いコードの本命は Telegram（コードの囲みが等幅で出る）。
- 本体では吹き出しと別の「コードの札」を出す。字は今の TrueType のまま、英数字の送り幅を半角に固定して等幅もどきにする。色は 3.4 の字句の見分け（予約語・文字列・数・注釈）を使い、雨と同じ配色にする。折り返さず、はみ出しは横になぞるか、ゆっくり横に流す。長いときは最初の数行と「続きは Telegram」。
- 札が出ている間、顔は少し端に寄り、目線を札に向ける。札は画面の一部の要求として調停役が扱う（喋っている間と設定画面では出さない。タップで閉じる）。3.3 の画面の操作に入れる。
- Claude が作った Lua のツールの中身も、この札で見せる。
- システムプロンプトは「記号や Markdown を使わない」から「コードを頼まれたときだけ、コードの囲みで書く」に変え、返事からコードだけを確かに取り出せるようにする。
- 雨の中では、コードを横書きの行の塊（字下げ、予約語と識別子の長短の並び）として、上から下へ流す。塊の形は標本から作る適当なもので、文を読み通さない（描く側の文書で決める）。
- 標本は「コードが混じっていそう」という印（点数と、最初にそれらしかった位置）を残す。調停役は、印があるときだけ、コードの囲み（```）を正確に探す。地の文だけの返事は探さない。

## 4. JSON の置き換え（cJSON → jscan）

**決定: 本物の cJSON はファームに入れない。zclaw のソースにだけ見える、にせの `cJSON.h` を置く。** 呼ぶ所は書き直さない（パッチが小さくて済む）。`json_util.c`（268 回のうち 171 回）は丸ごと置き換えるので、にせものが要るのは残すファイルの分だけ。

| 残すファイル | 使っているもの（これだけを作る） |
|---|---|
| `agent.c` | `CreateObject`・`GetObjectItem`・`IsString`・`PrintUnformatted`・`Delete`・`->valuestring` |
| `cron.c` | `CreateObject`・`CreateArray`・`AddString/Number/BoolToObject`・`AddItemToArray`・`PrintUnformatted`・`Delete` |
| `tools_cron.c`・`tools_memory.c` | `GetObjectItem`・`IsString`・`IsNumber`・`->valueint`・`->valuestring` |
| `agent_commands.c` | `AddString/Number/BoolToObject` |

- 読むのは jscan。節は、`GetObjectItem` で引かれたときに初めて作る。`valuestring` はエスケープを直した文字列、`valueint` は本物と同じ丸め方と上下の止め方にする。`GetObjectItem` は本物と同じに大文字小文字を区別しない（`js_get` は区別する、`jscan.h:27`）。
- ツールの関数の形（`tools.h:8`）も、ツールの中身も、そのまま。PC のテスト: 本物の cJSON（`test/cjson`）と、でたらめな入力で答えを比べる（jscan のテストと同じやり方）。
- 段 2: `agent/components/zclaw/cJSON.h`・`zc_cjson.c` に作った。表の関数のほかに、読む入口の `cJSON_ParseWithLength`（段 3 で `agent.c` がツールの引数の範囲を渡す）と、`cJSON_free`（何もしない）がある。本物とにせものは同じ名前なので 1 つのプログラムに入らない。テスト（`test/host/cjson_test.c`）は同じものを 2 回ビルドし、書き出した結果を比べる。本物との違い（厳密な JSON だけ・深さ 32 まで・`\u0000` と片方だけのサロゲートは U+FFFD・本文を写さない・引くたびに新しい節）は `cJSON.h` の頭に書いた。

### 4.1 確保の決まり（決定: `malloc`・`free` を繰り返さない）

ヒープが細切れになると、大きな確保ができなくなる。そこで、**大きな置き場は起動のときに 1 回だけ取る。頼みごとのたびに `malloc`・`free` をしない。**

にせの cJSON の節は、PSRAM に起動のときに取った決まった大きさの置き場から、前から順に切り出す。生きている根の数を数え、最後の根が `Delete` されたら、置き場を空に戻す。段 2: 置き場は 32 KB（`ZC_CJSON_ARENA`。いちばん使う `cron_list` の最大は、PC で 23,352 バイトと測った）。足りないときは、本物の確保の失敗と同じに NULL を返す。zclaw に今ある、頼みごとのたびの確保と、そのなくし方:

| 所 | 今 | なくし方 |
|---|---|---|
| `agent.c:515,539,607` | 送る JSON を毎回 `malloc`（`json_util.c:197`）。返事は木にする（`json_util.c:556` の `cJSON_Parse`） | `zc_json` は履歴の置き場をそのまま送る。jscan は木を作らない。確保なし |
| `agent.c:646-652` | ツールの引数を文字列にして履歴へ写し、すぐ `free` | 返事の置き場にある引数の範囲（`js_val`）を、そのまま履歴へ写す |
| `cron.c:438-442` | 一覧を文字列にして `strncpy` し、すぐ `free` | 段 2: 文字列も、にせものの置き場の中に作る。`free(json)` を `cJSON_free(json)`（何もしない）に替えた（パッチ 1 行）。`buf` に入らない一覧を途中で切る上流の動きは、そのまま |
| `agent.c:224,264`・`cron.c` の一覧 | 節を作って消す | にせものの置き場（上） |
| `telegram.c:36`（298・414・682 行から） | 受信の置き場を、受信・送信のたびに確保 | タスクごとに 1 回だけ取って使い回す（今のパッチに足す） |
| `telegram.c:283` | 送る本文を毎回 `malloc` | 決まった大きさの置き場を 1 回だけ取る |
| `llm.c:706`・`telegram.c:239` | HTTP のクライアント | もう 1 回だけ（今のパッチ、5a26cac）。つなぎ直すときの TLS の確保は PSRAM（`MBEDTLS_EXTERNAL_MEM_ALLOC`）。ESP-IDF の中の細かい確保は、まだ調べていない |

`chat.cpp` の組み立ての移し方（`json_util.c` の置き換え）:
- `json_util.h` の口（`json_build_request`・`json_parse_response`）は残さない。履歴の持ち方が違うからである。zclaw は 1 件 1,024 バイトの文字列 24 件（`json_util.h:11-18`、`config.h:16-17`）で、毎回作り直す。`chat.cpp` は 1 つの置き場に、返ってきた content を文字のまま足す（`chat.h` の頭のコメント、jscan-spec 10.1）。Web の結果と thinking を送り返すには、後のやり方が要る。
- `chat.cpp`・`chat.h` を、ESP-IDF に依存しないまま `agent/components/zclaw/zc_json.c` に移す。zclaw の `json_util.c` はビルドに入れない（今 `http_gate.c` を `zclaw.c` で、`memory.c` を `zc_tools.c` で置き換えているのと同じやり方）。`agent.c` の履歴の関数は中身を差し替える。`history_add("user")` → `chat_begin`、ツールの結果 → `chat_result`、巻き戻し → `chat_rollback`。返事を足すのは `chat_accept` が済ませる。
- 移るもの: 頭（model・`max_tokens` 8192・effort・fallbacks・system・tools・Web の 2 つ、`chat.cpp` の `write_head`）、`pause_turn` と container、断られたとき、`max_tokens` で切れたとき。頭は会話を忘れるときだけ書き直す。`cache_control` は今は付けていない。ツールの定義は、zclaw の表（名前・説明・スキーマの文字列）から `jw_raw` で書く。
- 段 3: `Chat` に `tool_at`（道具の表を引く関数）を入れたときだけ、表の道具を頭に書く。入れなければ今のまま（`robot_motion`・`robot_outfit` を自分で書く。今の brain が使う）。brain が `agent.c` に替わったら（段 5）、今のままの側を消す。ツールの引数は写さない。返事の置き場の中の範囲を、にせの cJSON（`cJSON_ParseWithLength`）で読む。`zc_tools.c` の表には記憶と定期実行の道具がもう入っているので、段 5 で `zclaw_start` を呼ぶと Claude に見える（表から外すか、段 6 を一緒にする）。

## 5. zclaw の機能 — 入れるもの・切るもの

zclaw の Kconfig に、機能ごとのスイッチはない（`Kconfig.projbuild` は鍵・スタブ・GPIO の範囲・初期化のピンだけ）。入れる・切るは次で決める。

- どのファイルをビルドするか（`agent/components/zclaw/CMakeLists.txt` の `SRCS`。今も自分で並べている）。呼ばれるが要らないものは、`zclaw.c` に空の関数を置く。ツールの表は、`tools.c` を自前のファイルで置き換えて持つ。上流でツールが増えても、勝手には入らない。

| 機能 | 決め方 | やり方 |
|---|---|---|
| ループ・履歴（`agent.c`） | 入れる | SRCS + パッチ（2 章・4 章）。システムの指示（`config.h:78-87`・`agent_prompt.c`）は、今の日本語の指示（`zc_json.c` の `SYSTEM`）に差し替える。置き場 2,048 バイト（`agent.c:36`）は使わない |
| 記憶（`memory_set/get/list/delete`） | 入れる | SRCS に `tools_memory.c`・`memory_keys.c`・`tools_common.c`。鍵は `u_` で始まるものだけ（`memory_keys.h:6`）。`tools_memory.c:100` は名前空間 `zclaw` を直接開くので、設定の読み書きも `u_` の鍵は同じ所へ通す（段 2: 済み。`memory_get`・`memory_set` と、足した `memory_delete` は、PC で試せるように `zclaw.c` から `zc_tools.c` へ移した） |
| 定期実行（`cron_set/list/delete`・`get_time`・タイムゾーン） | 入れる | SRCS に `cron.c`・`cron_utils.c`・`tools_cron.c`。既定のタイムゾーンは `UTC0`（`config.h:177`）なので日本時間にする（段 2: パッチで `JST-9` にした。選んだものは NVS の `sc` の `timezone` に残る。`set_timezone` が受けるのは POSIX の書き方と米国の名前だけで、`Asia/Tokyo` は断る）。`cron_init` は自分で SNTP を始める（`cron.c:192`） |
| 人格（`set/get/reset_persona`） | 切る（決定） | `tools_persona.c` を入れない。`agent.c:674-684` の人格の扱いも消す |
| ユーザーのツール（`create_tool` ほか） | 入れる（決定） | `user_tools.c`。中身をどうするかは 5.2 |
| GPIO・`delay`・I2C・DHT、`get_version`・`get_health`・`get_diagnostics` | 切る | SRCS と表から外す（`tools_system.c` は `ota.h` を引く） |
| boot_guard・OTA・local_admin・Wi-Fi の設定・シリアルの口（`channel.c`） | 切る | `main.c` はビルドしない。口は 2.1 の `zclaw_submit`。`agent.c:302-342` が呼ぶ `local_admin_*` は空の関数に。`/gpio`・`/diag`（`agent.c:221-300`）は USB の口からしか通らない（`agent.c:317`）ので、そのまま残す |

「やむを得ない」改変は次の 6 つ。cJSON → jscan。TLS の使い回し（今のパッチ）。タスクのコアと優先度（今のパッチ）。`http_gate` を外す（今は `zclaw.c:52-58`）。Web のツールと `pause_turn`（4 章）。取り消し（2.4）。

**決定: 分家にしない。zclaw は上流のまま取ってきて、パッチを当てる。** 使わないファイルは、ビルドに入れない。

- 上流のファイルを、同じヘッダーの口を持つ自前のファイルで置き換える（今の `zclaw.c` と `tg_json.c` と同じ）。`json_util.c` → `zc_json.c`、`tools.c` → 自前の表、`cJSON.h` → にせもの。
- ファイルの中に手を入れるのは `agent.c` だけ（出来事・門・取り消し・発信元ごとの履歴・出力の宛先・1 回の返事の複数のツール）。ほかは今のパッチ（`llm.c`・`telegram.c`・`config.h`）と、`cron.c` の 1〜3 行。この口は StackChan に限らない形なので、上流（tnm/zclaw）に出すこともできる（受け入れられるかは分からない）。
- パッチの大きさ（見積もり）: 今の 646 行に、`agent.c` の分が約 350〜450 行、Telegram の置き場の分が少し。合わせて約 1,000〜1,150 行。
- 段 3 の実際: 668 → 1,384 行（`agent.c` の分は 706 行。足した行 178、消した行 280）。見積もりより多いのは、消した行（履歴の関数・出力のキュー・人格・失敗のたびの後始末・`TEST_BUILD` の口）もパッチの行になるから。手を入れた上流のファイルは、`agent.c` のほかに `messages.h`（発信元 2 つと `turn`。3 行）と `config.h`（エージェントの優先度。1 行）。`agent.h` は変えていない（`agent_start` の出力のキューの引数は使わない）。`agent.c` の `TEST_BUILD` の口は消した。PC のテスト（`test/host/agent_test.c`）は、実機と同じソースを `TEST_BUILD` なしでビルドする。

### 5.1 上限と切り方（決定: 決まった大きさで、古いものから消す）

- **履歴（会話ごと）**: 置き場は 256 KB。ターンの始めに、履歴が半分（128 KB）を超えていたら、古いターンを丸ごと、4 分の 1（64 KB）以下になるまで消し、残りを前へ詰める。ターンの数も 32 までにする。切るのはターンの境目だけ（途中で切ると、返ってきた thinking を送り返せない。`spec/README.md`）。今は「半分を超えたら全部忘れる」（`zc_json.c` の `chat_begin`）。ターンの境目の位置を覚える表（32 個）が要る。古いターンだけを消して API が受けるかは、実際の API で確かめる。
- **記憶**: 鍵は `u_` で始まり 15 字まで、値は 512 バイトまで（`config.h:121-122`、`tools_memory.c:42`）。今は数の上限がない。NVS は 16 KB しかなく、設定と共用（`partitions.csv:3`）。上限を **16 件・合計 4 KB** にする。超える `memory_set` は、古い順に消してから書き、消した鍵の名前を結果に書いて Claude に知らせる。NVS は順番を持たないので、書いた順を 1 つの鍵に覚える。定期実行は 16 件まで（今のまま。`config.h:154`）、ユーザーのツールは 8 個まで（`config.h:183`）。

### 5.2 ユーザーのツールの中身 — Lua（2026-12-10 に決定）

- **今**: 自然な言葉のマクロ。呼ばれると「Execute this action now: …」を結果として返し（`agent.c:655-661`。`action` は 256 バイト、`user_tools.h:12`）、Claude がそれを読んで、もう一度ツールを呼ぶ。毎回 Claude との往復がかかる。
- **案**: ツールの中身を Lua 5.4 のスクリプトにする。Claude が 1 回だけ本物の手順を書く（踊り = 動きの列と間、タイマー、決まったあいさつ）。次からは、呼べばすぐ動き、毎回同じに動き、Claude の往復が要らない。
- **囲い**: `io`・`os`・`package`・`debug` は入れない。使えるのはロボットの口だけ（動き、顔の印、言う、待つ、画面の字、記憶の読み書き）。どれも Claude のツールと同じ門（2.3）を通る。命令の数で止める（`lua_sethook`。3.3 の時間切れにつなぐ）。確保は自前の関数で、PSRAM に上限つき。スクリプトは 1 つ 4 KB まで・8 個まで。NVS には入らないので、`0xf10000` から後ろの空き（960 KB、`partitions.csv` の最後の行）に小さな区画を足す。動かすのは別のタスクで、同時に 1 つ。タップで止まる。
- **費用（見積もり。測っていない）**: フラッシュは +150〜250 KB。アプリの区画は 4 MB で、今の大きさは CoreS3 2,799,664 B（空き 1,394,640 B）、Mosaico 2,303,312 B（空き 1,890,992 B）なので入る。RAM は、開いた直後で 20〜40 KB、上限を 256 KB にして PSRAM に置く。
- **代わりの案**: 自然な言葉のマクロのまま。足すコードはない。ただし、毎回 Claude の往復がかかり、間の取り方は毎回変わる。

## 6. RAM とタスク

zclaw は PSRAM のない小さなボードが相手（README: 全部で 888 KiB 以下、XIAO ESP32-C3 を推奨）。だから置き場は小さく、内蔵 RAM の静的な変数にある。これは作り直す理由ではない。設定（`config.h` と置き場の属性）を変えればよい。

| 置き場 | 今の zclaw | 新しい置き方（CoreS3・Mosaico 共通） |
|---|---|---|
| 履歴 | 24 件 × 約 1,138 B ≒ 27 KB、内蔵（`agent.c:45`。大きさは構造体から手で計算） | PSRAM に 256 KB の置き場を 2 つ（2.5。今は 1 つ、`brain.cpp:17`。16 バイト揃え）。送る JSON も、毎回の `malloc`（`agent.c:515`）をやめ、この置き場をそのまま送る |
| 返事（生の JSON） | 16,384 B、内蔵（`agent.c:49`） | PSRAM に 128 KB（`brain.cpp:16`。Web の結果のため。377b86c） |
| 返事の文、ツールの結果 | 1,024 B のスタック（`agent.c:623`。日本語で約 340 字）、512 B の内蔵（`agent.c:50`） | PSRAM に 16 KB（`brain.cpp:17`）、512 B のまま PSRAM へ |
| 段 3: 置き方 | — | 履歴 2 つ・返事・返事の文・キューに入れる 1 通は、静的な変数ではなく、`zclaw_start` が PSRAM のヒープから 1 回だけ取る（呼ぶまで RAM を使わない）。`agent.c` の静的な置き場は、ツールの結果 512 B と「直前の文」1,536 B（`EXT_RAM_BSS_ATTR` で PSRAM） |
| 入力キュー | 8 × 1,552 B ≒ 12 KB（`config.h:38`） | PSRAM（`xQueueCreateWithCaps`。今も `zclaw.c:96`） |
| 出力キュー（シリアル 8 × 1,024 B、Telegram 4 × 4,104 B） | 内蔵 | なくす（`ZC_REPLY` に置き換え） |
| 定期実行の表と発火待ち | 16 件ずつ。合わせて約 8 KB（見積もり）、内蔵（`cron.c:25,35`） | `EXT_RAM_BSS_ATTR` で PSRAM（段 2: まだ上流のまま。`s_entries` 4,416 B + `s_pending_fires` 4,112 B が内蔵の .bss。呼び始める段でパッチにする） |
| エージェントのスタック | 8,192 B（`config.h:27`） | **内蔵**のまま。NVS に書くタスクのスタックは内蔵に置く（`brain.cpp:291` のコメント） |
| 定期実行のスタック | 4,096 B（`config.h:29`） | **内蔵**（NVS に書く。`cron.c:158`） |
| Telegram の受信 | 10,240 B、PSRAM（今のパッチ。`telegram.c:58,840`） | そのまま |

- 内蔵 RAM に増えるのは、定期実行のスタック 4 KB と、小さな静的変数だけ（見積もり）。エージェントのスタックは、今の brain のタスク（8,192 B）と入れ替わる。内蔵 RAM のアリーナ（`devices/arena.cpp`。読み上げ・文字起こし・カメラが順に使う）には、zclaw を入れない。TLS の置き場は PSRAM（両方の `sdkconfig.defaults.*` の `MBEDTLS_EXTERNAL_MEM_ALLOC`）。
- タスクの置き方は今と同じ。コア 1、優先度 4（声の下）。Telegram の送受信は通信の間だけ優先度を下げる（5a26cac。今のパッチ `telegram.c:253-256`）。エージェントも同じに置く（`config.h:31` の 5 を 4 に、コア 1 に固定）。両方のボードで PSRAM の静的変数が使える（`SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`）。Mosaico の内蔵 RAM の空きは、まだ測っていない。

## 7. 消えるもの・残るもの・足すもの

行数の差はすべて見積もり。今の行数は `wc -l` の値。

| 所 | 今 | 消える | 足す | あと（見積もり） |
|---|---|---|---|---|
| `spec/stackchan.qnt` | 1,039 | `Phase`・`LlmResp`・`Entry`・`Call`・`FailReason`・`round`・`attempt`・`pending`・`history`、`fLlm`・`fBackoffElapsed`・`fRunTool`・`failTurn`、`CronSet` の検査、不変条件 9 つ（`toolUsePaired`〜`successEndsWithText`）。約 −230 | 3.3 の状態・遷移・不変条件。約 +330 | 約 1,140。上限 1,050 を超えるので、`voice.qnt`・`kbd.qnt` と同じに `spec/arbiter.qnt`（約 350）へ分ける |
| `sc_core.c` / `sc_core.h` | 558 / 223 | `f_llm`・`f_run_tool`・`fail_turn`・履歴。約 −150 / −40 | 約 +200 / +40 | 約 610 / 225。上限 560 を超えるので、`kbd.c` と同じに分ける |
| `brain/brain.cpp` | 294 | 通信のタスク、`await_llm`・`run_tool`・送り直しの時間。ほぼ全部 | 調停役と zclaw をつなぐ（出来事を受ける・入力を渡す・失敗の文）。約 180 | 約 180 |
| `brain/chat.cpp`・`chat.h` | 258 + 49 | ここからは消える | — | 0（`components/zclaw/zc_json.c` へ。約 280） |
| `components/zclaw` | 209 | `zclaw_ask`・`zclaw_receive` | 始める・渡す・取り消す・出来事・ロボットのツール。約 +200、`zc_json` 約 +280 | 約 690。ほかに、にせの cJSON 約 250 と自前の表 約 80（`budget.json` の上限 210 を上げる）。段 2 の実際: にせもの 281、表 95（設定と記憶の読み書きを含む） |
| `patches/zclaw.patch` | 646 | — | `agent.c` の口、`cron.c` の 1〜3 行、Telegram の置き場。約 +350〜500 | 約 1,000〜1,150。段 3 の実際: 1,384（5 章） |
| Lua | — | — | Lua 5.4 の本体は外の部品（数えない）。つなぎ（口・囲い・保存）約 +300 | 約 300 |
| `spec/stackchan_test.qnt` | 947 | ループのシナリオ（`toolSuccessPathTest`・`retry*`・`maxRoundsTest`・`pausedTest`・`historyForgetsTest` など 12 本ほど）。約 −110 | 調停役のシナリオ（3.3 の不変条件・時間切れ・誤りのそれぞれに 1 本以上）。約 +260 | 約 1,100 |
| `test/host` | `chat_test.cpp` 270 | — | `chat_test.cpp` は相手を `zc_json` に替えて残す。新しく、にせの cJSON を本物と比べるテスト、出来事の順番（`agent.c` の `TEST_BUILD` の口、`agent.h:14-21`）・ツールの関数・標本。約 +250 | 約 520 |

残るもの: 資源の表（`wantRes`）、モード、首と表情の取り合い、通知の数、キーボード、見張り、声の会話の段階（`voice.qnt`）。QEMU のトレースは、仕様から作り直す。`budget.json` の `spec_variants` は、`Phase`・`FailReason` が消え、`Channel`・`ReqSrc` が増える。

## 8. 移行の順番

どの段も、CoreS3 と Mosaico の両方がビルドでき、今の会話が動くこと。仕様は、テスト → 仕様 → C の順（`spec/README.md`）。

| 段 | すること | 確かめ方 |
|---|---|---|
| 1 | `chat.cpp` を `components/zclaw/zc_json.c` へ移す。動きは変えない | `chat_test.cpp`（相手を替えるだけ）。両方のボードのビルド |
| 2 | にせの cJSON と自前の表を入れ、zclaw のツール（記憶・定期実行）と `cron.c` をビルドに入れる。まだ呼ばない | PC のテスト（にせものを本物の cJSON とでたらめな入力で比べる。ツールの関数ごとに、正しい引数・違う引数）。QEMU のビルド |
| 3 | `agent.c` にパッチ（出来事・取り消し・複数のツール・履歴を `zc_json` へ）。包みに `zclaw_start`・`zclaw_submit`・`zclaw_cancel`。まだ使わない | PC のテスト: にせの返事で 1 ターンを回し、出来事の順番と、取り消しで履歴が戻ることを見る |
| 4 | 仕様: 調停役のシナリオを書く（赤）→ `stackchan.qnt` のループを調停役に替える（緑）→ `quint run`・`quint verify` | `quint test`、`--invariant=safety` |
| 5 | C: `sc_core` を直す。`brain.cpp` を調停役のつなぎに替える。段 4 とここで切り替わる | `run.sh`（トレースの再生、`SIM=100`）、QEMU、ハーネス。実機は両方で、声・本体・Telegram の 1 ターンずつと取り消し。スクリプトが状態と経過時間を出す |
| 6 | 記憶と定期実行を表に入れる。定期実行は手前のキューを通す。時刻とタイムゾーン | 実機: 「覚えて」→ 再起動 →「何を覚えている」。1 分後の定期実行。喋っている間に発火させて、終わってから始まること |
| 7 | 断片（第 1 段階: 検索の言葉とツール）と、標本の部品（`jsample.c`） | PC のテスト（字の境目・種類・字数・区切りの印・コードの見分け。手間が標本の数で決まること）。実機で、喋っている間と設定画面で出ないこと |
| 8 | 上限（5.1）、つぶやき（3.5）、ユーザーのツール（Lua） | PC のテスト（古い順に消える・ターンの境目で切れる・スクリプトが命令の数と確保の上限で止まる）。実機で、つぶやきが読み上げに重ならないことと、返事の遅れ（測る） |
| あと | 第 2 段階: 拡張思考とストリーミング。通信の途中の取り消し | 別に決める |

## 9. 危険と、決めていないこと

危険:

1. **パッチは今の 1.6 倍ほどになる**（見積もり）。上流を上げるたびに `agent.c` の所が当たらなくなりうる。上流のコミットは `repos.json` で固定してある。にせの cJSON は、残すファイルが使う分しか作らないので、上流が別の関数を使い始めたらビルドが止まる（黙っては壊れない）。
2. **黙って捨てる道が zclaw にある。** 20 秒以内の同じ文（`agent.c:478-495`、`config.h:148`）と、`/stop` のあと（`agent.c:439-443`）は、何も返さずに戻る。声で同じことを 2 回言うと、返事を待ったまま止まる。捨てたときも `TURN_END` を出すパッチにする。
3. **取り消しは、通信の途中では効かない**（最大 120 秒）。その間、次の頼みは待つ。調停役が見た目を先に片づけるので、止まったようには見えるが、次の返事は遅れる。門でも主のタスクを待つ。 主のタスクが顔を描いている間（1 枚 約 42 ms、`robot.cpp:81` のコメント）は答えが遅れる。待つ上限と、過ぎたときは BUSY、を仕様に書く。
4. **定期実行と時計。** `cron_init` の SNTP と、仕様の `ntpSync`（まだ本体につないでいない）の、どちらが時計を持つかを決めていない。
5. **上流の文字の検査は、`char` に符号があると日本語を断る**（`tools_common.c:23-28` の `c < 0x20`）。実機（xtensa・riscv）は符号がないので通る。PC のテストは `-funsigned-char` でビルドする（段 2 で見つけた）。
6. **切り替えは 1 回**（段 4・5）。仕様と C を同時に替えるので、戻すときも一緒に戻す。zclaw の PC のテスト（`agent/zclaw/test/host`）が jscan 化のあとも使えるかは、まだ見ていない。段 3: 上流の `test_agent.c` は使えなくなった（`agent.c` の `TEST_BUILD` の口を消した）。代わりは `test/host/agent_test.c`。
7. **つぶやきは、考えている間に合成を動かす。** 今の決まり（考えている間は音の部品を止める）を変える。TLS の計算と重なったときの顔の止まり（5a26cac で直した所）を、実機で測り直す。
8. **Lua は、Claude が書いたコードを本体で動かす。** 囲い・命令の数・確保の上限・門の 4 つがそろうまで、表に入れない。
9. **段 3 で残したこと。** 鍵に使えない文字が入っているときの検査（今は `zclaw_ask` の中）は、`agent.c` の道にはない（鍵がないときは `no_key` で終わる）。20 秒以内の同じ文を捨てる決まりは、会話 2 つで共通（声と Telegram で同じ文が続くと、後のものを捨てる）。`/stop`・`/resume` は、今は仕様（`SC_MSG_STOP`）が持つが、`agent.c` も持っている（段 4 でどちらかにする）。`/help` と `/settings` の答えは上流の英語のまま。

決まったこと（2026-12-10）: 履歴は 2 つ（2.5）。Quint は境目の操作・時間切れ・誤り（3.3）。人格は入れない。記憶と履歴は上限つき（5.1）。ユーザーのツールは入れ、中身は Lua（5.2）。つぶやきを出す（3.5）。分家にしない（5 章）。cJSON はにせもので、確保を繰り返さない（4 章）。まだ決めていないこと: 記憶の上限の数（16 件・4 KB は案）。つぶやきの間隔と音量（実機で測ってから）。
