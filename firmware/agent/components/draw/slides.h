// 押せるスライドの進み方（spec/slides.qnt をそのまま C++ にしたもの）。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
//   ページは並び順の番号（0 から）。<a href="#name"> は並び順に、行き先の番号か kReply を持つ。どの部品が押されたかは
//   描く側（P4）が node の id で返し、draw.cpp がそれを何番目の <a> かに直してから、ここに渡す
#pragma once
#include <stdint.h>

constexpr int kSlideMax = 12, kLinkMax = 8;   // ページの上限（drawing.h の kSlides）/ 1 ページの <a> の上限
constexpr int8_t kReply = -1;                 // <a href="#reply">: 中の文字を、返事として Claude に渡す
constexpr unsigned kAnswer = 160;             // <a> の中の文字の置き場
typedef char SlideAnswers[kSlideMax][kLinkMax][kAnswer];
struct SlidePage {
    int8_t to[kLinkMax];   // <a> ごとの行き先（ページの番号か kReply）
    uint8_t links;         // <a> の数。0 なら、読み終えても待たない
    int8_t next;           // 読み終えたら進むページ。-1 は並び順で次へ
};
enum SlidePhase { SLIDE_READING, SLIDE_WAITING, SLIDE_ENDED, SLIDE_REPLIED };
struct Slides {
    SlidePage page[kSlideMax];
    int pages, at, replies;
    SlidePhase phase;
};

bool slides_valid(const Slides &d);     // 読み込める組み方か（slides.qnt の valid）
int slides_auto(const Slides &d, int i);   // 読み終えたときに、待たずに進む先。pages は「終わり」
bool slides_load(Slides &d);            // 初めのページから読む。組み方がだめなら false
// 下の 4 つは、仕様の同じ名前の動き。できないときは false で、何も変えない
bool slides_said(Slides &d);            // sayDone: 今のページを読み終えた
bool slides_pick(Slides &d, int link);  // pick: 今のページの link 番目（0 から）の <a> が押された。返事の <a> なら reply
bool slides_flick(Slides &d, int dir);  // flick: 並び順の 1 つ前（-1）か 1 つ後（+1）
// 読み上げる道: from から待たずに進むページを順に route に書き、数を返す（待つページか、最後のページで終わる）
int slides_route(const Slides &d, int from, int *route);
