# JSON と文字列処理の知見（StackChan 向け）

2026-12-03 に、先行プロジェクトの記録と実装を読んでまとめた。
目的は、AI の応答のパースが増える前に、踏んだ不具合と直し方を StackChan に持ち込むこと。
読んだ範囲と、そのときの HEAD は次のとおり。
下に出てくる `main/brain/chat.cpp` は、2026-12-11 に `agent/components/zclaw/zc_json.c` へ移した（行番号は調べたときのもの）。

| リポジトリ | HEAD | 中身 |
| --- | --- | --- |
| cardputer-adv-pocketjs | `15324efd`（main） | ESP32-S3、PSRAM なし。QuickJS、`pocket.net`、ブリッジ、UTF-8 の共通ヘッダー |
| esp32p4-mqjs | `a901d0e`（main） | ESP32-P4。VT 端末の核（`term_core`）、エディター、Tailscale（microlink） |
| pocketjs-research | `6a0a1b6` | PocketJS の設計文書。`docs/NET.md` |
| esp_ai | `e1c2904` | 別の作者（iamankushpandit）のプロジェクト。アリーナの設計だけ参考にした |
| pocketjs-validation | git なし | cardputer の作業ツリーの写し。独自の記録は見つからなかった |
| StackChan-dazo | `34bfad9`（feat/zclaw-next、作業ツリーの変更を含む） | 比べる相手 |

先に書いておく。
各リポジトリの main には、AI の応答（Messages API や SSE）をパースする実装はない。
main にある JSON は、QuickJS の `JS_ParseJSON` と、vendored の cJSON（microlink）だけである。
ただし cardputer の枝 `feat/hone-source-reduction-port` に、SSE の会話の応答を実機で読む試験（chat stream probe）があり、cJSON と自作の Bitap（Shift-And）の走査を比べている（2.14）。
これは 2026-12-03 の追加の調査で、`git log --all` で見つけた。
SSE の切り出しの節（2.11）は、この試験と、近い経験（SSH の端末の受信）からの類推を含む。
類推の箇所は「推測」と書く。

## 1. 要点

- UTF-8 の処理は 1 か所にまとめる。cardputer では 4 か所に写しがあり、1 つは 4 バイトの分岐を失っていた（`f17c8d54`）。
- 検証は 2 種類に分ける。表示は「決して失敗しない」decode、外から入る文字は「厳密に断る」validate（cardputer `main/text/utf8.h`）。
- 通信の途中で切れた多バイト文字は、状態を持つ decoder で次の塊につなぐ。テストは「全部の分け目で、一度に入れたときと同じ結果」を確かめる（esp32p4 `term_core`、`e9e4942`）。
- 長さで切るときは、続きのバイト（`10xxxxxx`）を戻って、文字の頭で切る。切った残りを捨てない（cardputer の `jsconsole.c` は、文字の頭を捨てている。推測）。
- 入りきらない応答は、黙って切らずに「入りきらない」と返す（cardputer `pocket_net.c:944-950`、zclaw `llm.c:751-754`）。
- 書き込みのエラーは「くっつく（sticky）」ようにする。失敗のあとの小さな書き込みが通ると、ずれた列ができる（cardputer `docs/vm/oom-parse-safety.md` §3.1）。
- `snprintf` の戻り値は「書けた長さ」ではなく「書きたかった長さ」。そのまま送る長さに使わない。
- 断片化は、空きの合計ではなく最大の連続空きで見る。cardputer では「断片化」と呼んでいたものの多くが、門の閾値の誤りだった（`pocket_net.c:63-80`）。
- 大きな塊を先に取ると、かえって悪くなることがある（mbedTLS 用の 20 KiB のアリーナ、`pocket_net.c:101-110`）。前後を測って決める。
- cJSON の確保先は `cJSON_InitHooks` で決まり、これはプロセス全体で 1 つ。StackChan では brain と microlink の両方が書き換える。
- SSE の 1 行から本文の差分だけを取り出すなら、cJSON で木を作らず、行のバッファーの中でその場で走査・アンエスケープすると、実機で約 10 倍速かった（cardputer の枝 `ed7fc5b9`・`ca012f82`。1 イベントあたり約 0.5 ms → 約 50 µs）。形が合わない行は cJSON に回す（2.14）。

## 2. 知見ごとの節

### 2.1 UTF-8 の処理は 1 か所に置く

**何が起きたか。**
cardputer の JS 用フォントの decoder は、jpfont の decoder の写しだった。
その写しは 4 バイトの分岐を失っていた。
BMP の外の文字（絵文字など）が、1 つの未知の字ではなく、壊れた 4 バイトとして読まれていた。

**どう直したか。**
両方が `main/text/utf8.h` を呼ぶようにした。
続きのバイトの判定（`utf8_is_cont`）も、4 か所の書き下しを 1 つにした。

**根拠。**
cardputer `f17c8d54`（コミットの本文 "jsfont decoded UTF-8 with the four-byte branch missing"）。
`main/text/utf8.h:6-8` のコメント。

**StackChan の今。**
UTF-8 の処理は少なくとも 5 か所にある。
`main/apps/text.cpp:8-21`（`next_char`）、`main/brain/chat.cpp:166-171`（`chat_chunk`）、`zclaw/main/telegram.c:554-560`（パッチで足した切り方）、`components/sc_core/kbd.c:65-68`（`sc_kb_utf8_len`）、`components/sc_console/sc_console.c:94-100`。
判定の厳しさがそれぞれ違う。

### 2.2 表示の decode と、入口の validate を分ける

