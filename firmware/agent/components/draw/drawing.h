// robot_draw の引数 → IR と、標準の SVG アニメーションの表。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "interpreter.h"
#include "jscan.h"
#include "palette.h"
#include "slides.h"
#include "svg_ttf_provider.h"

constexpr size_t kSvgMax = 64 * 1024;

struct Drawing {
    svg_interpreter_ctx_t svg;   // out_buf, out_len が IR
    svg_anim_timeline_t motion;  // 標準の SVG アニメーションを読んだ表
};

// font は <text> の字形（なければ nullptr で、文字は出ない）。text（kSvgMax バイト）は SVG を展開する場所。だめなら false で、why に理由（Claude に返す文）。true のときは why に、出ないものの注意（なければ ""）
bool drawing_read(Drawing &d, js_val input, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n);
// SVG の文だけを、パレットの色にして変換する（text は書き換える。kSvgMax バイトの場所）
bool drawing_svg(Drawing &d, char *text, const Palette &p, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *why, size_t n);
bool plain_glyph(uint32_t c, float size, const svg_glyph_sink_t *sink, void *ctx, float *advance, void *font);   // 線を減らした字の形（svg_ttf_glyph_provider の代わり）
void swap_signs(char *s);   // 画面のフォントにない記号を、形の近い字に替える
// スライド（robot_slides の引数）。全部のページを先に変換しておき、話す文に合わせてめくる。最後のページには、もう一度話す印を重ねる
struct DrawPage {
    const uint8_t *ir;
    size_t ir_len, size;              // size は、すぐ後ろの動きの表も入れた大きさ
    uint16_t nodes, tracks, paths;    // 動く部品、動き、動く道の数
    uint16_t link[kLinkMax];          // <a href="#..."> の node の id（文書の順。描く側が、触った所の id を返す）
    uint8_t links;
};
constexpr int kSlides = 12, kPages = 24;   // スライドのページの上限 / 文書（document.h）のページの上限
constexpr size_t kIrMaxDeck = 640 * 1024, kSayMax = 16 * 1024;
struct Deck {
    DrawPage page[kPages];
    int pages;
    char say[kSayMax];   // 全部のページの話す文。ページの頭に印「\f<mark><ページ>」を付けてつなぐ（ページは 'A' が 1。読み上げが、これで今のページを知る）
    Slides plan;          // 押せる所と行き先（スライドだけ）
    SlideAnswers answer;  // <a> の中の文字
};
bool drawing_page(const Drawing &d, size_t cap, DrawPage *p);      // 動きの表を IR の後ろに足す。cap（IR の頭から数える）に入らなければ false
void drawing_motion(const DrawPage &p, svg_anim_timeline_t &m);   // 足した表を戻す
// ir は全部のページの IR を詰める所、work は変換に使う。だめなら false で、pages は 0
bool deck_read(Deck &k, char mark, js_val input, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n);
// page ページ目（1 から）から、待たずに進むページ（slides_route）の話す文を、say（k.say か deck_fresh の文）から順に並べる。だめなら false
bool deck_route(const Deck &k, const char *say, int page, char *out, size_t cap);

// 画面に送る形。パケット（ir_framing.h）を COBS にして中の 0 をなくし、前後に 0 を置く。UART も USB も同じで、欠けたりログが混ざったりしても、次の 0 から読み直せる
constexpr uint8_t kPktCommand = 0x40;   // ir_packet_type_t の続き。中身は {"hit":…} などの文字。Guition の p4_drawing.c の PACKET_COMMAND と同じ
constexpr size_t kCommandMax = 64, kOtherMax = 1032, kPktMax = IR_MAX_BUFFER_BYTES + sizeof(ir_packet_header_t), kFrameMax = kPktMax + kPktMax / 254 + 3;
size_t frame_pack(const uint8_t *packet, size_t n, uint8_t *out, size_t cap);   // 長さを返す。入らなければ 0
size_t frame_other(uint8_t type, const void *data, size_t n, uint8_t *out, size_t cap);   // ir_packet_type_t にない種類（命令と、song.h の曲）。n は kOtherMax まで
size_t frame_command(const char *text, uint8_t *out, size_t cap);               // text は kCommandMax 字未満

// 画面の写真（JPEG を base64 にした文字）。相手は少しずつ送るので、続きを順に集める
struct DrawPicture {
    char *text;        // 置き場（cap バイト。最後の 1 バイトは NUL）
    size_t cap, len;   // len は、集まった字数
    size_t total;
    uint32_t crc;      // 全部の crc32
};
enum PictureStep { PICTURE_SKIP, PICTURE_MORE, PICTURE_DONE, PICTURE_NONE };   // 使えない行（len の所から、また頼む）/ 続きを頼む / そろった / 撮れないか、大きすぎる
PictureStep picture_take(DrawPicture &p, const char *line);   // line は「svgshot <何文字目から> <全部の長さ> <全部の crc32> <文字>」
