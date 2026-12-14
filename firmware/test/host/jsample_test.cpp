// 文字の雨に流す字の、飛び飛び読み（agent/components/jscan/jsample.c）の PC のテスト
//   zig cc -std=c11 -O2 -I$J/include -c $J/jsample.c $J/jscan_cls.c && zig c++ -std=c++17 -O2 -I$J/include jsample_test.cpp jsample.o jscan_cls.o
#include <stdio.h>
#include <string.h>
#include <string>
#include "jsample.h"

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("NG %s:%d %s\n", __FILE__, __LINE__, #c); s_bad++; } } while (0)

// 1 字 1 文字の並びにして比べる。系統: A 英数 h ひらがな k カタカナ K 漢字 S 記号。_ 空き、| 切れ目、役物は ( ) . - ~ " : *
// コードの字は役で: w 予約語、i 識別子、$ 文字列、9 数、# 注釈、記号はそのバイト
static char mark_char(int m) {
    return m == JSM_OPEN ? '(' : m == JSM_CLOSE ? ')' : m == JSM_DOT ? '.' : m == JSM_BAR ? '-' : m == JSM_ELLIPSIS ? '~' : m == JSM_QUOTE ? '"' : m == JSM_COLON ? ':' : '*';
}
static std::string show(const jsg_t *g, int n) {
    std::string s;
    for (int i = 0; i < n; i++) {
        if (g[i].kind == JSG_GAP) s += '_';
        else if (g[i].kind == JSG_BREAK) s += '|';
        else if (g[i].kind == JSG_MARK) s += mark_char(g[i].mark);
        else if (g[i].family != JSF_CODE) s += "AhkKS"[g[i].family];
        else s += g[i].cls == JSC_PUNCT ? (char)g[i].seed : "?iw$9#"[g[i].cls < 6 ? g[i].cls : 0];
    }
    return s;
}

static jsg_t g_out[8192];
static std::string run(const char *text, int stride, jsample_state *st = nullptr, int bytes = -1) {
    jsample_state local = {};
    const int n = jsample(st ? st : &local, text, bytes < 0 ? (int)strlen(text) : bytes, stride, g_out, 8192);
    return show(g_out, n);
}

static void expect(const char *name, const std::string &got, const char *want) {
    printf("%-10s %s\n", name, got.c_str());
    if (got != want) printf("NG         %s（期待）\n", want), s_bad++;
}

// 文を chunk バイトずつ渡して（流れてくる返事のように）、印を見る
static jsample_state feed(const std::string &text, int chunk, int stride) {
    jsample_state st = {};
    for (size_t at = 0; at < text.size(); at += (size_t)chunk) {
        const int n = text.size() - at < (size_t)chunk ? (int)(text.size() - at) : chunk;
        jsample(&st, text.data() + at, n, stride, g_out, 8192);
    }
    return st;
}

int main() {
    // 1 バイトずつ跳ぶと、全部の字を 1 回ずつ見る（字の途中に落ちた見本は、次の字の頭に合わせて捨てる）
    expect("stride1", run("今日の天気は？\n東京は「晴れ」、最高気温は18度です。", 1), "KKhKKh___|KKh(Kh)_KKKKhAAKhh___");
    expect("english", run("Hi, it's 5 o'clock!\nOK.", 1), "AA__AA\"A_A_A\"AAAAA___|AA.");
    // 役物しか見えないときは、先の字（8 バイトまで）の系統を使う。それより先は見ない
    expect("ahead", run("、ア", 6), "_k");
    expect("bounded", run("、、、、、、、、ア", 30), "___AAAAAA");   // 、が 3 つ見え、その先（9 バイト目から）は読まない。残りは前の系統（はじめは英数）で、3 バイトずつの字
    // JSON のエスケープ（\uXXXX と \n）
    expect("escape", run("\"\\u4eca\\u65e5\\n\\u306f\"", 1), "\"KK|h\"");
    // 跳んだバイト数を、見えた字の 1 字のバイト数で割る（3 バイトの字が 8 字 = 24 バイトを、8 バイトずつ跳ぶ）
    expect("estimate", run("あいうえおかきく", 8), "hhhhhhhh");
    {   // 役物の Bitap の表（const の表を、型の一覧と突き合わせる）: 型のあとにカタカナを置き、見本 1 つで読む
        static const struct { const char *s; const char *want; } kMarks[] = {
            {"\n", "|k"}, {"\t", "_k"}, {" ", "_k"}, {"\xE3\x80\x80", "_k"}, {"\xE3\x80\x82", "___k"}, {"\xEF\xBC\x81", "___k"}, {"\xEF\xBC\x9F", "___k"},
            {"!", "___k"}, {"?", "___k"}, {"\xE3\x80\x81", "_k"}, {",", "_k"}, {"\xE3\x80\x8C", "(k"}, {"\xE3\x80\x8E", "(k"}, {"\xEF\xBC\x88", "(k"},
            {"\xE3\x80\x90", "(k"}, {"(", "(k"}, {"[", "(k"}, {"\xE3\x80\x8D", ")k"}, {"\xE3\x80\x8F", ")k"}, {"\xEF\xBC\x89", ")k"}, {"\xE3\x80\x91", ")k"},
            {")", ")k"}, {"]", ")k"}, {"\xE3\x83\xBB", ".k"}, {".", ".k"}, {"\xE3\x83\xBC", "-k"}, {"\xE2\x80\xA6", "~k"}, {"\"", "\"k"}, {"'", "\"k"},
            {":", ":k"}, {";", ":k"}};
        int bad = 0;
        for (const auto &m : kMarks) {
            const std::string text = std::string(m.s) + "\xE3\x82\xA2";
            const std::string got = run(text.c_str(), 64);
            if (got.compare(0, strlen(m.want), m.want) != 0) printf("NG marks   %s → %s\n", m.want, got.c_str()), bad++;
        }
        printf("marks      %d 個の型、違い %d\n", (int)(sizeof kMarks / sizeof *kMarks), bad);
        s_bad += bad;
    }
    {   // 同じ字は同じ形の種
        jsg_t a[4], b[4];
        jsample_state s1 = {}, s2 = {};
        jsample(&s1, "猫", 3, 3, a, 4);
        jsample(&s2, "猫", 3, 3, b, 4);
        CHECK(a[0].seed == b[0].seed && a[0].family == JSF_KANJI);
    }
    const std::string prose_jp = [] {
        std::string t;
        for (int i = 0; i < 40; i++) t += "明日の東京は晴れのち曇り、最高気温は十八度の予想です。";
        return t;
    }();
    {   // 長い和文を 8 バイトずつ: 字の数はおおよそ合い、続きのバイトを字と読むこと（記号に化けること）はない
        jsample_state st = {};
        const int n = jsample(&st, prose_jp.data(), (int)prose_jp.size(), 8, g_out, 8192);
        int chars = 0, sym = 0;
        for (int i = 0; i < n; i++) chars += g_out[i].kind != JSG_BREAK, sym += g_out[i].kind == JSG_CHAR && g_out[i].family == JSF_SYMBOL;
        printf("long       %d バイト → %d 字（本当は %d 字）、記号 %d\n", (int)prose_jp.size(), chars, 40 * 27, sym);
        CHECK(sym == 0 && chars > 40 * 27 * 8 / 10 && chars < 40 * 27 * 12 / 10);
    }
    // コード: 役と長さは文を読まずに作る。字の数は跳んだバイト数、改行は見えたところと、見えない行は作った長さで
    std::string src;
    for (int i = 0; i < 12; i++) src += "def area(r):\n    if r < 0:\n        return 0\n    return 3.14 * r * r  # circle\n\n";
    {
        jsample_state st = {};
        const int n = jsample(&st, src.data(), (int)src.size(), 8, g_out, 8192);
        int chars = 0, lines = 0, kw = 0, indented = 0, prose = 0;
        for (int i = 0; i < n; i++) {
            const jsg_t &g = g_out[i];
            chars += g.kind != JSG_BREAK, kw += g.cls == JSC_KEYWORD, prose += g.kind == JSG_CHAR && g.family != JSF_CODE;
            if (g.kind == JSG_BREAK) lines++, indented += i + 2 < n && g_out[i + 1].kind == JSG_GAP && g_out[i + 2].kind == JSG_GAP;
        }
        printf("code       %d バイト（%d 行）→ %d 字、%d 行（字下げあり %d）、予約語の字 %d、地の文の字 %d\n", (int)src.size(), 12 * 5, chars, lines, indented, kw, prose);
        printf("           %s\n", show(g_out, n < 110 ? n : 110).c_str());
        CHECK(chars > (int)src.size() * 7 / 10 && chars < (int)src.size() * 13 / 10);
        CHECK(lines > 12 * 5 / 3 && lines < 12 * 5 * 2 && indented > lines / 5 && kw > 0 && prose == 0);
    }
    {   // 見本の窓（見本の場所の前 5 バイトから後ろ 24 バイトまで）のほかは読まない: そのほかのバイトを全部替えても、出る字は同じ
        std::string text = prose_jp.substr(0, 300) + "\n```c\n" + src.substr(0, 300) + "```\n" + "{\"a\":\"\\u4eca\\n\"}" + prose_jp.substr(0, 200);
        const int stride = 40;
        const std::string a = run(text.c_str(), stride, nullptr, (int)text.size());
        std::string poisoned = text;
        for (int x = 0; x < (int)text.size(); x++) {
            const int at = x - x % stride;
            const bool near = x - at < 24 || (at + stride - x <= 5 && at + stride < (int)text.size());
            if (!near) poisoned[x] = (char)0xFF;
        }
        const std::string b = run(poisoned.c_str(), stride, nullptr, (int)poisoned.size());
        printf("window     %d バイトを %d バイトおき: 窓のほかを替えても %s\n", (int)text.size(), stride, a == b ? "同じ" : "違う");
        CHECK(a == b);
    }
    {   // 印: 地の文だけなら出ない。``` で囲んだコードが混ざると、その近くの場所で出る
        const std::string en = "The weather in Tokyo will be sunny tomorrow, with a high of 18 degrees. You will not need an umbrella. ";
        std::string prose_en;
        for (int i = 0; i < 6; i++) prose_en += en;
        const jsample_state a = feed(prose_jp, 64, 16), b = feed(prose_en, 64, 16);
        const std::string mixed = prose_jp.substr(0, 540) + "\n```python\n" + src.substr(0, 400) + "```\n" + prose_jp.substr(0, 270);
        const jsample_state c = feed(mixed, 32, 16);
        printf("hint       和文 %d、英文 %d、コード入り %d（場所 %u、``` は %d バイト目）\n", a.hint, b.hint, c.hint, c.hint_at, 541);
        CHECK(a.hint == 0 && b.hint == 0);
        CHECK(c.hint > 0 && c.hint_at + 48 > 541 && c.hint_at < 541 + 48);
    }
    // JSON の枠（記号が多い窓）はコードの色。中の和文の窓は地の文に戻る
    {
        const std::string got = run("{\"type\":\"text_delta\",\"text\":\"明日は晴れ、気温は十八度です。\"}", 8);
        printf("json       %s\n", got.c_str());
        CHECK(got.find_first_of("Kh") != std::string::npos && got.find_first_of("iw$9") < got.find_first_of("Kh"));
    }
    printf(s_bad ? "jsample: %d 件 NG\n" : "jsample: ok\n", s_bad);
    return s_bad ? 1 : 0;
}
