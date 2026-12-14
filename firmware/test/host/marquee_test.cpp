// 文字の液晶に流す文字列（agent/main/devices/marquee.cpp）のテスト
#include <stdio.h>
#include <string.h>
#include <string>
#include "devices/marquee.h"

static int s_failed;
#define CHECK(c) \
    do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); s_failed++; } } while (0)

// 1 歩進めて、見える 16 字をそのままの番号で返す（進めなければ "-"）
static std::string step(Marquee &m) {
    uint8_t out[kMarqueeCols];
    return marquee_step(m, out) ? std::string((const char *)out, kMarqueeCols) : "-";
}
// n 歩進めて、最後に見えた 16 字
static std::string run(Marquee &m, int n) {
    std::string s;
    for (int i = 0; i < n; i++) s = step(m);
    return s;
}

int main() {
    static Marquee m;
    CHECK(step(m) == "-");   // 何もなければ進まない

    // 右から入って、最後の 16 字が見えたら止まる
    CHECK(marquee_push(m, "HELLO"));
    CHECK(step(m) == std::string(15, ' ') + "H");
    CHECK(run(m, 4) == std::string(11, ' ') + "HELLO");
    CHECK(step(m) == "-");

    // 止まっているところへ足すと、空白 2 字をはさんで続きが流れてくる
    CHECK(marquee_push(m, "AB"));
    CHECK(step(m) == std::string(10, ' ') + "HELLO ");
    CHECK(run(m, 3) == std::string(7, ' ') + "HELLO  AB");
    CHECK(step(m) == "-");

    // カタカナ・ひらがなは半角カナ（A00 の文字 ROM）。濁点・半濁点は別の 1 字
    static Marquee k;
    CHECK(marquee_push(k, "コンニチハ、ガパぽ"));
    std::string want = "\xBA\xDD\xC6\xC1\xCA\xA4\xB6\xDE\xCA\xDF\xCE\xDF";
    CHECK(run(k, (int)want.size()) == std::string(16 - want.size(), ' ') + want);

    // 小さい字・長音・句点・中黒・ヴ、全角の英数字と空白、半角カナはそのまま。漢字など出せない字は飛ばす
    static Marquee s;
    CHECK(marquee_push(s, "ッャー。・ヴＡ１　ｱ漢?"));
    want = "\xAF\xAC\xB0\xA1\xA5\xB3\xDE" "A1 \xB1?";
    CHECK(run(s, (int)want.size()) == std::string(16 - want.size(), ' ') + want);

    // 入りきらない文は捨てる（流れているところは壊さない）
    static Marquee f;
    std::string big(kMarqueeBuf, 'x');
    CHECK(!marquee_push(f, big.c_str()));
    CHECK(step(f) == "-");
    CHECK(marquee_push(f, std::string(kMarqueeBuf - kMarqueeCols, 'y').c_str()));
    CHECK(!marquee_push(f, "z"));
    CHECK(step(f) == std::string(15, ' ') + "y");
    CHECK(marquee_push(f, ""));   // 空の文は何も足さない
    CHECK(!marquee_push(f, "z"));   // まだ 1 字しか読んでいないので、空白 2 字と z は入らない

    // 輪を何周しても、読んだところの後ろは使い回せる
    static Marquee r;
    for (int i = 0; i < 200; i++) {
        CHECK(marquee_push(r, "0123456789"));
        run(r, 12);
    }
    CHECK(step(r) == "-");
    CHECK(marquee_push(r, "END"));
    CHECK(run(r, 5) == " 0123456789  END");

    if (s_failed) return 1;
    printf("marquee ok\n");
    return 0;
}
