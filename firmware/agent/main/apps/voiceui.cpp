// 声の会話の画面（§15.1 apps/）。ホームの顔の上に重ねる、字幕のコメントと、会話の段の札
#include "apps/ui.h"
#include <stdint.h>
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_timer.h"

static constexpr uint16_t kKey = rgb565(0x232c3a), kTitle = rgb565(0x8fb8ff);   // ui.cpp と同じ色
static constexpr int kPad = 10;

static UiListen s_listen;
static char s_heard[160];
void ui_set_listen(UiListen stage) { s_listen = stage; }
void ui_set_heard(const char *kana) { snprintf(s_heard, sizeof s_heard, "「%s」", kana); }

// ---------- 字幕のコメント（docs/caption-design.md） ----------
// 句は PSRAM に写す（喋り終えたあとも、流れ切るまで出す）。t0 が 0 の句は、声がそこへ来るのを待っている
static constexpr int kComments = 24, kPhraseW = kScreenW - 2 * kPad, kBitsW = panel_x(kPhraseW) + 3;   // 絵の幅は液晶の画素
// 句ごとの絵（縁の 1 px を含む）。上位 4 ビットが白い字、下位 4 ビットが黒い縁の濃さ。句を作るときに一度だけ描き、毎回はこれを重ねる
EXT_RAM_BSS_ATTR static uint8_t s_cbits[kComments][kLineHP * kBitsW], s_tmp[kLineHP * kBitsW];
EXT_RAM_BSS_ATTR static char s_ctext[kComments][160], s_last[512], s_sent[512];   // コメントの句 / 今の文（受けたまま / 記号を除いた）
static struct {
    int64_t t0;
    float from;   // 句の頭が、文の何割目か（字の数で数える）
    int lane, w;
    bool on;
} s_com[kComments];
static int64_t s_now;

static int chars(const char *s, const char *end) {   // UTF-8 の字の数
    int n = 0;
    for (; s < end; s++) n += ((uint8_t)*s & 0xC0) != 0x80;
    return n;
}

// 新しい文を句に分けて、出すのを待つ。句が 1 行に入らなければ、その幅で切って次の句にする
static void split(const char *text) {
    strlcpy(s_last, text, sizeof s_last);
    char *o = s_sent, *end = s_sent + sizeof s_sent - 1;   // マークダウンの記号は出さず、改行は空白にする
    for (const char *p = text; *p && o < end; p++)
        if (*p != '*' && *p != '`' && *p != '#') *o++ = *p == '\n' ? ' ' : *p;
    *o = '\0';
    const char *stop = o;
    const int total = chars(s_sent, stop);
    for (const char *p = s_sent; *p;) {
        const char *e = p + ui_phrase_end(p), *row = text_row_end(p, kPhraseW);
        if (row > p && row < e) e = row;
        int i = 0;
        while (i < kComments && s_com[i].on) i++;
        if (i == kComments) return;   // 置き場がいっぱい（流れ切るのを待たずに、この先は出さない）
        const size_t n = std::min<size_t>(e - p, sizeof s_ctext[i] - 1);
        memcpy(s_ctext[i], p, n), s_ctext[i][n] = '\0';
        s_com[i] = {0, total ? (float)chars(s_sent, p) / total : 0, 0, text_width(s_ctext[i]), true};
        memset(s_tmp, 0, sizeof s_tmp);
        text_alpha(s_tmp, kBitsW, kLineHP, 1, s_ctext[i]);
        for (int k = 0; k < kLineHP * kBitsW; k++) {   // 縁は上下左右の字の濃さのいちばん濃いもの
            const int c = k % kBitsW, r = k / kBitsW;
            int o = std::max(c > 0 ? s_tmp[k - 1] : 0, c + 1 < kBitsW ? s_tmp[k + 1] : 0);
            o = std::max({o, r > 0 ? (int)s_tmp[k - kBitsW] : 0, r + 1 < kLineHP ? (int)s_tmp[k + kBitsW] : 0});
            s_cbits[i][k] = (uint8_t)(s_tmp[k] << 4 | o);
        }
        p = e;
    }
}

// 上の段から順に、最後のコメントとぶつからない段。どこもふさがっていれば、いちばん早く空く段（重なってもよい）
static int pick_lane(int w) {
    int best = 0;
    int64_t soonest = INT64_MAX;
    for (int l = 0; l < kLanes; l++) {
        int last = -1;
        for (int i = 0; i < kComments; i++)
            if (s_com[i].on && s_com[i].t0 && s_com[i].lane == l && (last < 0 || s_com[i].t0 > s_com[last].t0)) last = i;
        if (last < 0 || ui_lane_free(s_com[last].t0, s_com[last].w, s_now, w)) return l;
        if (s_com[last].t0 + kFlowUs < soonest) soonest = s_com[last].t0 + kFlowUs, best = l;
    }
    return best;
}

