// 絵の道具（agent/components/draw/drawing.cpp）のテスト。引数の JSON から IR を作り、相手の側（agent/svg の renderer）で描いた画素を見る
#include "document.h"
#include "draw.h"
#include "groove.h"
#include "song.h"
#include "source.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include "ir_framing.h"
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

// 曲の中継（song.h）。相手の代わり: 続きだけを受け取り、数を答える。lose 個に 1 つくらい落とす（規則どおりに落とすと、送り直しのたびに同じものが落ちる）
static void songs() {
    static Song s;
    static uint8_t in[300 * 1000], out[sizeof in], part[kSongHead + kSongPart];
    for (size_t i = 0; i < sizeof in; i++) in[i] = (uint8_t)(i * 2654435761u >> 24);
    for (const int lose : {0, 7, 2}) {
        int64_t now = 1;
        song_start(s, 77, now);
        size_t fed = 0, have = 0;
        uint32_t dice = 1;
        bool ended = false;
        for (int tick = 0; tick < 40000 && s.state == SONG_FLOWING; tick++, now += 33000) {
            if (fed < sizeof in) fed += song_put(s, in + fed, std::min<size_t>(4096, sizeof in - fed));
            CHECK(s.put - s.have <= kSongRing && s.sent - s.have <= kSongAhead);
            if (fed == sizeof in) s.closed = true;
            for (int i = 0; i < 2; i++) {
                const size_t n = song_part(s, now, part);
                if (!n || (lose && ((dice = dice * 1664525 + 1013904223) >> 16) % (uint32_t)lose == 0)) continue;
                uint32_t h[2];
                memcpy(h, part, sizeof h);
                CHECK(h[0] == 77 && n <= sizeof part && (n > kSongHead || h[1] == sizeof in));
                if (h[1] != have) continue;
                memcpy(out + have, part + kSongHead, n - kSongHead), have += n - kSongHead;
                ended = n == kSongHead;
            }
            if (tick % 6 == 0) song_heard(s, 77, (uint32_t)have, ended ? 2 : 1, now);
        }
        CHECK(s.state == SONG_OVER && have == sizeof in && !memcmp(in, out, sizeof in));
    }
    song_start(s, 5, 0);
    CHECK(!song_part(s, 60 * 1000 * 1000, part) && s.state == SONG_FLOWING);   // 何も渡されていない間は、答えがなくても待つ
    song_put(s, in, 100);
    CHECK(song_part(s, 61 * 1000 * 1000, part) == kSongHead + 100 && !song_part(s, 61 * 1000 * 1000, part));
    song_heard(s, 4, 100, 2, 61 * 1000 * 1000);   // 前の曲の答え
    CHECK(s.state == SONG_FLOWING && !s.have);
    song_heard(s, 5, 500, 1, 61 * 1000 * 1000);   // 渡していない数
    CHECK(!s.have && song_part(s, 62 * 1000 * 1000, part) == kSongHead + 100);   // 0.6 秒進まないので、初めから
    CHECK(!song_part(s, 72 * 1000 * 1000, part) && s.state == SONG_LOST);
    song_start(s, 6, 0), song_put(s, in, 100), song_part(s, 0, part), song_heard(s, 6, 100, 2, 1);
    CHECK(s.state == SONG_LOST);   // 全部渡す前に、相手がやめた
    // 歌のある曲なのに、歌詞を忘れた頼みを見分ける
    auto forgot = [](const char *json) { return song_lyrics_forgotten(js_parse(json, strlen(json))); };
    CHECK(forgot(R"({"caption":"Bright J-pop, female vocals"})") && forgot(R"({"caption":"calm piano","lyrics":" \n"})"));
    CHECK(!forgot(R"({"caption":"calm piano, Instrumental"})") && !forgot(R"({"caption":"J-pop","lyrics":"[Verse 1]\nおはよう"})"));
}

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
    const auto apply = [](const uint8_t *p, size_t n, void *) { return svg_renderer_apply_packet(&r, p, n); };
    CHECK(svg_anim_step(&d.motion, t * 1000, true, false, s_pkt, sizeof s_pkt, apply, nullptr) >= 0);
    CHECK(svg_renderer_render_active(&r, 0));
    return s_fb[y * 800 + x] == 0xF800;
}
static int reds() { int n = 0; for (uint16_t c : s_fb) n += c == 0xF800; return n; }