**何が起きたか。**
表示のループは、壊れた入力で同期を失ってはいけない。
一方、文字を受け取る API は、壊れた入力を断る義務がある。
1 つの関数で両方をすると、どちらかが崩れる。

**どう直したか。**
cardputer は 2 つの関数に分けた。
`utf8_decode` は失敗しない。壊れたバイトは 1 バイト進めて U+FFFD にする。
`utf8_valid` は厳密である。冗長な形（overlong）、途中で切れた末尾、サロゲート（U+D800〜DFFF）、U+10FFFF より上を、すべて断る。
共通 API の決まりは「不正 UTF-8、孤立サロゲートは文字 API で INVALID_ARGUMENT、バイナリ API ならそのまま」。

**根拠。**
cardputer `main/text/utf8.h:15-58`、`docs/api/common-api.md:232`。
esp32p4 の端末も同じ境界を使う。WHATWG の範囲で 2 バイト目を絞り、overlong・サロゲート・範囲外を 2 バイト目で断る（`components/term_core/term_core.c:1702-1723`）。

**StackChan の今。**
`main/apps/text.cpp:8-21` は表示用として正しい。NUL は続きのバイトではないので、末尾を越えて読まない。
ただし C0/C1 で始まる overlong と、サロゲートを通す。表示には害がない。
入口の validate はどこにもない。
cJSON の出力（`cJSON_PrintUnformatted`）は UTF-8 を検証しない。
壊れた UTF-8 が会話に入ると、送る JSON がそのまま壊れる。API は 400 を返すはず（推測。試していない）。

### 2.3 通信の途中で切れた多バイト文字をつなぐ

**何が起きたか。**
SSH の受信は、パケットの境目で多バイト文字を切る。
JS 版の端末（`ssh_vt.js`）はサロゲートの結合しか持っておらず、日本語のファイル名や vim のステータス行で崩れた。

**どう直したか。**
C の端末の核に、状態を持つ decoder を入れた。
状態は 4 つの値だけ（`u8_cp`、`u8_need`、`u8_lo`、`u8_hi`）。
続きのバイトが来ない列は、「最大の不正な部分」ごとに U+FFFD を 1 つ出し、終わらせたバイトを捨てずに読み直す。
テストは、同じ入力を 2 つに分ける全部の位置で、一度に入れたときと同じ画面になるかを確かめる。
壊れた入力でも同じことを確かめる。
4 バイトの文字を 4 回に分けて入れる場合も確かめる。

**根拠。**
esp32p4 `docs/term-design.md:377`、`components/term_core/term_core.c:160-163`、`:1636-1723`、`components/term_core/host_test/test_utf8.c:1-11`、`:50-75`、`:187-210`。
コミット `e9e4942`（本文 "UTF-8 split resilience"、1089 checks、16 MB の fuzz）。

**StackChan に当てはめると。**
今の StackChan は応答を全部ためてから読む（2.10）。だからこの問題はまだ起きない。
SSE にすると、TCP と HTTP の chunk の境目は、行の途中にも、文字の途中にも来る（推測。HTTP の仕様からの類推）。
一方、SSE の 1 行の `data:` を JSON として読んだあとの文字列は、完全な文字だけを持つ。JSON の文字列は半端な UTF-8 を表せないからである（推測）。
つまり、切れた文字は「行を組み立てる層」でだけ扱えばよい。
行を組み立てる層はバイトのまま扱い、改行が来るまで文字として解釈しない。

### 2.4 長さで切るときは、文字の頭で切り、残りを捨てない

**何が起きたか（良い例）。**
cardputer のログのリングは、256 バイトを超えたら、続きのバイトを戻って文字の頭で切り、`truncated=true` を残す（`main/pocket/pocket_app.c:152-159`）。
コードエディターは、描画の塊の境目を文字の頭に寄せる。幅を測る側と描く側が、同じ位置から decode しないと食い違うからである（`main/ui/codeedit.c:455-465`）。

**何が起きたか（悪い例。推測）。**
cardputer の JS コンソールの折り返し（`main/ui/jsconsole.c:44-62`）は、行がいっぱいのときに続きのバイトが来ると、行の末尾の半端な文字を消して改行する。
コメントは「文字は丸ごと次の行に移る」と書く。
しかし消したバイトはどこにも残らず、次の行は続きのバイトから始まる。
文字が 1 つ消え、表示は U+FFFD になる。
コードを読んだだけで、実機では確かめていない。
教訓は「戻って切るときは、戻した分を次に持ち越す」である。

**StackChan の今。**
`chat_chunk`（`main/brain/chat.cpp:166-171`）は正しい。PC のテストもある（`test/host/chat_test.cpp:150-152`。絵文字を含む）。
Telegram の受信は、パッチで文字の頭で切る（`zclaw/main/telegram.c:552-561`）。
次の 2 か所は、バイトの数で切る。
- `main/apps/ui.cpp:179`（`strlcpy(s_reply, text, kReplyBytes)`）。上限が返事の上限と同じ 64 KiB なので、今は切れない。
- `main/voice/tts.cpp:250-251`（`voice_push` の `strlcpy(buf, text, 512)`）。今は USB シリアルの `say`（1 行 512 バイト）からしか来ないので、切れない。返事を読み上げに回すと、511 バイト目で文字が切れる。

### 2.5 半端な UTF-8 を、後ろの部品に渡さない

**何が起きたか。**
StackChan の読み上げの前処理（Open JTalk の `text2mecab`）は、多バイト文字の長さを先頭のバイトだけで決め、その数だけ写す。
終わりの NUL を確かめない。
文字列の最後が 3 バイト文字の先頭 1 バイトだけなら、NUL とその次の 1 バイトを写す。4 バイト文字なら 2 バイト越える（推測。コードを読んだだけ）。

