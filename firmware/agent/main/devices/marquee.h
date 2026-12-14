// 文字の液晶（LCD1602。HD44780 互換、文字 ROM は A00）に、電光掲示板のように流す文字列（PC のテスト: test/host/marquee_test.cpp）。
// 液晶の字の番号に直して輪にためておき、1 歩ごとに 1 字ずつ左へずらした 16 字を返す。最後の 16 字が見えたら止まって、次の文を待つ。
// 足す側と進める側が別のタスクなら、呼ぶ側で排他する
#pragma once
#include <stddef.h>
#include <stdint.h>

static constexpr int kMarqueeCols = 16;
static constexpr uint32_t kMarqueeBuf = 1024;   // ためておける字の数（2 の累乗）
struct Marquee {
    uint8_t buf[kMarqueeBuf];
    uint32_t pos = 0, end = 0;   // 見えている 16 字の先頭 / ためた字の終わり（どちらも足し続けて、輪の大きさで割って使う）
};

// 文（UTF-8）を後ろに足す。初めは空白 16 字のあとに（右から入ってくる）、2 つ目からは空白 2 字をはさむ。
// カタカナ・ひらがなは半角カナ（濁点・半濁点は別の 1 字）、全角の英数字は半角にする。漢字など出せない字は飛ばす。
// まだ見せていない字を消さないと入らなければ、何も足さずに false
bool marquee_push(Marquee &m, const char *utf8);
// 1 字進めて、見える 16 字を out に入れる。全部見えていて進めなければ false
bool marquee_step(Marquee &m, uint8_t out[kMarqueeCols]);
