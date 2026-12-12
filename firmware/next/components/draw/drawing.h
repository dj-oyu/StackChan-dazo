// robot_draw の引数 → IR と動きの表。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "interpreter.h"
#include "jscan.h"
#include "palette.h"
#include "svg_ttf_provider.h"

enum MoveKind { MOVE_SPIN, MOVE_SWING, MOVE_SLIDE, MOVE_FLOW, MOVE_BLINK, MOVE_KINDS };   // 名前は zc_json.c の DRAW_SCHEMA と同じ
struct DrawMove {
    MoveKind kind;
    uint16_t node;
    float seconds, cx, cy, degrees, dx, dy;
    float base[6];   // 動かす前の行列（a b c d tx ty）。上書きの行列はこれに取って代わるので、掛けてから送る
};
constexpr int kMoves = 16;
constexpr size_t kSvgMax = 32 * 1024;

struct Drawing {
    svg_interpreter_ctx_t svg;   // out_buf, out_len が IR
    DrawMove move[kMoves];
    int moves;
};

// font は <text> の字形（なければ nullptr で、文字は出ない）。text（kSvgMax バイト）は SVG を展開する場所。だめなら false で、why に理由（Claude に返す文）。true のときは why に、出ないものの注意（なければ ""）
bool drawing_read(Drawing &d, js_val input, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n);
// SVG の文だけを、パレットの色にして変換する（text は書き換える。kSvgMax バイトの場所）。動きはなし
bool drawing_svg(Drawing &d, char *text, const Palette &p, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *why, size_t n);
// 動きの表を読んで足す。絵を k 倍して (x, y) に置いたなら、中心と動く先も合わせる
bool drawing_moves(Drawing &d, js_val moves, float k, float x, float y, char *why, size_t n);
bool plain_glyph(uint32_t c, float size, const svg_glyph_sink_t *sink, void *ctx, float *advance, void *font);   // 線を減らした字の形（svg_ttf_glyph_provider の代わり）
void swap_signs(char *s);   // 画面のフォントにない記号を、形の近い字に替える
// スライド（robot_slides の引数）。全部のページを先に変換しておき、話す文に合わせてめくる。最後のページには、もう一度話す印を重ねる
struct DrawPage {
    const uint8_t *ir;
    size_t ir_len;
    DrawMove move[kMoves];
    int moves;
};
constexpr int kSlides = 12, kPages = 24;   // スライドのページの上限 / 文書（document.h）のページの上限
constexpr size_t kIrMaxDeck = 640 * 1024, kSayMax = 16 * 1024;
struct Deck {
    DrawPage page[kPages];
    int pages;
    char say[kSayMax];   // 全部のページの話す文。ページの頭に印「\f<mark>」を付けてつなぐ（読み上げが、これで今のページを知る）
};
DrawPage drawing_page(const Drawing &d);
// ir は全部のページの IR を詰める所、work は変換に使う。だめなら false で、pages は 0
bool deck_read(Deck &k, char mark, js_val input, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n);
// page ページ目（1 から）から後ろの話す文。前のページの印だけを先に並べるので、読み上げが数えるページも合う。だめなら false
bool deck_say(const Deck &k, int page, char *out, size_t cap);
ir_matrix2d_t drawing_at(const DrawMove &m, float t);   // 始めてから t 秒の行列

// 画面の写真（JPEG を base64 にした文字）。相手は少しずつ送るので、続きを順に集める
struct DrawPicture {
    char *text;        // 置き場（cap バイト。最後の 1 バイトは NUL）
    size_t cap, len;   // len は、集まった字数
    size_t total;
    uint32_t crc;      // 全部の crc32
};
enum PictureStep { PICTURE_SKIP, PICTURE_MORE, PICTURE_DONE, PICTURE_NONE };   // 使えない行（len の所から、また頼む）/ 続きを頼む / そろった / 撮れないか、大きすぎる
PictureStep picture_take(DrawPicture &p, const char *line);   // line は「svgshot <何文字目から> <全部の長さ> <全部の crc32> <文字>」