**根拠。**
`agent/sanotts/csrc/openjtalk/text2mecab.c:128-140`。
キーボードの核の `sc_kb_utf8_len`（`components/sc_core/kbd.c:65-68`）も、続きのバイトを 2 と数える。正しい UTF-8 だけが来る前提で、半端な末尾では NUL を越えて進む（推測）。
今はどちらも、自分で作った正しい文字しか来ない。

**StackChan に当てはめると。**
AI の返事・Telegram・キーボードの文字は、入口で `utf8_valid` を通してから中に入れる。
中の部品は、正しい UTF-8 だけが来ると仮定してよい、という形にする。

### 2.6 表示の幅と、合成された文字

**何が起きたか。**
esp32p4 の端末は、1 字が何列を使うかを 1 つの表（`ui_cell_width.h`）にまとめた。
JS の側と描く側で表が違うと、1 列ずつ黙ってずれるからである。
macOS のファイル名は NFD で来る。濁点（U+3099、U+309A）を全角として数えると、1 字ごとに 2 列ずれる。だから幅 0 にした。
絵文字に VS16（U+FE0F）が付くと幅 2 になる。スクロールバックに戻すときは、合成の U+FE0F を足して元の 2 列を再現する。
VS16 で幅を変えた字を上書きする不具合を、レビューが見つけた。

**根拠。**
esp32p4 `components/ui_tab5/include/ui_cell_width.h:1-58`、`components/term_core/term_core.c:636-692`、`e9e4942`（本文 "VS16 overwrite"）。
cardputer は、日本語入力の決まりとして「全角文字を 1 byte/1 pixel として扱わない」と書く（`docs/apps/japanese-input.md:168`）。

**StackChan の今。**
吹き出しは、フォントのグリフの送り幅で折り返す（`main/apps/text.cpp:112-123`）。列の表は要らない。
フォントにない字（絵文字、VS16、ZWJ）は描かずに飛ばす（`text.cpp:84-86`、`:132-133`）。幅 0 になるので、ずれはしない。
`text_row_end` と `draw_text` は、同じ条件で折り返す（`text.cpp:119`、`:134`）。2 つが食い違わないことは、cardputer の `span_chop` と同じ理由で大事である。

### 2.7 JSON の文字列と \uXXXX

**何が起きたか。**
Telegram の Bot API は、ASCII 以外を `\uXXXX` で返す。
1 字（UTF-16 の 1 単位）が、最大 6 バイトになる。
zclaw のパッチは、受信のバッファーをこれに合わせて 32 KiB にした（4096 単位 × 6 バイト + 余白）。

**根拠。**
`agent/zclaw/main/telegram_http_diag.h:10-14`。
cJSON 1.7.19 は、`😀` のようなサロゲートの組を UTF-8 の 4 バイトに直す。片方だけのサロゲートは、パース全体を失敗させる（cJSON の `utf16_literal_to_utf8`。推測。今回は動かしていない）。

**Telegram の上限。**
Telegram の 4096 は UTF-16 の単位で数える。
UTF-8 のバイト数は、どの字でも UTF-16 の単位数以上である。
だから StackChan の「4095 バイトで分ける」（`main/brain/brain.cpp:17`、`:52-59`）は、上限を超えない。
ただし日本語は 1 通あたり約 1365 字で分かれる。単位で数えれば、通数は約 3 分の 1 になる（推測。計算だけ）。

### 2.8 JSON の組み立てと、snprintf のはみ出し

**何が起きたか（sticky でないエラー）。**
QuickJS の `DynBuf` は、確保に失敗したあとも、余りに収まる小さな書き込みを成功させていた。
命令長で読むバイト列にとって、これは「ずれた列」になる。失敗したオペランドが抜け、次の命令がその位置に座る。

**どう直したか。**
失敗したら `allocated_size = size` に畳み、以後の書き込みを全部遅い経路に回して -1 にした。
速い経路の費用はゼロ。
ホストのテスト `tools/vmtest/test_dbuf_sticky.c` で、修正の前後を確かめた。

**根拠。**
cardputer `docs/vm/oom-parse-safety.md:7-18`、`:50-75`。

**JSON の組み立てに当てはめると。**
自前の JSON の組み立てや、SSE の行バッファーを書くなら、エラーの旗を sticky にする。
1 回でも入りきらなかったら、その先の追記を全部断り、最後に旗を見る。
esp32p4 のエディターの仕様も同じ方針である。「本文を変える関数は失敗時に何も変えない。先に検査してから書く」（`docs/native-editor-spec.md:189`）。
端末のスクロールバックは「測る → 取る → 書く」の 2 回の走査で、はみ出しを構造的になくしている（`components/term_core/term_core.c:636-647`）。

**StackChan の今。**
JSON の組み立ては cJSON に任せているので、エスケープの誤りはない（`main/brain/chat.cpp:69-92`、`main/brain/brain.cpp:71-77`）。
`snprintf` で JSON を組む箇所は、数字と決まった名前だけを入れる（`main/main.cpp:295-302`）。最悪で 155 バイトで、バッファーは 160 バイトある。
危ないのは `main/net/tg.cpp:27-49` である。
`snprintf(head, 512, ...)` の戻り値 `hn` を、そのまま送る長さに使う。
添える文（caption）が約 250 バイトを超えると、`hn` が 512 を超え、`esp_http_client_write(h, head, hn)` がスタックの外を読む。
今の caption は決まった文（約 60 バイト、`main/main.cpp:214`）なので起きない。
AI の文を写真の説明に回すと起きる。
同じファイルで、`esp_http_client_init` の NULL も確かめていない（`tg.cpp:41`）。

