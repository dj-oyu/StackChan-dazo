// ログ画面。上の段にボタン、下に折り返した行を 7 つ。いちばん新しい行が、いちばん下
#include "esp_attr.h"
#include "apps/log.h"
#include "apps/touch.h"
#include "apps/ui.h"

static constexpr int kRows = 7, kPad = 6, kTextW = kScreenW - 2 * kPad, kRowsTop = kScreenH - kRows * kLineH;
static constexpr int kWraps = 24;   // 1 行（kLogLine バイト）を折り返した数より多い

EXT_RAM_BSS_ATTR static char s_text[kRows + 1][kLogLine];   // 見えている行の写し（描いている途中で消えないように）
static struct { const char *from, *to; char level; } s_row[kRows];
static const sc_world_t *s_w;
static uint32_t s_end;   // 見ている範囲の終わり。さかのぼっている間は動かさないので、新しい行が来てもずれない
static bool s_more;      // もっと古い行があるか

void logview_load(const sc_world_t *w) {
    s_w = w;
    const bool all = w->log == SC_LALL;
    if (w->log_back == 0) s_end = log_count(all);
    for (auto &r : s_row) r = {nullptr, nullptr, 'I'};
    s_more = false;
    int skip = w->log_back * kRows, n = kRows, slot = 0;
    for (uint32_t i = s_end; i-- > 0 && !s_more;) {
        char *text = s_text[slot];
        if (!log_get(all, i, text)) break;
        const char *from[kWraps + 1];
        int k = 0;
        for (const char *p = text + 1; *p && k < kWraps;) {
            from[k++] = p;
            p = text_row_end(p, kTextW);
            from[k] = p;
        }
        bool used = false;
        while (k-- > 0) {
            if (skip > 0) { skip--; continue; }
            if (n == 0) { s_more = true; break; }
            s_row[--n] = {from[k], from[k + 1], text[0]};
            used = true;
        }
        slot += used;
    }
}

bool logview_stale() { return s_w->log_back == 0 && log_count(s_w->log == SC_LALL) != s_end; }
bool logview_more() { return s_more; }

void logview_band(const Band &b) {
    const char *label[] = {"戻る", s_w->log == SC_LALL ? "要点へ" : "全部へ", "▲", "▼"};
    for (int i = 0; i < 4; i++) {
        const bool on = i < 2 || (i == 2 ? s_more : s_w->log_back > 0);
        fill_rect(b, i * kKeyW + 1, 1, kKeyW - 2, kLogTop - 2, rgb565(0x232c3a));
        draw_text(b, i * kKeyW + (kKeyW - text_width(label[i])) / 2, (kLogTop - kLineH) / 2, kScreenW,
                  on ? rgb565(0xe6ebf2) : rgb565(0x4a5466), label[i]);
    }
    for (int i = 0; i < kRows; i++) {
        const auto &r = s_row[i];
        const uint16_t color = r.level == 'E' ? rgb565(0xff8a7a) : r.level == 'W' ? rgb565(0xf2c14e) : rgb565(0xe6ebf2);
        if (r.from) draw_text(b, kPad, kRowsTop + i * kLineH, kTextW, color, r.from, r.to);
    }
}
