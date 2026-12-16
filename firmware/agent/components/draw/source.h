// スライドの元の中身（robot_slides の引数と同じ形の JSON）。本体に残しておき、次の引数と合わせる。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
//   引数の pages は、いつも完成形の並び。前と同じ name のページは、書いた項目だけが替わり、書かない項目は前のまま残る。並びにないページは消える
//   svg のないページは、これから書くページ（骨組み）として預かり、画面にも読み上げにも出さない
//   項目の名前は見ないで写すので、ページに新しい項目を足しても、ここは変えなくてよい
#pragma once
#include <stddef.h>
#include "jscan.h"
#include "slides.h"

constexpr size_t kSource = 64 * 1024;
// old（なければ「ない」）と input を合わせた全部を out に書き、長さを返す。だめなら -1 で、why に理由（Claude に返す文）
int32_t deck_merge(js_val old, js_val input, char *out, size_t cap, char *why, size_t n);
bool page_ready(js_val page);                             // 画面に出せるページか
int deck_waiting(js_val all, char *out, size_t cap);      // これから書くページの数。out に名前を並べる
// 押せるスライドの行き先を確かめ、plan に組む（spec/slides.qnt の valid）。svg のあるページだけを並び順で見る。answer には <a> の中の文字。
// text は svg を展開する場所（cap バイト）。だめなら false で、why に理由
bool deck_links(js_val all, Slides *plan, SlideAnswers *answer, char *text, size_t cap, char *why, size_t n);
// 話していないページの話す文だけを out に並べる（heard は、前に話したときの全部。なければ「ない」で、全部を並べる）。どのページの頭にも印「\f<mark>」を置くので、
// 読み上げが数えるページは合う。話す文も絵も前と同じページは、印だけになる。返すのは、話す最初のページ（なければ 0 で、out は ""）
int deck_fresh(js_val all, js_val heard, char mark, char *out, size_t cap);
