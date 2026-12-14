# mu を独立させる前に、4 製品から何を持ち寄るか

2026-12-12。最初の利用者を「既存の描画先に日本語や図形を載せたい人」と「液晶への転送も任せたい人」に分ける。この両者が同じ描画関数を使えることを、独立版の最初の到達点にする。

## いま誰が何を使うか

| 製品・調査版 | 画面の所有者 | mu が担当する仕事 | 利用側の直接呼び出し（種類／箇所） |
|---|---|---|---:|
| [RSS サイネージ 1237b62](https://github.com/dj-oyu/esp32s31-rss-signage/blob/1237b62e6a4891df2a96618c0cceb17419d65b52/main/signage.c) | S31、1024×600 RGB。mu と Platinum | ウィンドウ、ラベル、スクロール、タイマー、タッチ、表示同期 | 62／265 |
| [Guition P4 58d23fb](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/components/mu_render/UPSTREAM.md) | P4、800×480。アプリが JPEG バッファと DMA を管理 | 動画 HUD、Agent、RSS、キーボード、設定、SVG 画面上の UI など計 11 ファイルで描画部を利用 | 23／437 |
| [Cardputer ADV 105e190](https://github.com/dj-oyu/clawputer-adv/blob/105e19019369ea3501f5227044c87cb009996ec2/components/cp_ui/cp_ui.c) | S3、PSRAM なし。内蔵 240×135 の画面に 15 行ずつ | SPI パネルへの転送、単一画面の自前描画、IME、ノート、TrueType。フォント未登録時は自前 5×7 | 17／64 |
| [StackChan 69de9ac の作業ツリー](../agent/main/main.cpp) | CoreS3 は 320×240、Mosaico は 480×480。mu が帯を用意 | 3D と 2D が帯を共有。アプリが更新行を指定し、独自の座標変換と字送りを利用 | 18／26 |

4 製品で直接使う関数名は重複を除くと 78 種。全製品に共通する名前は `mu_font_add` だけ。ただし StackChan の `mu_draw_text_n` と他製品の `mu_draw_text` は同じ描画処理を使う。関数名の積集合だけでは共有価値を過小評価する。

集計は各製品のファームウェアのルートで Git 管理下の C/C++、ヘッダー、.S を対象にコメントを除き、`\b(mu_\w+)\s*\(` を数えた。components/mu*、test*、third_party、managed_components、mock、experiments は除外。QEMU 用デバイスや診断コード、条件付きコンパイルの別経路も含む。静的な利用の広さの目安であり、実行回数や CPU 負荷は示さない。参照用の同一 checkout と別 worktree は重複計上していない。独立した SVG レンダラーは設計の参照先で、利用製品には含めていない。

## すでに共有できているところ

- 4 系統の `mu_draw.c` は改行をそろえると同一。StackChan と Cardputer は mu の C、ヘッダー、アセンブリと mu_ttf の実装も一致する。RSS とこの 2 製品の `mu_core.c` と `mu_dma.c` も一致した。最初に統合するコードはかなり絞れる。
- [P4 の切り出し記録](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/components/mu_render/UPSTREAM.md) に JPEG と DMA を既存の処理が所有すると明記されている。製品コードで最も直接呼び出しが多い利用者が、オブジェクトツリーも表示タスクも必要としていない。
- [P4 のかな入力](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/components/p4_kana_keyboard/kbd.c) は StackChan の入力処理に由来する。両者の `jp_sans.ttf` は 1,141,240 B、SHA-256 先頭 `e56fd2b9` で一致。すでに同じ入力と字形で表示試験を作れる。

## 製品をまたいで改善できる箇所

### 1. P4 の描画単体版を正式な入口にする

[現行の mu.h](../agent/components/mu/include/mu.h) は esp_lcd とタッチ型を含む。P4 は同名ヘッダーを持つ別実装を保守している。描画先を渡すだけの入口には、座標、RGB565、クリップ、図形、文字だけを公開する。既存の mu.h はそれを取り込む。パネル、入力、FreeRTOS タスク、ツリーは必要な製品だけでリンクする。Platinum は引き続き独立した利用例とする。

[P4 の HUD](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/socket-offload/app/p4_video_hud.c) は確保幅と表示幅を分け、[SVG 画面](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/socket-offload/app/p4_drawing.c) は SVG の変化矩形に合わせてボタンを重ねる。StackChan は帯内の先頭を画面座標に変換する。いずれも「メモリの幅、画面上の原点、書いてよい範囲」の扱いが要点。まず既存の `buf_area` と `clip` で表せる組み合わせをテストし、表せない実例が出た時に stride を追加する。

**合格条件**　P4 の HUD がパネルもタッチも初期化せず動き、同じ図形と文字を全面、8・10・15 行の帯、余白付きタイルに描いて可視領域が一致する。範囲外の番兵画素は変化しない。P4 の JPEG、DMA の所有権は変えない。

### 2. P4 の小さいキャッシュを Cardputer へ、RSS の組版を P4 へ

[P4 版](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/components/mu_render/src/mu_text.c) は字形キャッシュの目安が 64 KiB、64 バケット。[StackChan 版](../agent/components/mu_render/src/mu_text.c) と Cardputer 版は 3 MiB、2,048 バケット。3 MiB は事前確保量ではなく、超過後のミスで全消去するしきい値。32 bit ポインタの表だけなら 8,192 B と 256 B で、差は 7,936 B。PSRAM なしの Cardputer で小さい表を試す理由がある。

表の大きさ、字形の予算、外部 RAM 優先の有無を設定可能にする。表のビット数とハッシュのシフト量は同じ定義から作る。ラベルは組版済みの字形を参照するため、キャッシュ更新時には世代と再配置を一緒に扱う。小さい予算での長文、割り当て失敗、フォントなしの表示も試験に含める。

**合格条件**　日本語候補を切り替えながら空き内部 RAM の最小値、字形ミス、全消去回数、描画時間の p95 を比較する。RSS の長文と Cardputer の短い候補で個別に予算を決める。7,936 B はポインタ表の理論差で、製品全体の実測削減量ではない。

### 3. かな入力の「候補を見せる部分」を共同で作る

[StackChan の入力欄](../agent/main/apps/ui.cpp)、[Cardputer の候補帯](https://github.com/dj-oyu/clawputer-adv/blob/105e19019369ea3501f5227044c87cb009996ec2/components/cp_ui/cp_ui.c)、[P4 の候補一覧](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/components/p4_kana_keyboard/p4_kana_keyboard.c) に、未確定文字列、選択位置、候補、表示可能幅がある。物理キーとフリックは入力側に残す。共有する関数は文字列と候補配列を受け、可視範囲、候補ごとの矩形、カーソル位置を返す。縦一覧と横一列を許し、押せる領域も描画と同じ矩形から決める。

ここで P4 の `mu_text_fit`（所定幅に入るバイト数）、StackChan の `mu_draw_text_n`（区間描画）と `mu_text_line`（行末と次の行頭）、RSS の禁則とラベルの行索引をつなぐ。幅での切り詰めと改行規則は別の操作として残す。[P4 RSS の wrap](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/socket-offload/app/p4_rss.c) や [Agent の折り返し](https://github.com/dj-oyu/guition-jc4880p443c/blob/58d23fbc3bb873877f70cb8c56c79206bf12e913/firmware/socket-offload/app/p4_agent_markup.c) も同じ文字計測を使える。Markdown、辞書、会話状態はライブラリに持ち込まない。

**合格条件**　同じ候補列を 3 製品の幅で描き、選択中の候補が隠れず、幅 0、半角と全角の混在、末尾の句読点、長い英単語、途中までの UTF-8 入力で切り位置が壊れない。フォントと幅が等しい場合に行末と描画幅が一致する。

### 4. 変更範囲を渡す仕組みを Cardputer の IME から試す

StackChan は [draw_tick](../agent/main/main.cpp) で顔の変更行を渡す。Cardputer は `cp_ui_sync_ime` で画面全体を無効化する。P4 は SVG やチャットを部分更新する。RSS には重なったウィンドウを処理する仕組みがある。製品側で変わった範囲を特定し、mu 側で矩形を結合・整列する分担が向いている。

最初の実験は Cardputer の候補選択だけを動かす。候補帯に加え、上端のモード表示、候補帯の出入りで高さが変わるノート部分、消える前の領域も含める。StackChan の顔描画は全幅を assert しており、横の狭い矩形をそのまま渡せない。全幅行での無効化を維持し、全画面を保持する P4 とは別に扱う。StackChan の字幕は現状 `flow` で全画面を無効化するため、次に顔の変更行と字幕の旧・新範囲だけに絞れるか試す。

**合格条件**　入力列を再生し、全描画版と部分描画版の画像を各フレームで比較する。送信画素数に加え、矩形数とパネルへの書き込み回数も測る。矩形を細かくして転送設定の負担が増す場合は結合する。

## 最初の移行順

1. [mu_suite](../test/mu_suite/README.md) の GRAM 画像比較を出発点に、P4 の余白付きタイル、Cardputer の 15 行帯、RSS の重なりと日本語記事を追加する。RGB の表示同期や DMA の取り合いは実機で別に測る。
2. 同一の `mu_draw.c` を 1 か所にし、描画用ヘッダーを分ける。P4 では単体描画、StackChan では既存の mu.h 経由で使う。両者が同時に成立するまで互換 API を残す。
3. フォント予算と文字計測を統合し、最初の利用例として候補表示を作る。Cardputer の部分更新を比較し、RSS の長文で退行がないことを確かめる。
4. [mu_disp.c](../agent/components/mu/src/mu_disp.c) の GRAM 経路で、バイト交換、空き帯待ち、送信要求を分けて測る。現状の `total_us - render_us` はこれらを含み、最後の DMA 完了までを直接測る値でもない。色順の最適化は内訳を見て判断する。

独立版の最初の成果は、同じ日本語候補のサンプルが、P4 の所有するバッファ、PSRAM のない小型端末、StackChan の帯描画で動き、RSS の組版が保たれること。4 製品の画面遷移、テーマ、タスク構成を統一する必要はない。