static uint16_t at(float t, int x, int y) { red(t, x, y); return s_fb[y * 800 + x]; }   // t 秒の絵の、その画素の色

// Producer の音（groove.h）: 重み、小節の頭での替わり目、足し算。絵: 題名がふくらみ、拍の印が進む
static void groove() {
    float w[kLoops];
    groove_weights(0, 2, w);
    CHECK(w[3] == .44f && w[5] == .44f && !w[0] && !w[1] && !w[2] && !w[4]);
    groove_weights(3, 3, w);
    CHECK(w[1] == .44f && w[3] == .44f && w[4] == .44f && !w[0] && !w[2] && !w[5]);
    groove_weights(kGrooveStop, 3, w);
    CHECK(!w[0] && !w[1] && !w[2] && !w[3] && !w[4] && !w[5]);
    static int16_t loops[kLoops][kLoopFrame], out[kLoopFrame];
    const int16_t *loop[kLoops];
    for (int k = 0; k < kLoops; k++) { loop[k] = loops[k]; for (int16_t &v : loops[k]) v = (int16_t)(1000 * (k + 1)); }
    Groove g;
    groove_start(g, 0, 1);   // 鍵盤 K2 だけ: 0.44 * 6000
    for (int i = 0; i < 37; i++) groove_frame(g, loop, out);
    CHECK(out[0] == 2640 && out[kLoopFrame - 1] == 2640);
    CHECK(groove_cue(g, 1, 3) == 100 && g.mood == 0);   // 次の小節の頭
    while (g.idx < 100) groove_frame(g, loop, out);
    CHECK(out[500] == 2640 && g.mood == 0);
    groove_frame(g, loop, out);   // 100 番目: 前の重みから滑らかに替える（D1・B1・K1 で 0.44 * 9000）
    CHECK(g.mood == 1 && g.energy == 3 && out[0] == 2640 && out[kLoopFrame - 1] == 3960 && out[480] > 2640 && out[480] < 3960);
    groove_frame(g, loop, out);
    CHECK(out[0] == 3960);
    CHECK(groove_cue(g, 2, 2) == 200);
    for (int16_t &v : loops[0]) v = 32000;
    groove_start(g, 0, 3);
    for (int16_t &v : loops[1]) v = 32000;
    for (int16_t &v : loops[3]) v = 32000;
    for (int16_t &v : loops[5]) v = 32000;
    groove_frame(g, loop, out);
    CHECK(out[0] == 32767);   // あふれれば切る
    CHECK(kGrooveSongFrames % kLoopFrames == 0);   // 曲の替わり目がループの頭に来る

    // 絵。属性は ' だけなので、そのまま JSON の文字列に入る
    static char svg[kSvgMax];
    CHECK(groove_svg(0, 3, "A'<&\"\\夜", svg, sizeof svg) && !strchr(svg, '"') && !strchr(svg, '\\'));
    CHECK(!groove_svg(0, 3, "GROOVE", svg, 200));
    CHECK(groove_svg(0, 3, "GROOVE", svg, sizeof svg));
    CHECK(read(std::string("{\"svg\":\"") + svg + "\"}") && !s_why[0] && d.motion.node_count == 3);
    show();
    const uint16_t mark = at(.1f, 59, 344), paper = at(.1f, 20, 20);
    CHECK(mark != paper);
    CHECK(at(.6f, 104, 344) == mark && at(.6f, 59, 344) == paper);   // 2 拍目
    CHECK(at(2.1f, 239, 344) == mark && at(7.6f, 734, 344) == mark && at(8.1f, 59, 344) == mark);   // 5 拍目、16 拍目、次の周
    const auto ink = [&](float t) { at(t, 0, 0); int n = 0; for (int y = 100; y < 330; y++) for (int x = 0; x < 800; x++) n += s_fb[y * 800 + x] != paper; return n; };
    CHECK(ink(0) > ink(.2f) && ink(.5f) > ink(.7f) && ink(0) > ink(.5f));   // 拍の頭でふくらみ、1 拍目がいちばん大きい
    CHECK(groove_svg(kGrooveStop, 3, "PAUSE", svg, sizeof svg) && read(std::string("{\"svg\":\"") + svg + "\"}") && !s_why[0] && !d.motion.node_count);
}