### 2.9 メモリの置き場所と、断片化

**何が起きたか（閾値の誤りを断片化と呼んでいた）。**
cardputer で、TLS の要求が 9 回目で断られた。
最初は断片化と考えた。
段ごとに測ると、最大の連続空きは、タスクを作った時点で 31,744、握手の間も 31,744、本文を読む間に下がり、`esp_http_client_cleanup` のあとで 31,744 に戻った。9 回続けて同じだった。
1 回の要求は何も残していなかった。
減っていたのは空きの合計（1 回あたり約 2,100）で、テストのアプリ自身の Promise の鎖が育っていた。
門の閾値は、本当に失敗する確保より約 14 KB 手前で確かめていた。`esp_http_client` がその間に自分を組み立てるからである。

**どう直したか。**
閾値を実測から決め直した（空き 20 KiB、最大の塊 8 KiB）。12 回中 12 回成功した。
空きは、合計と最大の連続空きの両方で見る。

**大きな塊を先に取ると悪くなる例。**
mbedTLS 専用の 20 KiB のアリーナを作って測った。
一般のヒープから mbedTLS を追い出せたが、全体は悪くなった。
20 KiB の 1 塊を取ることが、追い出した 90 個の小さな塊より多くの連続性を奪ったからである。
アリーナなしで 8 回、あとから取ると 6 回、lease の時点で取ると 7 回だった。

**作業者を常駐させても変わらない例。**
要求ごとのタスクを常駐のタスクにしても、成功の回数は増えなかった。元に戻した。

**根拠。**
cardputer `main/pocket/pocket_net.c:47-110`、`:395-415`（`TLSCOST` の計測）。

**小さな確保の偏り。**
cardputer の QuickJS では、確保の 85% が 80 バイト以下の 5 種類だった。
malloc 1 回は約 1,270 サイクル、free は約 620 サイクル（実機、内蔵 RAM）。
大きさごとの再利用リストを置いて、アロケーターの時間を 1.57 → 0.92 ms（−41%）にした。

**根拠。**
cardputer `docs/vm/r3-small-block-cache.md:1-25`、`docs/vm/allocator-cost.md`。

**アリーナ（別の作者）。**
esp_ai は、起動の最初に PSRAM 7.0 MB と内蔵 264 KB のアリーナを 1 回だけ取り、段（聞く・考える・話す）ごとに使い回す。
ドライバーを先に動かすと内蔵 RAM が断片化して、264 KB の連続が取れなかった（実測）。
12 回の会話で、ターンの間の空きの漂流はゼロだった。

**根拠。**
esp_ai `docs/MEMORY_BUDGET.md:31-57`、`docs/STAGE_E_RESULTS.md:26`、`:55-56`。

**StackChan の今。**
- cJSON は brain が PSRAM に向けている（`main/brain/brain.cpp:22`、`:269-270`）。会話の木は PSRAM に乗る。
- 返事の 64 KiB（`s_body`）、受け取った文の箱、吹き出しの写しは、起動時に 1 回だけ取って使い回す（`brain.cpp:271-273`、`main/apps/ui.cpp:177`）。
- 送る JSON は、毎回 `cJSON_PrintUnformatted` で新しく作る（`main/brain/chat.cpp:89`）。
  hooks が malloc/free でないと、cJSON は realloc を使わない（`managed_components/espressif__cjson/cJSON/cJSON.c:233-237`）。
  伸ばすたびに「新しく取る → 写す → 捨てる」をし、最後に丁度の大きさへ写し直す。会話が長いほど、PSRAM で大きな確保と解放をくり返す。
- Telegram の受信は、約 30 秒ごとに 32 KiB を `calloc` し、`esp_http_client` を作り直す（`zclaw/main/telegram.c:359`、`:373-381`）。どちらも PSRAM か、すぐ返る確保である。
- `psram_alloc` は PSRAM が尽きると内蔵 RAM に落ちる（`brain.cpp:22` の `heap_caps_malloc_prefer`）。黙って落ちるので、cJSON の小さな節が内蔵 RAM に散る道が残っている。
- `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=512`（`sdkconfig.defaults.cores3:7`）。hooks を通らない素の `malloc` で 512 バイト以下を取ると内蔵 RAM に行く。
- zclaw の通信の記録（`NETDIAG`）は、最大の塊を `MALLOC_CAP_8BIT` で測る（`zclaw/main/llm.c:141-143`）。これは PSRAM を含む。内蔵 RAM の断片化は、この数では見えない。`/state` は `MALLOC_CAP_INTERNAL` で測っている（`main/main.cpp:300-301`）。

### 2.10 大きな応答: 全部ためるか、流しながら読むか

**先行の判断。**
PocketJS の `fetch` の V1 は、本文が全部そろってから解決する。
運ぶ側は少しずつ読み、`maxBytes` を超えたらその場で止める。
応答の上限は呼び出しごとに選べ、既定 128 KiB、最大 256 KiB。
通信のスレッドは QuickJS を呼ばない。完了は tick の境目で 1 回にまとめて渡す。
メディアのように本質的にストリーミングが要るものは、V1 の対象外と決めた。

**根拠。**
pocketjs-research `docs/NET.md:22-23`、`:60-65`、`:91-112`。

cardputer の `pocket.net` は、1 回の `read()` で最大 1,024 バイトを返す。読む塊はゲストのヒープの外に 1 つだけ持つ。
応答の合計が 64 KiB を超えたら、切った本文を渡さず `LIMIT_EXCEEDED` で断る。

