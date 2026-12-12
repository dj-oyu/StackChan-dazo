// 絵の道具（next/components/draw/drawing.cpp）のテスト。引数の JSON から IR を作り、相手の側（next/svg の renderer）で描いた画素を見る
#include "document.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include "renderer.h"

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("draw_test.cpp:%d: %s\n", __LINE__, #c); s_bad++; } } while (0)

static Drawing d;
static uint8_t s_ir[IR_MAX_BUFFER_BYTES], s_a[IR_MAX_BUFFER_BYTES], s_b[IR_MAX_BUFFER_BYTES], s_pkt[IR_MAX_BUFFER_BYTES + 16];
static char s_text[kSvgMax], s_why[160];
static uint16_t s_fb[800 * 480];
static svg_ttf_font_t s_font;
static uint8_t s_ttf[4 * 1024 * 1024];
static bool s_has_font;
static svg_renderer_ctx_t r;

static bool read(const std::string &json) {
    alignas(16) static char buf[96 * 1024];
    CHECK(json.size() < sizeof buf);
    memcpy(buf, json.c_str(), json.size() + 1);
    return drawing_read(d, js_parse(buf, json.size()), s_has_font ? &s_font : nullptr, s_ir, sizeof s_ir, s_text, s_why, sizeof s_why);
}
static void packet(ir_packet_type_t type, const void *p, size_t n) {
    const size_t len = ir_packet_pack(s_pkt, sizeof s_pkt, type, 0, (const uint8_t *)p, n);
    CHECK(len && svg_renderer_apply_packet(&r, s_pkt, len));
}
static void show() {
    svg_renderer_init(&r, s_fb, 800, 480);
    svg_renderer_attach_ir_buffers(&r, s_a, s_b, sizeof s_a);
    packet(IR_PKT_SCENE_FULL, d.svg.out_buf, d.svg.out_len);
    packet(IR_PKT_FRAME_COMMIT, nullptr, 0);
}
static bool red(float t, int x, int y) {   // t 秒の絵で、その画素が赤いか
    for (int i = 0; i < d.moves; i++) {
        ir_node_xform_payload_t p = {d.move[i].node, 0, drawing_at(d.move[i], t)};
        packet(IR_PKT_NODE_XFORM, &p, sizeof p);
    }
    CHECK(svg_renderer_render_active(&r, 0));
    return s_fb[y * 800 + x] == 0xF800;
}
static int reds() { int n = 0; for (uint16_t c : s_fb) n += c == 0xF800; return n; }

// 中心 (400, 240) の右 100 にある 40×40 の赤い四角。g の transform で置く（動かす前の行列が残ることも見る）
static std::string box(const char *moves) {
    return std::string(R"({"svg":"<svg viewBox=\"0 0 800 480\"><g transform=\"translate(400 240)\"><rect id=\"b\" transform=\"translate(100 0)\" x=\"-20\" y=\"-20\" width=\"40\" height=\"40\" fill=\"red\"/></g></svg>","moves":)") + moves + "}";
}