// 中心 (400, 240) の右 100 にある 40×40 の赤い四角。g の transform で置く（動かす前の行列が残ることも見る）
static std::string box(const char *inside) {
    return std::string(R"({"svg":"<svg viewBox='0 0 800 480'><g transform='translate(400 240)'><rect transform='translate(100 0)' x='-20' y='-20' width='40' height='40' fill='red'>)") + inside + R"(</rect></g></svg>"})";
}

int main(int, char **argv) {
    CHECK(read(box("")) && !d.motion.node_count && !s_why[0]);
    show();
    CHECK(red(0, 500, 240) && reds() == 1600);
    CHECK(read(box("<animateTransform attributeName='transform' type='rotate' from='0' to='360' dur='4s' repeatCount='indefinite'/>")) && !s_why[0]);
    show();
    CHECK(red(0, 400, 240) && red(1, 400, 240) && !red(1, 500, 240));   // 標準どおり、足さなければ元の transform に取って代わる
    CHECK(read(box("<animate attributeName='x' values='-20;80;-20' dur='2s' repeatCount='indefinite'/><animate attributeName='fill' values='red;blue' calcMode='discrete' dur='8s'/>")));
    show();
    CHECK(red(0, 500, 240) && red(1, 600, 240) && red(0.5f, 550, 240) && red(2, 500, 240) && !red(5, 600, 240));

    for (const char *j : {"{}", R"({"svg":3})", R"({"svg":""})", R"({"svg":"ネコ"})", "[]", ""}) CHECK(!read(j) && s_why[0]);
    CHECK(!read(R"({"svg":"<svg>)" + std::string(kSvgMax, ' ') + R"(</svg>"})") && strstr(s_why, "長すぎる"));
    // 書いたとおりに出ない所は、絵を出したうえで言う
    CHECK(read(box("<pattern/><image/>")) && strstr(s_why, "効いていないもの: pattern、image。"));
    CHECK(read(box("<filter id='f'><feMorphology/></filter>")) && strstr(s_why, "効いていないもの: feMorphology。"));
    CHECK(read(box("<filter id='f'><feGaussianBlur stdDeviation='4'/></filter><rect width='9' height='9' filter='url(#f)'/>")) && !s_why[0]);
    std::string many;
    for (unsigned i = 0; i <= SVG_ANIM_MAX_NODES; i++) many += "<rect width='1' height='1'><animate attributeName='x' to='9' dur='1s'/></rect>";
    CHECK(read("{\"svg\":\"<svg>" + many + "</svg>\"}") && strstr(s_why, "動かないアニメーションが"));
    // 文字: 画面の字のフォントがあれば出て、なければ注意が付く。多すぎる文字は、減らすように返す
    const char *label = R"({"svg":"<svg viewBox=\"0 0 800 480\"><text x=\"100\" y=\"200\" font-size=\"100\" fill=\"red\">抵抗<animateTransform attributeName=\"transform\" type=\"translate\" additive=\"sum\" from=\"0 0\" to=\"0 200\" dur=\"2s\" repeatCount=\"indefinite\"/></text></svg>"})";
    CHECK(!read(label) || strstr(s_why, "文字"));
    FILE *f = fopen(argv[1], "rb");
    const size_t ttf = f ? fread(s_ttf, 1, sizeof s_ttf, f) : 0;
    if (f) fclose(f);
    s_has_font = svg_ttf_open(&s_font, s_ttf, ttf);
    CHECK(s_has_font && read(label) && !s_why[0] && d.motion.node_count == 1);
    show();
    red(0, 0, 0);
    const int ink = reds();
    CHECK(ink > 2000 && ink < 12000);
    // 文字、グラデーション、切り抜き、マスク、線の端のあとにある部品も動く
    CHECK(read(R"({"svg":"<svg viewBox=\"0 0 800 480\"><defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#00f\"/><stop offset=\"1\" stop-color=\"#0f0\"/></linearGradient>)"
               R"(<radialGradient id=\"h\"><stop offset=\"0\" stop-color=\"#00f\"/><stop offset=\"1\" stop-color=\"#0f0\"/></radialGradient><clipPath id=\"c\"><circle cx=\"60\" cy=\"60\" r=\"30\"/></clipPath><mask id=\"m\"><circle id=\"n\" cx=\"60\" cy=\"60\" r=\"30\" fill=\"#fff\"/></mask></defs><rect width=\"99\" height=\"99\" fill=\"#0f0\" mask=\"url(#m)\"/>)"
               R"(<rect width=\"99\" height=\"99\" fill=\"url(#g)\"/><rect width=\"99\" height=\"99\" fill=\"url(#h)\" clip-path=\"url(#c)\"/><path d=\"M0 300Q50 200 99 300t99 0c9 9 9 9 20 0\" stroke=\"#0f0\" stroke-width=\"5\" stroke-linecap=\"round\"/>)"
               R"(<text y=\"400\" font-size=\"30\" fill=\"#0f0\">抵抗と抵抗</text><rect x=\"480\" y=\"220\" width=\"40\" height=\"40\" fill=\"red\"><animateTransform attributeName=\"transform\" type=\"translate\" additive=\"sum\" from=\"0 0\" to=\"-200 0\" dur=\"2s\" repeatCount=\"indefinite\"/></rect></svg>"})"));
    show();
    CHECK(red(0, 500, 240) && red(1, 400, 240) && reds() == 1600);

    // フォントにない記号は、形の近い字で出す
    CHECK(read(R"({"svg":"<svg viewBox=\"0 0 800 480\"><text y=\"99\" font-size=\"40\">5−2≤3•</text></svg>"})") && strstr(s_text, ">5-2≦3・<"));

    // スライド: ページごとに絵と話す文。話す文は、ページの頭に印（\f と資料の番号とページ）を付けて 1 本につなぐ
    static Deck k;
    static uint8_t pool[kIrMaxDeck];
    alignas(16) static char js[4096];
    auto deck = [&](const std::string &json) {
        memcpy(js, json.c_str(), json.size() + 1);
        return deck_read(k, '3', js_parse(js, json.size()), d, s_has_font ? &s_font : nullptr, pool, sizeof pool, s_text, s_why, sizeof s_why);
    };
    const std::string one = R"({"svg":"<svg viewBox=\"0 0 800 480\"><rect width=\"40\" height=\"40\" fill=\"red\"/></svg>","say":"はじめ。"})";
    const std::string two = R"({"svg":"<svg viewBox=\"0 0 800 480\"><rect width=\"20\" height=\"20\" fill=\"red\"><animateTransform attributeName=\"transform\" type=\"translate\" additive=\"sum\" from=\"0 0\" to=\"200 0\" dur=\"2s\" repeatCount=\"indefinite\"/></rect></svg>","say":"つぎ\f。"})";
    CHECK(deck("{\"pages\":[" + one + "," + two + "]}") && k.pages == 2 && strcmp(k.say, "\f3Aはじめ。\f3Bつぎ 。") == 0);
    // 話し直す文は、そのページから待たずに進むページの分。印にページが書いてあるので、途中からでも読み上げのページは合う
    char again[64];
    CHECK(deck_route(k, k.say, 1, again, sizeof again) && strcmp(again, k.say) == 0);
    CHECK(deck_route(k, k.say, 2, again, sizeof again) && strcmp(again, "\f3Bつぎ 。") == 0);
    CHECK(!deck_route(k, k.say, 3, again, sizeof again) && !deck_route(k, k.say, 2, again, 8));
    CHECK(strstr(s_text, "<circle r=\"34\""));
    CHECK(deck("{\"pages\":[" + one + "," + one + "]}") && k.page[1].ir_len > k.page[0].ir_len);
    CHECK(deck("{\"pages\":[" + one + "," + two + "]}"));
    for (int i = 0; i < 2; i++) {   // どのページの IR も残っている
        d.svg.out_buf = (uint8_t *)k.page[i].ir, d.svg.out_len = k.page[i].ir_len;
        drawing_motion(k.page[i], d.motion);
        show();
        CHECK(k.page[i].nodes == i && k.page[i].size > k.page[i].ir_len == i && red(1, i * 100 + 5, 5) && reds() == (i ? 400 : 1600));
    }
    CHECK(!deck(R"({"pages":[]})") && k.pages == 0 && s_why[0]);
    CHECK(!deck("{\"pages\":[" + one + R"(,{"svg":"<svg></svg>","say":" "}]})") && strstr(s_why, "2 ページ目") && k.pages == 0);
    CHECK(!deck("{\"pages\":[" + one + R"(,{"svg":"x","say":"あ"}]})") && strstr(s_why, "2 ページ目"));
    // 押せるスライド（spec/slides.qnt の valid）: <a href="#name"> と next の行き先は、svg のあるページ。押せる所のあるページに next はない。
    // 押されるのを待たずに回り続ける輪はない。#reply は行き先を持たない
    auto pg = [](const char *name, const char *links, const char *next = "") {
        return std::string(R"({"name":")") + name + R"(","svg":"<svg viewBox=\"0 0 800 480\">)" + links + R"(<rect width=\"9\" height=\"9\"/></svg>","say":"あ")"
               + (*next ? std::string(R"(,"next":")") + next + "\"" : "") + "}";
    };
    auto slides = [&](std::initializer_list<std::string> ps) {
        std::string j = "{\"pages\":[";
        for (const std::string &p : ps) j += (j.back() == '[' ? "" : ",") + p;
        return deck(j + "]}");
    };
    const char *toBC = R"(<a href=\"#q1-right\"><rect width=\"9\" height=\"9\"/></a><a href='#q1-wrong'><text>×</text></a>)";
    CHECK(slides({pg("q1", toBC), pg("q1-right", "", "end"), pg("q1-wrong", ""), pg("end", R"(<a href=\"#reply\"><text>もっと &amp; <tspan>知りたい</tspan></text></a>)")}) && k.pages == 4);
    // 行き先は並び順の番号、#reply は kReply と中の文字。描く側が返す <a> の node の id も、文書の順にページに残る
    CHECK(k.plan.pages == 4 && k.plan.page[0].links == 2 && k.plan.page[0].to[0] == 1 && k.plan.page[0].to[1] == 2 && k.plan.page[1].next == 3);
    CHECK(k.plan.page[3].links == 1 && k.plan.page[3].to[0] == kReply && strcmp(k.answer[3][0], "もっと & 知りたい") == 0);
    CHECK(k.page[0].links == 2 && k.page[0].link[0] && k.page[0].link[1] && k.page[0].link[0] != k.page[0].link[1] && k.page[1].links == 0);
    CHECK(deck_route(k, k.say, 1, again, sizeof again) && strcmp(again, "\f3Aあ") == 0);   // 押せるページで止まる
    CHECK(deck_route(k, k.say, 2, again, sizeof again) && strcmp(again, "\f3Bあ\f3Dあ") == 0);   // next で飛ぶ
    CHECK(slides({pg("a", R"(<use href=\"#r\"/><a href=\"https://x\"><text>外</text></a><animate href=\"#r\"/>)"), pg("b", "")}) && k.plan.page[0].links == 0);   // <a href="#..."> だけを見る
    CHECK(!slides({pg("a", R"(<a href=\"#reply\"><rect width=\"9\" height=\"9\"/></a>)")}) && strstr(s_why, "返事"));   // 返事に渡す文字がない
    CHECK(!slides({pg("a", R"(<defs><a href=\"#b\"><rect id=\"r\" width=\"9\" height=\"9\"/></a></defs>)"), pg("b", "")}) && strstr(s_why, "<defs>"));
    CHECK(!slides({pg("q1", R"(<a href=\"#zz\"/>)"), pg("b", "")}) && strstr(s_why, "1 ページ目") && strstr(s_why, "「zz」"));
    CHECK(!slides({pg("a", "", "zz"), pg("b", "")}) && strstr(s_why, "1 ページ目") && strstr(s_why, "「zz」"));
    CHECK(!slides({pg("a", R"(<a href=\"#b\"/>)", "b"), pg("b", "")}) && strstr(s_why, "1 ページ目") && strstr(s_why, "next"));
    CHECK(!slides({pg("a", "", "b"), pg("b", "", "a")}) && strstr(s_why, "回り続ける"));
    CHECK(slides({pg("a", R"(<a href=\"#b\"/>)"), pg("b", "", "a")}));   // 押されるのを待つページを挟む輪はよい
    CHECK(!deck("{\"pages\":[" + pg("a", R"(<a href=\"#z\"/>)") + R"(,{"name":"z"}]})") && strstr(s_why, "「z」"));   // 行き先に svg がない
    many = one;
    for (int i = 0; i < kPages; i++) many += "," + one;
    CHECK(!deck("{\"pages\":[" + many + "]}") && strstr(s_why, "ページまで"));

    // 元の中身を残しておき、足す・直す・挟む・消すは、完成形の並びを書くだけで済ませる。変えないページは名前だけ
    alignas(16) static char old[4096], made[4096];
    auto merge = [&](const std::string &base, const std::string &next, size_t cap = sizeof made) -> std::string {
        memcpy(old, base.c_str(), base.size() + 1), memcpy(js, next.c_str(), next.size() + 1);
        const int32_t n = deck_merge(base.empty() ? js_val{nullptr, 0} : js_parse(old, base.size()), js_parse(js, next.size()), made, cap, s_why, sizeof s_why);
        if (n >= 0) CHECK(js_type(js_parse(made, (size_t)n)) == JS_OBJ);
        return n < 0 ? "" : made;
    };
    const std::string base = merge("", R"({"palette":"teal","pages":[{"name":"a","svg":"<A/>","memo":[1],"say":"あ"},{"name":"b","svg":"<B/>","say":"い"}]})");
    CHECK(base == R"({"palette":"teal","pages":[{"name":"a","svg":"<A/>","memo":[1],"say":"あ"},{"name":"b","svg":"<B/>","say":"い"}]})");
    CHECK(merge(base, R"({"palette":"plum","pages":[{"name":"a"},{"name":"c","svg":"<C/>","say":"う"},{"name":"b"}]})")
          == R"({"palette":"plum","pages":[{"name":"a","svg":"<A/>","memo":[1],"say":"あ"},{"name":"c","svg":"<C/>","say":"う"},{"name":"b","svg":"<B/>","say":"い"}]})");
    CHECK(merge(base, R"({"pages":[{"name":"b","say":"え"}]})") == R"({"pages":[{"name":"b","say":"え","svg":"<B/>"}]})");          // 書かなかったページは消える。話す文だけの直し
    CHECK(merge(base, R"({"pages":[{"name":"a","svg":"<D/>"}]})") == R"({"pages":[{"name":"a","svg":"<D/>","memo":[1],"say":"あ"}]})");
    CHECK(merge(base, R"({"pages":[{"svg":"<E/>","say":"お"}]})") == R"({"pages":[{"svg":"<E/>","say":"お"}]})");
    // 足したあとは、前に話したときと違うページだけを話す。ほかのページは印だけ
    char fresh[64];
    const auto told = [&](const std::string &heard, const std::string &all, int first, const char *say) {
        memcpy(old, heard.c_str(), heard.size() + 1), memcpy(js, all.c_str(), all.size() + 1);
        return deck_fresh(js_parse(js, all.size()), js_parse(old, heard.size()), '3', fresh, sizeof fresh) == first && strcmp(fresh, say) == 0;
    };
    CHECK(told("", base, 1, "\f3Aあ\f3Bい") && told(base, base, 0, ""));
    CHECK(told(base, merge(base, R"({"pages":[{"name":"a"},{"name":"c","svg":"<C/>","say":"う"},{"name":"b"}]})"), 2, "\f3A\f3Bう\f3C"));
    CHECK(told(base, merge(base, R"({"pages":[{"name":"b"},{"name":"a","svg":"<D/>"}]})"), 2, "\f3A\f3Bあ"));
    // 全部のページを 1 回で書く。svg のない新しいページは預からずに断り、名前を挙げる
    CHECK(merge("", "{\"pages\":[{\"name\":\"表紙\"}," + one + R"(,{"name":"z","say":"あとで"}]})").empty() && strstr(s_why, "表紙、z") && strstr(s_why, "1 回"));
    CHECK(merge(base, R"({"pages":[{"name":"a"},{"name":"z"}]})").empty() && strstr(s_why, "ある: z。"));
    CHECK(merge(base, R"({"pages":[{"name":"a"},{"name":"a"}]})").empty() && strstr(s_why, "2 回"));
    CHECK(merge(base, R"({"pages":[{"name":"a"}]})", 40).empty() && strstr(s_why, "長すぎる"));
    CHECK(merge(base, R"({"pages":[1]})").empty() && s_why[0]);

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
        const bool ok = doc_read(k, o, js_parse(buf, strlen(buf)), w, h, d, s_has_font ? &s_font : nullptr, pool, sizeof pool, s_text, s_why, sizeof s_why);
        for (const char *u = s_text; ok && (u = strstr(u, "url(#")); u++) CHECK(strstr(s_text, ("id=\"" + std::string(u + 5, strcspn(u + 5, ")")) + "\"").c_str()));   // 最後のページ。使うグラデーションは、必ず定義がある
        return ok;
    };
    auto turn_to = [&](int i) {
        d.svg.out_buf = (uint8_t *)k.page[i].ir, d.svg.out_len = k.page[i].ir_len;
        drawing_motion(k.page[i], d.motion);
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
        CHECK((!i || abs(bar - 800 * (i + 1) / k.pages) <= 1) && low == 0);   // 表紙は、帯の右も色の面
    }
    many = "";
    for (int i = 0; i < 45; i++) many += "## 章\n" + lots.substr((size_t)i * 30, 360) + "\n";
    CHECK(!doc(many, 320, 240) && strstr(s_why, "長すぎる") && k.pages == 0);
    CHECK(!doc(" \n", 800, 480) && s_why[0]);
    // 色: 章ごとに変わり、足りなければ初めに戻る。注意はいつも同じ色
    const char *const TONE[] = {"#9B6BFF", "#FFB7D5", "#3FA9E0", "#9CF5AE", "#FF6A55", "#9B6BFF"};
    std::string chapters;
    for (const char *tone : TONE) {
        chapters += "## 章\n---\n";
        CHECK(doc(chapters + "! 注意 | 文", 800, 480) && strstr(s_text, ("stroke=\"" + std::string(tone)).c_str()) && strstr(s_text, "#F0B030"));
    }
    // パレット: 名前を選ぶと、背景、役目の名前で書いた色、文書の色が替わる。知らない名前や、名前がないときは、初めのもの
    auto colors = [&](const char *palette, const char *svg) {
        static char buf[2048];
        snprintf(buf, sizeof buf, "{\"palette\":\"%s\",\"svg\":\"%s\"}", palette, svg);
        return drawing_read(d, js_parse(buf, strlen(buf)), s_has_font ? &s_font : nullptr, s_ir, sizeof s_ir, s_text, s_why, sizeof s_why);
    };
    const char *const ROLES = "<svg viewBox='0 0 100 100'><rect id='b' width='9' height='9' fill='var(--c1)' style='stroke:var(--c2, red)'/><path d='M0 0H9V9' fill='var(--fade)'/><text fill='var(--nope)'>var(--c3)</text></svg>";
    CHECK(colors("teal", ROLES) && strstr(s_text, "fill='#3FA9E0' style='stroke:#9CF5AE'") && strstr(s_text, "fill='url(#fade)'") && strstr(s_text, "fill='#F8F2FC'>var(--c3)<") && strstr(s_text, "fill=\"#0C1E2E\""));
    CHECK(colors("teal", "<svg><rect fill='url(#deep)'/></svg>") && strstr(s_text, "id=\"deep\"") && strstr(s_text, "id=\"fade\"") && strstr(s_text, "id=\"fade4\""));
    // Claude に渡す色の表（zc_json.c）は、本当の色と同じ
    std::ifstream table_file(std::string(__FILE__).substr(0, std::string(__FILE__).find_last_of("/\\") + 1) + "../../agent/components/zclaw/zc_json.c");
    const std::string table((std::istreambuf_iterator<char>(table_file)), {});
    for (const char *name : {"violet", "teal", "maroon", "plum", "navy"}) {
        CHECK(colors(name, "<svg><text>@ var(--bg)</text><g id='@: bg var(--bg), panel var(--panel), line var(--line), glow var(--glow), c1 var(--c1), c2 var(--c2), c3 var(--c3), c4 var(--c4), c5 var(--c5)@'/></svg>"));
        const std::string t = s_text, from = t.substr(t.find("id='@") + 5), row = name + from.substr(0, from.find('@'));
        CHECK(table.find('"' + row + "\\n\"") != std::string::npos);
    }
    CHECK(colors("なし", ROLES) && strstr(s_text, "fill='#9B6BFF'") && strstr(s_text, "fill=\"#1B1030\""));
    // 表紙だけのページは全面が、ほかのかたまりもあるページは上だけが、グラデーションになる
    CHECK(doc("# 題", 800, 480) && turn_to(0) && s_fb[800 * 20 + 10] != s_fb[800 * 20 + 790] && s_fb[800 * 470 + 10] == s_fb[800 * 470 + 790]);
    CHECK(doc("# 題 | 札 | 文\n% 1", 800, 480, R"([{"svg":"<svg viewBox='0 0 400 200'><text y='99' font-size='12'>字</text></svg>"}])") && k.pages == 2 && turn_to(0) && s_fb[800 * 470 + 10] != s_fb[800 * 470 + 790]);
    // 絵の窓: 絵は縮めて置かれ、動きの中心と動く先も合う。窓の外には出ない
    const std::string red_box = R"([{"svg":"<svg viewBox='0 0 100 100' width='9'><rect x='-50' y='40' width='70' height='20' fill='red'><animateTransform attributeName='transform' type='translate' additive='sum' from='0 0' to='50 0' dur='2s' repeatCount='indefinite'/></rect></svg>"}])";
    CHECK(doc("% 1 | 題 | 説明\n- 箇条\n", 800, 480, red_box) && k.pages == 1 && k.page[0].nodes == 1 && turn_to(0));
    const float zoom = sqrtf(reds() / 400.f);
    int left = 0;
    while (left < 800 * 480 && s_fb[left] != 0xF800) left++;
    CHECK(zoom > 2 && red(1, (int)(left % 800 + 40 * zoom), (int)(left / 800 + 10 * zoom)) && abs(reds() - (int)(45 * 20 * zoom * zoom)) < 80 * zoom);   // 窓の左にはみ出した 50 は、動いてくるまで見えない
    CHECK(doc("文だけ", 800, 480, red_box) && k.page[0].nodes == 1);             // 文に「% 番号」がなければ、最後に出す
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

    // 画面に送る形: 中に 0 が出ず、前後が 0。いちばん大きいパケットも入り、ほどくと元に戻る
    static uint8_t frame[kFrameMax], back[sizeof s_pkt];
    for (size_t i = 0; i < sizeof s_ir; i++) s_ir[i] = (uint8_t)(i % 1021 < 700 ? i | 1 : i);   // 0 のない長い並びと、0 のある所
    const size_t full = ir_packet_pack(s_pkt, sizeof s_pkt, IR_PKT_SCENE_FULL, 0, s_ir, sizeof s_ir);
    size_t size = frame_pack(s_pkt, full, frame, sizeof frame);
    CHECK(full == sizeof s_pkt && size && !frame[0] && !frame[size - 1] && !memchr(frame + 1, 0, size - 2));
    CHECK(ir_cobs_decode(frame + 1, size - 2, back, sizeof back) == full && !memcmp(back, s_pkt, full));
    CHECK(!frame_pack(s_pkt, full, frame, size - 1) && frame_pack(s_pkt, full, frame, size) == size);
    ir_packet_header_t h;
    const uint8_t *body;
    size = frame_command("{\"hit\":5}", frame, sizeof frame);
    CHECK(size && ir_packet_validate(back, ir_cobs_decode(frame + 1, size - 2, back, sizeof back), &h, &body));
    CHECK(h.pkt_type == kPktCommand && h.payload_len == 9 && !memcmp(body, "{\"hit\":5}", 9) && !svg_renderer_apply_packet(&r, back, sizeof h + 9));
    CHECK(!frame_command(std::string(kCommandMax, 'x').c_str(), frame, sizeof frame));
    static_assert(kSongHead + kSongPart <= kOtherMax, "曲の 1 つが入る");
    size = frame_other(kPktMusic, s_ir, kSongHead + kSongPart, frame, sizeof frame);
    CHECK(size && ir_packet_validate(back, ir_cobs_decode(frame + 1, size - 2, back, sizeof back), &h, &body) && h.pkt_type == kPktMusic && !memcmp(body, s_ir, kSongHead + kSongPart));
    CHECK(!frame_other(kPktMusic, s_ir, kOtherMax + 1, frame, sizeof frame));
    songs();
    groove();

    if (s_bad) return 1;
    puts("draw_test: ok");
    return 0;
}