**根拠。**
cardputer `main/pocket/pocket_net.c:35-37`、`:258`、`:893-895`、`:944-950`。

cardputer のブリッジは、受け取った枠を受信のスロットの中でそのまま `JS_ParseJSON` に渡す。
`JS_ParseJSON` は `buf[len] == '\0'` を求める。
CRC を確かめたあとの CRC の 1 バイト目を NUL に書き換えて、写さずに済ませた。
応答を写して保つときは、`len + 1` を取って NUL で終える。丁度 `len` だと 1 バイト読み越す。

**根拠。**
cardputer `main/pocket/pocket_bridge.c:233-243`、`:310-317`。

**StackChan の今。**
StackChan も全部ためてから読む。
`llm_request` は 64 KiB の PSRAM の箱にため（`zclaw/main/llm.c:389-405`）、入りきらなければ `ESP_ERR_NO_MEM` → `ZCLAW_TOO_LARGE` にし、切れた本文は使わない（`llm.c:751-754`、`components/zclaw/zclaw.c:90`）。
`text_buffer_append` は必ず NUL で終える（`zclaw/main/text_buffer.c:18-28`）。
`cJSON_Parse` に渡す前提は満たしている。

### 2.11 SSE の切り出し（推測を含む）

先行プロジェクトの SSE の実装は、2.14 の試験だけである（OpenAI 形式の模擬サーバーが相手で、Messages API ではない）。
次は、2.3・2.8・2.10・2.14 と、Messages API の仕様からの組み立てである。

- **行を組み立てる層。**
  `esp_http_client_read` で固定の塊（例: 1 KiB）を読み、行のバッファーに足す。改行まで解釈しない。
  行のバッファーは起動時に 1 回取り、使い回す。
  1 行の上限を決め、超えたら黙って切らずに、その応答を失敗にする（2.10 と同じ方針）。
  エラーの旗は sticky にする（2.8）。
- **テスト。**
  録った SSE の全文を、全部の位置で 2 つに分けて入れ、一度に入れたときと同じ結果になるかを確かめる（2.3 の形）。
  1 バイトずつ入れる場合も確かめる。
- **イベントの種類。**
  `message_start`、`content_block_start`、`content_block_delta`、`content_block_stop`、`message_delta`（`stop_reason` はここ）、`message_stop`、`ping`、`error`。
  delta は `text_delta`、`input_json_delta`（`partial_json`）、`thinking_delta`、`signature_delta` などがある。
- **ツールの引数。**
  `partial_json` は文字列としてつなぐだけにし、`content_block_stop` で 1 回だけパースする。
  `stop_reason` が `max_tokens` か `refusal` なら、そのターンのツールは動かさない。
- **送り返す content。**
  今の StackChan は、返ってきた `content` を丸ごと会話に足して送り返す（`main/brain/chat.cpp:144-145`）。thinking の署名も、`fallback` の塊も、知らない種類の塊も、そのまま残る。
  SSE にすると、この配列を delta から組み立て直す必要がある。
  `signature_delta` を落とす自作のパーサーは、thinking を送り返す決まりを壊す（Claude API の資料の既知の原因）。
  知らない種類の塊も、落とさず順番どおりに残す。
- **途中の refusal。**
  分類器は、出力の途中で断ることがある。そのときは、すでに流した部分を捨てる決まりである。
  吹き出しや読み上げに流しながら出すなら、文の切れ目まで手元にため、`message_delta` を見てから確定する形が安全である。
- **割れるのは行の層だけ。**
  `text_delta` の `text` は JSON の文字列なので、半端な UTF-8 を含まない（2.3）。
  ただし、絵文字と VS16 や ZWJ、かなと結合の濁点のような「見た目の 1 字」は、delta の境目で分かれうる。吹き出しの折り返しや読み上げの文の切れ目を決めるときに気にする。

### 2.12 cJSON の hooks はプロセスで 1 つ

**何が起きたか。**
esp32p4 の microlink（vendored、上流のコード）は、`microlink_init` で cJSON を PSRAM に向ける。
`cJSON_InitHooks` はプロセス全体の設定なので、ほかの cJSON の利用者も巻き込む。

**根拠。**
esp32p4 `components/microlink/src/microlink.c:160-165`。

**StackChan の今。**
brain が先に hooks を入れる（`main/main.cpp:344`、`main/brain/brain.cpp:269-270`）。
そのあと Tailscale が `microlink_init` を呼ぶ（`main/net/tailnet.cpp:30`）。microlink は hooks を自分のものに上書きする（`managed_components/camm2325__microlink/src/microlink.c:428-431`）。
今は両方とも「PSRAM、だめなら素の malloc」で、解放は `free` なので、結果は同じである（`microlink_internal.h:943-947`）。
片方をアリーナ用の確保に変えると、もう片方が取ったものを違う関数で解放することになる（推測）。
上書きは別のタスクから、ほかのタスクが cJSON を使っている間に起きる。ポインターの書き込みは 1 語ずつなので、今は害がない（推測）。

### 2.13 cJSON の入れ子の深さとスタック

**StackChan の今（推測）。**
cJSON のパース・出力・削除は再帰である。
入れ子の上限は `CONFIG_CJSON_NESTING_LIMIT=1000`（`build_cores3/config/sdkconfig.h:965`）。
返事のパースは主のタスク（スタック 12 KiB、`sdkconfig.defaults.cores3:10`）で、Telegram のパースは `tg_poll`（10 KiB、`zclaw/main/telegram.c:47`）で走る。
ツールの引数（`input`）はモデルが作る。スキーマに `strict` が付いていないので、深い入れ子が来る可能性はゼロではない（`main/brain/chat.cpp:47-67`）。
1 段あたりのスタックは測っていない。