bool ui_set_caption(const char *text, float at, int64_t now_us) {
    static bool flowed;   // 前の 1 枚で流れていた
    s_now = now_us;
    for (auto &c : s_com)   // 流れ切ったもの
        if (c.on && c.t0 && ui_comment_x(now_us - c.t0, c.w) + c.w <= 0) c.on = false;
    if (!text[0]) {   // 喋っていない: 出していない句は捨てる（止められたとき）
        for (auto &c : s_com) c.on = c.on && c.t0;
        s_last[0] = '\0';
    } else if (strcmp(text, s_last) != 0) {   // 文が替わった。前の文の出していない句は、すぐ出す
        for (auto &c : s_com) c.from = c.on && !c.t0 ? 0 : c.from;
        split(text);
        at = 0;
    }
    bool flow = false;
    for (auto &c : s_com) {   // 声が句の頭まで来たら出す（声より 0.5 秒先）
        if (text[0] && c.on && !c.t0 && c.from <= at) c.lane = pick_lane(c.w), c.t0 = now_us;
        flow = flow || (c.on && c.t0);
    }
    const bool redraw = flow || flowed;
    flowed = flow;
    return redraw;
}

// 背景の箱なしで、白い字に黒い縁をつけて顔の上に重ねる
void voiceui_comments(const Band &b) {
    static constexpr uint16_t kWhite = rgb565(0xffffff), kBlack = rgb565(0x000000);
    for (int i = 0; i < kComments; i++) {
        if (!s_com[i].on || !s_com[i].t0) continue;
        // 液晶の画素で。絵は縁の 1 px だけ左から
        const int x = panel_x(ui_comment_x(s_now - s_com[i].t0, s_com[i].w)) - 1, y = panel_y(ui_comment_y(s_com[i].lane));
        if (y >= b.py0 + b.prows || y + kLineHP <= b.py0) continue;
        const uint8_t *bits = s_cbits[i];
        const int w = std::min(panel_x(s_com[i].w) + 3, kBitsW);   // 絵の 1 バイトは、下の 4 bit が縁（黒）、上の 4 bit が字（白）の濃さ
        panel_blend(b, x, y, w, kLineHP, kBlack, [&](int c, int r) { return bits[r * kBitsW + c] & 15; });
        panel_blend(b, x, y, w, kLineHP, kWhite, [&](int c, int r) { return bits[r * kBitsW + c] >> 4; });
    }
}

// ---------- 声の会話の段の札 ----------
static constexpr int kTagW = kScreenW - 3 * kPad;
// bottom の上の 1 行の札。幅は wide の字の幅で決める。1 行に入らない分は切る
static void draw_tag(const Band &b, int bottom, uint16_t color, char *line, char *wide) {
    const int top = bottom - kLineH - 6;
    if (b.y0 + b.rows <= top || b.y0 >= top + kLineH + 6) return;
    *(char *)text_row_end(wide, kTagW) = *(char *)text_row_end(line, kTagW) = '\0';
    fill_rect(b, 0, top, text_width(wide) + 2 * kPad, kLineH + 6, kKey);
    draw_text(b, kPad, top + 3, kScreenW, color, line);
}

// 声の会話の今の段を札に出す。点は 0.4 秒ごとに増えて、止まっていないことを見せる。喋っている間は字幕だけ
void voiceui_tag(const Band &b, const sc_world_t *w, int bottom) {
    const char *cue = w->mode == SC_VCHAT ? ui_voice_cue(w->voice.phase, s_listen) : nullptr;
    if (!cue) return;
    static const char *const kDots[] = {"", ".", "..", "..."};
    const char *heard = w->voice.phase == SC_VTHINKING ? s_heard : "";   // 考えている間は、聞き取ったかなを続ける
    char line[sizeof s_heard + 40], full[sizeof line];   // 札の幅は点 3 つのときで決め、点が増えても揺らさない
    snprintf(full, sizeof full, "%s...%s", cue, heard);
    snprintf(line, sizeof line, "%s%s%s", cue, kDots[esp_timer_get_time() / 400000 % 4], heard);
    draw_tag(b, bottom, kTitle, line, full);
}
