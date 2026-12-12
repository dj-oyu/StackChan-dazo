// 飾りの付いた文書（robot_doc の引数）→ ページごとの絵。Claude は中身と、差し込む絵だけを書き、折り返し・ページ分け・色は、ここで決める。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
#pragma once
#include "drawing.h"
#include "pages.h"

constexpr int kPictures = 6, kGlyphs = 2048, kLines = 2048;
struct DocGlyph { uint32_t code; float advance; int bytes; };   // 字の幅（大きさ 1 のとき）と、IR の大きさ。測るのが遅いので覚えておく
struct DocLine { const char *p, *end, *cut; float size, w; };    // 折り返しの結果（p から end までを幅 w に入れると、cut で切れる）。詰め具合を変えて何度も測るので覚えておく
struct DocPicture { const char *tag, *body, *end; float x, y, w, h, small; int bytes; js_val moves; bool used; };   // <svg の中の属性 / 中身 / viewBox / いちばん小さな字
struct DocWork {   // 作業場所。大きいので、呼ぶ側が PSRAM に取る
    char text[24 * 1024], pictures[64 * 1024];
    Piece piece[kPieces];
    PlanWork plan;
    PageFit page[kPages];
    DocGlyph glyph[kGlyphs];
    DocLine line[kLines];
    DocPicture picture[kPictures];
    int most;   // 1 ページに置ける絵の数
};
// input の text は、行の頭の印で形が決まる文（zc_json.c の robot_doc の説明）、pictures は「% 番号」の行に差し込む絵。w と h は画面の大きさ。svg（kSvgMax バイト）は、ページを組む場所。ほかは deck_read と同じ。話す文は空になる
bool doc_read(Deck &k, DocWork &doc, js_val input, int w, int h, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *svg, char *why, size_t n);