### 2.14 SSE の差分を cJSON なしで取り出す（Bitap、Shift-And）

**どこにあるか。**
cardputer の枝 `feat/hone-source-reduction-port`（作業ツリーは `.cache/hone-recovery-work`）と `codex/ayatsuri-companion-sample` にある。main には入っていない。
`pocketjs-validation-tools` は同じ履歴の写しである。
- `ca012f82`（2026-11-19）「Compare Bitap separator matching against full chat JSON parsing」: 同じ試験で、cJSON と Bitap を切り替えて比べた。
- `ed7fc5b9`（2026-11-19）「Extract escaped chat deltas with a bounded Bitap scan」: 走査を `main/ayatsuri/ayatsuri_chat_bitap.h`（274 行）に分け、エスケープを含む文字列も扱うようにした。
- その前段: `e2a0ddfd`（HTTPS の応答の流れと、切断からの回復の試験）、`42fee2e0`（cJSON で差分を読み、メモリを追う）。
実機の記録は git の外の `.cache/ap4/chat-bitap/`（`hone-chat-bitap-ca012f82-run-a1..a3.log` が cJSON、`-b1..b3.log` が Bitap）と `.cache/ap4/chat-stream/` にある。
docs には数字が残っていない。下の数はログから読んだ。

**何を読んでいたか。**
相手は模擬サーバー（`.cache/ap4/chat-stream/mock.private.py`）で、OpenAI 形式の `data: {"n":番号,"id":...,"object":"chat.completion.chunk","choices":[{"index":0,"delta":{"content":"聞こえてるよ。"}}]}` を 0.1 秒ごとに 32 行送り、最後に `data: [DONE]` を送る。
本文は日本語の短いトークン（「うん、」「聞こえてるよ。」など）で、`ensure_ascii=False` なので生の UTF-8 で来る。
1 ターンは 4,016 バイト（1 行約 125 バイト）、本文は 396 バイトだった（run-b2 のログ）。
取り出すのは `n`（順番の確認）と `choices[0].delta.content` だけである。

**何をどう速くしたか。**
- 行の組み立て: HTTP の `ON_DATA` の塊を 1 バイトずつ固定の行バッファーに写し、`\n` で 1 行として渡す。行が長すぎたら、その応答を失敗にする（`ayatsuri_chat_stream_probe.c:94-105`、`ed7fc5b9` の版）。
- 走査: 行の JSON を 1 バイトずつ、再帰の小さな構文解析で読む。木は作らず、確保もしない（`ayatsuri_chat_bitap.h:169-244`）。
  欲しい道（`n`、`choices` → `[0]` → `delta` → `content`）だけを名前で見分け、ほかの値は形だけ確かめて飛ばす。
  深さは 12 で打ち切る（`:171`）。欲しい名前の重複は断る（`:199-202`）。
- Bitap（Shift-And）の役目は小さい。キーの閉じ `"` のあと、空白を飛ばした構造の文字だけを `"` `:` `"` の 3 文字の型に当てる（`:124-139`）。
  表は `mask['"'] = 5`、`mask[':'] = 2` の 128 バイト。ビット 1 で「`:` で区切られている」、ビット 2 で「値が文字列」を、文字列の中身を読まずに判定する。
  1 回に見るのは 1 バイトで、PIE も 32 ビットの SWAR も使っていない。