int main(int, char **argv) {
    CHECK(read(box("[]")) && d.moves == 0 && !s_why[0]);
    show();
    CHECK(red(0, 500, 240) && reds() == 1600);

    CHECK(read(box(R"([{"id":"b","move":"spin","seconds":4,"cx":400,"cy":240}])")));
    show();
    CHECK(red(0, 500, 240) && red(1, 400, 340) && !red(1, 500, 240) && red(2, 300, 240) && red(3, 400, 140) && red(4, 500, 240));
    CHECK(read(box(R"([{"id":"b","move":"spin","seconds":4,"cx":400,"cy":240,"degrees":-360}])")));
    show();
    CHECK(red(1, 400, 140));   // 負なら左回り

    CHECK(read(box(R"([{"id":"b","move":"swing","seconds":4,"cx":400,"cy":240,"degrees":90}])")));
    show();
    CHECK(red(0, 500, 240) && red(1, 400, 340) && red(2, 500, 240) && red(3, 400, 140));

    CHECK(read(box(R"([{"id":"b","move":"slide","seconds":2,"dy":100.5}])")));
    show();
    CHECK(red(0, 500, 240) && red(1, 500, 340) && red(0.5f, 500, 290) && red(1.5f, 500, 290) && red(2, 500, 240));
    CHECK(read(box(R"([{"id":"b","move":"flow","seconds":2,"dx":-200}])")));
    show();
    CHECK(red(0, 500, 240) && red(1, 400, 240) && red(1.5f, 350, 240) && red(2, 500, 240));

    CHECK(read(box(R"([{"id":"b","move":"blink","seconds":1}])")));
    show();
    CHECK(red(0.2f, 500, 240) && !red(0.7f, 500, 240) && reds() == 0 && red(1.2f, 500, 240));

    // 引数の誤り。理由には id が入る
    for (const char *m : {R"([{"id":"zz","move":"spin","seconds":1,"cx":0,"cy":0}])", R"([{"id":"b","move":"spin","seconds":1}])", R"([{"id":"b","move":"spin","seconds":0,"cx":0,"cy":0}])",
                          R"([{"id":"b","move":"slide","seconds":1}])", R"([{"id":"b","move":"jump","seconds":1}])", R"([{"id":"b","move":"spin","seconds":1,"cx":1e9,"cy":0}])",
                          R"([{"id":"b","move":"blink","seconds":1},{"id":"b","move":"blink","seconds":2}])", "[3]"})
        CHECK(!read(box(m)) && s_why[0]);
    CHECK(!read(box(R"([{"id":"zz","move":"blink","seconds":1}])")) && strstr(s_why, "zz"));
    for (const char *j : {"{}", R"({"svg":3})", R"({"svg":""})", R"({"svg":"ネコ"})", "[]", ""}) CHECK(!read(j) && s_why[0]);
    CHECK(!read(R"({"svg":"<svg>)" + std::string(kSvgMax, ' ') + R"(</svg>"})") && strstr(s_why, "長すぎる"));
    std::string many;
    for (int i = 0; i <= kMoves; i++) many += std::string(i ? "," : "[") + R"({"id":"b","move":"blink","seconds":1})";
    CHECK(!read(box((many + "]").c_str())));
    // 文字: 画面の字のフォントがあれば出て、なければ注意が付く。多すぎる文字は、減らすように返す
    const char *label = R"({"svg":"<svg viewBox=\"0 0 800 480\"><text id=\"t\" x=\"100\" y=\"200\" font-size=\"100\" fill=\"red\">抵抗</text></svg>","moves":[{"id":"t","move":"slide","seconds":2,"dy":200}]})";
    CHECK(!read(label) || strstr(s_why, "文字"));
    FILE *f = fopen(argv[1], "rb");
    const size_t ttf = f ? fread(s_ttf, 1, sizeof s_ttf, f) : 0;
    if (f) fclose(f);
    s_has_font = svg_ttf_open(&s_font, s_ttf, ttf);
    CHECK(s_has_font && read(label) && !s_why[0] && d.moves == 1);
    show();
    red(0, 0, 0);
    const int ink = reds();
    CHECK(ink > 2000 && ink < 12000);
    // 文字、グラデーション、切り抜き、線の端のあとにある部品も動く（IR の中の行列を、全部の命令を飛ばして探せる）
    CHECK(read(R"({"svg":"<svg viewBox=\"0 0 800 480\"><defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#00f\"/><stop offset=\"1\" stop-color=\"#0f0\"/></linearGradient>)"
               R"(<radialGradient id=\"h\"><stop offset=\"0\" stop-color=\"#00f\"/><stop offset=\"1\" stop-color=\"#0f0\"/></radialGradient><clipPath id=\"c\"><circle cx=\"60\" cy=\"60\" r=\"30\"/></clipPath></defs>)"
               R"(<rect width=\"99\" height=\"99\" fill=\"url(#g)\"/><rect width=\"99\" height=\"99\" fill=\"url(#h)\" clip-path=\"url(#c)\"/><path d=\"M0 300Q50 200 99 300t99 0c9 9 9 9 20 0\" stroke=\"#0f0\" stroke-width=\"5\" stroke-linecap=\"round\"/>)"
               R"(<text y=\"400\" font-size=\"30\" fill=\"#0f0\">抵抗と抵抗</text><rect id=\"b\" x=\"480\" y=\"220\" width=\"40\" height=\"40\" fill=\"red\"/></svg>","moves":[{"id":"b","move":"flow","seconds":2,"dx":-200}]})"));
    show();
    CHECK(red(0, 500, 240) && red(1, 400, 240) && reds() == 1600);

    // フォントにない記号は、形の近い字で出す
    CHECK(read(R"({"svg":"<svg viewBox=\"0 0 800 480\"><text y=\"99\" font-size=\"40\">5−2≤3•</text></svg>"})") && strstr(s_text, ">5-2≦3・<"));

    // スライド: ページごとに絵と話す文。話す文は、ページの頭に印（\f と資料の番号）を付けて 1 本につなぐ
    static Deck k;
    static uint8_t pool[kIrMaxDeck];
    alignas(16) static char js[4096];
    auto deck = [&](const std::string &json) {
        memcpy(js, json.c_str(), json.size() + 1);
        return deck_read(k, '3', js_parse(js, json.size()), d, s_has_font ? &s_font : nullptr, pool, sizeof pool, s_text, s_why, sizeof s_why);
    };
    const std::string one = R"({"svg":"<svg viewBox=\"0 0 800 480\"><rect width=\"40\" height=\"40\" fill=\"red\"/></svg>","say":"はじめ。"})";
    const std::string two = R"({"svg":"<svg viewBox=\"0 0 800 480\"><rect id=\"b\" width=\"20\" height=\"20\" fill=\"red\"/></svg>","moves":[{"id":"b","move":"flow","seconds":2,"dx":200}],"say":"つぎ\f。"})";
    CHECK(deck("{\"pages\":[" + one + "," + two + "]}") && k.pages == 2 && strcmp(k.say, "\f3はじめ。\f3つぎ 。") == 0);
    for (int i = 0; i < 2; i++) {   // どのページの IR も残っている
        d.svg.out_buf = (uint8_t *)k.page[i].ir, d.svg.out_len = k.page[i].ir_len, d.moves = k.page[i].moves;
        memcpy(d.move, k.page[i].move, sizeof d.move);
        show();
        CHECK(red(1, i * 100 + 5, 5) && reds() == (i ? 400 : 1600));
    }
    CHECK(!deck(R"({"pages":[]})") && k.pages == 0 && s_why[0]);
    CHECK(!deck("{\"pages\":[" + one + R"(,{"svg":"<svg></svg>","say":" "}]})") && strstr(s_why, "2 ページ目") && k.pages == 0);
    CHECK(!deck("{\"pages\":[" + one + R"(,{"svg":"x","say":"あ"}]})") && strstr(s_why, "2 ページ目"));
    many = one;
    for (int i = 0; i < kPages; i++) many += "," + one;
    CHECK(!deck("{\"pages\":[" + many + "]}") && strstr(s_why, "ページまで"));

    std::string lots;
    for (int i = 0; i < 1200; i++) {   // 同じ字は使い回されて小さくなるので、全部違う漢字にする
        const int c = 0x4E00 + i * 8;
        lots += {(char)(0xE0 | c >> 12), (char)(0x80 | (c >> 6 & 63)), (char)(0x80 | (c & 63))};
    }
    CHECK(!read(R"({"svg":"<svg viewBox=\"0 0 800 480\"><text font-size=\"20\">)" + lots + R"(</text></svg>"})") && strstr(s_why, "減らす"));

    // 文書: 行の頭の印で形が決まり、ページに分かれる。どのページも描けて、中身が下のページ番号の所まで出ない
    static DocWork o;
    auto doc = [&](const std::string &t, int w, int h, const std::string &pictures = "[]") {
        static char buf[32 * 1024];
        std::string j = "{\"pictures\":" + pictures + ",\"text\":\"";
        for (char c : t) c == '\n' ? j += "\\n" : c == '"' ? j += "\\\"" : j += c;
        snprintf(buf, sizeof buf, "%s\"}", j.c_str());
        return doc_read(k, o, js_parse(buf, strlen(buf)), w, h, d, s_has_font ? &s_font : nullptr, pool, sizeof pool, s_text, s_why, sizeof s_why);
    };
    auto turn_to = [&](int i) {
        d.svg.out_buf = (uint8_t *)k.page[i].ir, d.svg.out_len = k.page[i].ir_len, d.moves = k.page[i].moves;
        memcpy(d.move, k.page[i].move, sizeof d.move);
        show();
        return svg_renderer_render_active(&r, 0);
    };
    const std::string mix = "# 題**名** | 札 | 言いたいこと\n[一次] 段落 <b> & **強調**の文。\n= 320 | MHz | 速さ | 説明\n= 3 | 系統\n## 見出し | POSITION\n: 言葉 | 札 | 説明\n@ 2026-03 | 発表 | 文\n"
                            "| 甲 | 乙 |\n|---|---|\n| 1 | **2** |\n1. やる | 説明\n- 箇条\n! 注意 | 文\n> 大事\n~ 出典\n";
    static const int SIZE[][2] = {{800, 480}, {480, 800}, {1024, 600}, {1280, 720}, {720, 720}, {320, 240}};
    for (const auto &z : SIZE) {
        CHECK(doc(mix, z[0], z[1]) && k.pages >= 1 && !s_why[0] && !k.say[0]);
        CHECK(doc(mix + "## 長い章\n" + lots.substr(0, 2400) + "\n", z[0], z[1]) && k.pages >= 2);   // 入りきらない分は、次のページへ
        CHECK(doc("\n=\n|\n| |\n:  | | |\n**\n#\n# \n1.\n[\n[]\n@ ||||\n% \n" + std::string(1500, 'x') + "\n" + std::string("\xE3\x81"), z[0], z[1]) || strstr(s_why, "絵がない"));   // 欠けた書き方でも止まらない
        CHECK(doc("= 1\n: \n! \n> \n@ a\n" + std::string(1500, 'x'), z[0], z[1]));
    }
    many = mix + mix + mix + "## 章\n" + lots.substr(0, 1500) + "\n" + mix;
    CHECK(doc(many, 800, 480) && k.pages >= 4);
    for (int i = 0; i < k.pages; i++) {
        CHECK(turn_to(i));
        int bar = 0, low = 0;   // 上の帯は、読んだ所まで。番号のすぐ上の行には、何もない
        for (int x = 0; x < 800; x++) bar += s_fb[800 + x] != s_fb[800 * 479 + 799], low += s_fb[800 * 446 + x] != s_fb[800 * 479 + 799];
        CHECK(abs(bar - 800 * (i + 1) / k.pages) <= 1 && low == 0);
    }
    many = "";
    for (int i = 0; i < 45; i++) many += "## 章\n" + lots.substr((size_t)i * 30, 360) + "\n";
    CHECK(!doc(many, 320, 240) && strstr(s_why, "長すぎる") && k.pages == 0);
    CHECK(!doc(" \n", 800, 480) && s_why[0]);
    // 絵の窓: 絵は縮めて置かれ、動きの中心と動く先も合う。窓の外には出ない
    const std::string red_box = R"([{"svg":"<svg viewBox='0 0 100 100' width='9'><rect id='b' x='-50' y='40' width='70' height='20' fill='red'/></svg>","moves":[{"id":"b","move":"flow","seconds":2,"dx":50}]}])";
    CHECK(doc("% 1 | 題 | 説明\n- 箇条\n", 800, 480, red_box) && k.pages == 1 && k.page[0].moves == 1 && turn_to(0));
    const float zoom = k.page[0].move[0].dx / 50;
    CHECK(zoom > 2 && abs(reds() - (int)(20 * 20 * zoom * zoom)) < 80 * zoom);   // 窓の左にはみ出した 50 は見えない
    CHECK(doc("文だけ", 800, 480, red_box) && k.page[0].moves == 1);             // 文に「% 番号」がなければ、最後に出す
    CHECK(!doc("% 2 | 題", 800, 480, red_box) && strstr(s_why, "「% 2」の絵がない"));
    CHECK(!doc("% 1 | 題\n% 1", 800, 480, red_box) && strstr(s_why, "2 回"));
    CHECK(!doc("% 1", 800, 480, R"([{"svg":"だめ"}])") && strstr(s_why, "1 枚目の絵"));

    // 画面の写真: 「svgshot <何文字目から> <全部の長さ> <全部の crc32> <文字>」を集める。抜けた分と、前の写真の残りは足さない
    static char pic[16];
    DrawPicture p = {pic, sizeof pic, 0, 0, 0};
    const uint32_t crc = ir_crc32((const uint8_t *)"AAAABBBBCC==", 12);
    char ln[80];
    auto got = [&](unsigned at, unsigned total, uint32_t c, const char *text) {
        snprintf(ln, sizeof ln, "svgshot %u %u %u %s", at, total, (unsigned)c, text);
        return picture_take(p, ln);
    };
    CHECK(got(4, 12, crc, "BBBB") == PICTURE_SKIP && p.len == 0);                                            // 初めがまだ
    CHECK(got(0, 12, crc, "AAAA") == PICTURE_MORE && p.len == 4 && got(8, 12, crc, "CC==") == PICTURE_SKIP);  // 間が抜けた
    CHECK(got(4, 12, crc + 1, "XXXX") == PICTURE_SKIP && got(4, 12, crc, "BBBB") == PICTURE_MORE);
    CHECK(got(4, 12, crc, "BBBB") == PICTURE_SKIP && got(8, 12, crc, "CC==") == PICTURE_DONE && strcmp(pic, "AAAABBBBCC==") == 0);
    CHECK(got(0, 12, crc, "AAAABBBBCC=X") == PICTURE_SKIP && p.len == 0);                                     // 壊れていたら、初めから
    CHECK(got(0, 4, crc, "AAAABBBB") == PICTURE_SKIP && got(0, 16, crc, "AAAA") == PICTURE_NONE);             // 長さが合わない / 置き場に入らない
    CHECK(got(0, 0, 0, "") == PICTURE_NONE && picture_take(p, "svgshot x") == PICTURE_SKIP);                  // 撮れなかった

    if (s_bad) return 1;
    puts("draw_test: ok");
    return 0;
}