- 文字列の終わり: `"` か `\` か制御文字まで 1 バイトずつ進む（`ay_chat_quote`、`:96-111`）。
  エスケープは先に全体を検証し、`\u0000`（cJSON の比較で文字列が切れる）、片方だけのサロゲート、制御文字を断る（`:69-94`、`:102-107`）。
- アンエスケープ: 行のバッファーの中でその場で書き換える。最初の `\` を `memchr` で探し、そこから先だけ詰める（`:256-270`）。
  エスケープは必ず元より短くなる（`\uXXXX` の 6 バイト → UTF-8 で 3 バイト以下、サロゲートの組の 12 バイト → 4 バイト）ので、写し先を別に取らない。
- 形が合わない行は、捨てずに cJSON（`cJSON_ParseWithLengthOpts`）に回す。外れた数を `fallback` として数える（`ayatsuri_chat_stream_probe.c:47-58`、`:70-72`）。
  外れたときに行を壊さないよう、検証が全部通るまで 1 バイトも書かない（`ayatsuri_chat_bitap.h:7-8`、`:265`）。
- 正しさ: PC で 160 行の fixture を読み、本文のバイト数と FNV-1a が Python の JSON の decode と一致することを確かめた（`.cache/ap4/chat-bitap/bitap-parity.json`、`bitap-check.c`。cJSON に回る例 3 つを含む）。
  実機でも、両方の方式で各ターンの本文の FNV-1a（`delta_hash`）が一致した。

**測った数字（実機、ESP32-S3、PSRAM を使わない設定、`ca012f82`、各 3 回）。**

| 方式 | 32 行の合計（平常のターン） | 1 行の最大 | 内蔵 RAM の最低の空き |
| --- | --- | --- | --- |
| cJSON（a1〜a3） | 13.9〜21.8 ms（1 行あたり約 0.43〜0.68 ms） | 0.72〜3.66 ms | 19,848〜22,036 B |
| Bitap（b1〜b3） | 1.34〜1.77 ms（1 行あたり約 42〜55 µs）。b1 の最初のターンだけ 4.27 ms | 0.05〜0.99 ms。b1 の最初のターンだけ 2.32 ms | 20,416〜22,596 B |

時間は、パースと値の取り出しと `cJSON_Delete` の合計で、空きを読む時間は除く（`ayatsuri_chat_stream_probe.c:42-69`）。
平常で約 10 倍速い。
32 行の全部が速い道を通った（`fallback=0`）。
内蔵 RAM の最低の空きは、ほぼ同じだった。この試験では、cJSON の木は 1 行ずつ作ってすぐ消すので、ピークに効かなかったと読める（推測）。
速さの大部分は、Bitap の部分ではなく、確保をしないこと（cJSON はこの 1 行で節を 9 個取り、キーと値の文字列も別に取る）から来ていると考える（推測。内訳は測っていない）。
エスケープに対応した `ed7fc5b9` の版の実機の記録は、見つからなかった。

**StackChan に当てはめると。**
- 今の StackChan は、応答を全部ためてから 1 回だけ cJSON で読む（2.10）。1 ターンに 1 回なので、この速さは効かない（推測。StackChan の cJSON の時間は測っていない）。
  Telegram の受信も 30 秒に 1 回なので、同じである。
  `llm.c` と `chat.cpp` の `chat_accept` は、今のままでよい。
- 効くのは SSE にしたときである（2.11）。Messages API の差分は `{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"..."}}` の形なので、道を `type` → `delta` → `type == "text_delta"` → `text` に置き換える。
  `index` の確認は、OpenAI 形式の `n` の確認と同じ役目になる。
  `message_start`、`content_block_start`、`input_json_delta`、`thinking_delta`、`signature_delta`、`message_delta` などは、全部 cJSON の道に回す。
- ただし、速い道で取った本文も、会話に送り返す `content` の組み立て（2.11）に入れる。吹き出しと読み上げのためだけに別の道を作ると、送り返す中身とずれる。
- 行のバッファーは起動時に 1 回取り、その中でアンエスケープする。2.8 の「検証が通るまで書かない」と同じ形である。
- 行の組み立ては 1 バイトずつである。`\n` を `memchr` で探して `memcpy` でまとめて写すと速くなりうる（推測。esp32p4 の `159897c` は、端末の出力で 1 バイトずつのループを `memchr`/`memcpy` の塊にした）。
- PIE や SWAR で `"` と `\` を 4 バイト・16 バイトずつ探す実装は、先行プロジェクトに見つからなかった。1 行が約 125 バイトで、走査が 1 行約 50 µs なので、先に計測してから考える。

## 3. 今の StackChan に当てはめると、何を変えるとよいか

優先の高い順。
「今は起きない」と書いたものは、AI の文の行き先を増やしたときに起きる。

1. **`main/net/tg.cpp:27-49` の `snprintf` の戻り値を確かめる。**
   `hn >= sizeof head` なら送らない。`esp_http_client_init` の NULL も確かめる（`tg.cpp:41`）。
   今は起きない。AI の文を caption に回すと、スタックの外を読んで送る。直すのは数行。

2. **UTF-8 の共通ヘッダーを 1 つ作り、入口で検証する。**
   cardputer の `main/text/utf8.h` の形（`utf8_is_cont`・失敗しない decode・厳密な `utf8_valid`・文字の頭で切る関数）にする。
   入口は次の 3 つ。
   - Telegram の受信のあと（`zclaw/main/telegram.c:552-561`、または `main/brain/brain.cpp:111-116` の `push_text`）。
   - キーボードの文（`main/brain/brain.cpp:117` の `brain_typed`）。
   - AI の返事を吹き出し・読み上げ・Telegram に渡す前（`main/brain/brain.cpp:68-86` の `deliver`）。
   `chat_chunk`（`main/brain/chat.cpp:166-171`）、`next_char`（`main/apps/text.cpp:8-21`）、`sc_kb_utf8_len`（`components/sc_core/kbd.c:65-68`）は、このヘッダーを呼ぶ形に寄せる。
   PC のテストに、全部の分け目・半端な末尾・サロゲート・overlong・4 バイトの字を足す。

3. **読み上げに渡す前に、文字の頭と文の切れ目で切る。**
   `voice_push`（`main/voice/tts.cpp:248-253`）の `strlcpy(buf, text, 512)` は、バイトで切る。
   返事を読み上げに回すときは、`chat_chunk` 相当で文字の頭に寄せ、できれば「。！？」で分けてから積む。
   そうしないと、`text2mecab`（`agent/sanotts/csrc/openjtalk/text2mecab.c:128-140`）が NUL を越えて読む（推測）。
   今は USB シリアルの `say` からしか来ないので起きない。

4. **cJSON の入れ子の上限を下げる。**
   `CONFIG_CJSON_NESTING_LIMIT` を、例えば 32 にする（`sdkconfig.defaults.cores3` に 1 行）。
   Messages API と Telegram の応答の深さは 10 段に届かない（推測）。
   1000 段のパースは、主のタスクの 12 KiB や `tg_poll` の 10 KiB を超えうる（推測）。
   ツールの定義に `strict: true` を足すと、引数の形が保証される（`main/brain/chat.cpp:62-66`）。

5. **cJSON の hooks を 1 か所で決める。**
   `brain_init`（`main/brain/brain.cpp:269-270`）と microlink（`managed_components/camm2325__microlink/src/microlink.c:428-431`）の両方が書く。
   今は同じ結果なので、急がない。
   どちらかを変えるときは、`patches/` で microlink 側を止めるか、同じ関数を使わせる。
   あわせて、PSRAM が尽きたときに内蔵 RAM へ黙って落ちる道（`brain.cpp:22`）を、ログに残すか止める。

6. **送る JSON の箱を使い回す。**
   `chat_request` の `cJSON_PrintUnformatted`（`main/brain/chat.cpp:89`）を、起動時に取った PSRAM の箱への `cJSON_PrintPreallocated` にする。
   入りきらなければ、そのターンを失敗にする（黙って切らない）。
   ユーザーの決まり「くり返す確保は使い回す」に合わせる。
   PSRAM なので急がない。先に、1 ターンの PSRAM の最大の塊の変化を測ってから決める。
   Telegram の受信の 32 KiB（`zclaw/main/telegram.c:359`）も、同じ理由で使い回せる。

7. **通信の記録で、内蔵 RAM の最大の塊を測る。**
   `zclaw/main/llm.c:141-143` と `telegram_http_diag.c` の同じ箇所を、`MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT` にする。
   今の数は PSRAM を含むので、内蔵 RAM の断片化が見えない。
   cardputer の `TLSCOST` のように、`esp_http_client_open` の前後で内蔵の空きと最大の塊を残すと、門の閾値を実測で決められる（cardputer `main/pocket/pocket_net.c:395-415`）。

8. **SSE を入れるときの形（2.11）。**
   行の層だけをバイトで扱い、固定の行バッファーを使い回し、エラーを sticky にする。
   全部の分け目のテストを先に書く。
   `content` の配列は、thinking の署名・`fallback`・知らない種類の塊を落とさずに組み立てる。
   それができるまでは、今の「全部ためてから読む」のままでよい（返事の上限 64 KiB、`main/brain/brain.cpp:17`）。
   SSE にしたら、`text_delta` の行だけを cJSON なしで読む速い道（2.14、cardputer の枝 `ed7fc5b9` の `ayatsuri_chat_bitap.h`）を足し、形が合わない行は cJSON に回す。

9. **Telegram に送るときの分け方を、UTF-16 の単位で数える。**
   今の 4095 バイト（`main/brain/brain.cpp:17`、`:52-59`）は安全だが、日本語では通数が約 3 倍になる（推測）。
   急がない。

10. **`sc_console` の文字列の出力で、制御文字を逃がす。**
    `put_str`（`components/sc_console/sc_console.c:82-90`）は `"` と `\` だけを置き換える。改行などの制御文字が入ると、テストが読む JSON の行が壊れる。
    今の入力（キーボードの核）は制御文字を作らないので、急がない。

## 4. 測った数字（出どころつき）

| 数 | 値 | 出どころ |
| --- | --- | --- |
| TLS の握手が使う空き（PSRAM なしの S3） | 7,172 B。最大の塊からは 15,360 B を取る | cardputer `pocket_net.c:57-64`（2026-09-08、実機） |
| 門の確認から実際の失敗までの距離 | 約 14 KB（`esp_http_client` の組み立て分） | cardputer `pocket_net.c:51-55`、`:397-402` |
| 1 回の要求が残すもの | なし（9 回続けて最大の塊が 31,744 に戻る） | cardputer `pocket_net.c:72-80` |
| mbedTLS 専用 20 KiB アリーナの効果 | 悪化（8 回 → 6〜7 回） | cardputer `pocket_net.c:101-110` |
| malloc / free 1 回（内蔵 RAM） | 約 1,270 / 約 620 サイクル | cardputer `docs/vm/r3-small-block-cache.md:7-8` |
| `JS_ToCStringLen` の確保 | ASCII は 0 回。日本語は 1 回 | cardputer `docs/kasane/verification.md`（`e8b116e6`、ホスト） |
| 端末の UTF-8 のテスト | 14 組 1089 項目、16 MB の fuzz | esp32p4 `e9e4942` |
| ターンの間の空きの漂流（アリーナ方式） | 12 回の会話でゼロ | esp_ai `docs/MEMORY_BUDGET.md:87-88` |
| SSE の 1 行（約 125 B、日本語）を読む時間 | cJSON 約 0.43〜0.68 ms、Bitap の走査 約 42〜55 µs | cardputer の枝 `ca012f82`、`.cache/ap4/chat-bitap/*.log`（実機、各 3 回） |
| MapResponse（31.7 KB）を読む時間（CoreS3） | cJSON で木を作る 39〜44 ms、jscan の `js_parse` 3.6〜3.7 ms（約 11 倍） | `docs/jscan-spec.md` 10.9 段 3（実機、同じ起動・同じ JSON で 2 回） |
| 同じ JSON を読むための確保 | cJSON 3,772 回・PSRAM 約 108 KB（JSON の約 3.4 倍）、jscan 0 回 | 同上 |
| 内蔵 RAM への影響 | どちらも変わらない（cJSON の確保は PSRAM に向けていた） | 同上 |

### 4.1 この数の読み方

上の MapResponse の数は、「cJSON が遅い」という話ではない。cJSON は、置き場を問わずどんな JSON でも読めて、できた木を後から自由にたどり、書き換えもできる汎用の作りで、そのためにノードごとに確保する。

StackChan のメモリの約束は、それより狭い。受けた JSON は 16 にそろえた PSRAM の置き場にあり、読み終わるまでそこに残る。読む側は前から順に要るキーだけを取り、書き換えない。この約束に合わせて、木を作らずに置き場をその場で読む形（jscan）にすると、確保が 0 回になり、時間は約 11 分の 1 になった。代わりに、読み終わるまで受信の置き場（512 KB）を手放せない（`docs/jscan-spec.md` 10.9）。

ほかの板やほかの使い方（JSON を組み替えて返す、置き場をすぐに手放したい、など）では、同じ差にはならない。メモリの約束が変わったら、測り直してから選ぶ。
