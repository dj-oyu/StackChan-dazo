// ホームで顔の上に重ねる物（入力欄・吹き出し・札）が変わったら、画面の全部を描き直すか（agent/main/apps/ui.cpp）。
// 待機の間は、顔の動いた行だけを描き直す（main.cpp の draw_tick）。ui_show が変わったと答えないと、重ねた物は途中までしか出ない
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "apps/ui.h"
#include "esp_heap_caps.h"

static int s_failed, s_checked;
static std::string s_drawn;   // ui_home が描いた物の並び。画素の代わりに比べる
static void note(const char *what, int x, int y, int w, int h, const char *s, size_t n) {
    char at[64];
    snprintf(at, sizeof at, "%s %d %d %d %d ", what, x, y, w, h);
    s_drawn += at + std::string(s, n) + "\n";
}

// ui.cpp が使う、描く側と ESP-IDF の代わり
void fill_rect(const Band &, int x, int y, int w, int h, uint16_t c) { note("fill", x, y, w, h + c, "", 0); }
void draw_text(const Band &, int x, int y, int w, uint16_t c, const char *s, const char *end) { note("text", x, y, w, c, s, end ? end - s : strlen(s)); }
void draw_half(const Band &, int x, int y, uint16_t c, const char *s) { note("half", x, y, 0, c, s, strlen(s)); }
int text_width(const char *s) { return (int)strlen(s) * 7; }
const char *text_row_end(const char *s, int w) { const size_t n = strlen(s), row = w / 7; return s + (n < row ? n : row); }
void voiceui_comments(const Band &) {}
void voiceui_tag(const Band &, const sc_world_t *w, int bottom) { if (w->mode == SC_VCHAT) note("tag", 0, bottom, 0, 0, "", 0); }
void logview_load(const sc_world_t *) {}
bool logview_stale() { return false; }
void logview_band(const Band &) {}
void *heap_caps_malloc_prefer(size_t size, size_t, ...) { return malloc(size); }

static sc_world_t w;
static std::string s_before;

// main.cpp の show() と同じ順に呼び、重ねた物が変わったのに ui_show が false なら失敗
static void shown(const char *what) {
    const bool all = ui_show(&w);
    s_drawn.clear();
    if (w.screen == SC_AVATAR && w.kbd == SC_KOFF && w.log == SC_LOFF && !w.asleep) ui_home(band_at(nullptr, 0, kPanelH));
    if (s_drawn != s_before && !all) { printf("FAIL %s: 重ねた物が変わったのに、全部を描き直さない\n", what); s_failed++; }
    s_before = s_drawn;
    s_checked++;
}
static void post(const char *what, sc_event_kind_t k, int arg = 0) {
    sc_event_t e = {};
    e.kind = k;
    e.arg = arg;
    if (sc_apply(&w, &e) != SC_OK) { printf("FAIL %s: イベントが起きない\n", what); s_failed++; }
    shown(what);
}

int main() {
    sc_init(&w, true, SC_BARE, SC_PTEXT);
    shown("起動");
    post("ホーム", SC_EV_BOOT_DONE);
    post("入力欄を出す", SC_EV_TOUCH);
    post("入力欄を消す", SC_EV_KBD_CANCEL);
    post("入力欄をもう一度出す", SC_EV_TOUCH);
    post("キーボードを開く", SC_EV_KBD_ASK);
    post("キーボードを閉じる", SC_EV_KBD_CANCEL);
    post("入力欄を消す", SC_EV_KBD_CANCEL);

    std::string reply;
    for (int i = 0; i < 40; i++) reply += "reply " + std::to_string(i) + " ";
    w.bubble = ui_set_reply(reply.c_str());
    if (w.bubble < 3) { printf("FAIL 返事が %d ページ\n", (int)w.bubble); s_failed++; }
    shown("吹き出しを出す");
    reply[0] = 'R';
    w.bubble = ui_set_reply(reply.c_str());
    shown("同じページ数の、別の返事");
    while (w.bubble > 0) post("吹き出しをめくる・閉じる", SC_EV_TOUCH);
    w.bubble = ui_set_reply(reply.c_str());
    shown("吹き出しをもう一度出す");
    post("吹き出しが時間で消える", SC_EV_BUBBLE_EXPIRE);

    w.mode = SC_VCHAT, w.voice.phase = SC_VLISTENING;
    shown("声の会話を始める");
    w.mode = SC_IDLE, w.voice.phase = SC_VIDLE;
    shown("声の会話を終える");

    if (ui_show(&w)) { printf("FAIL 何も変わらないのに、全部を描き直す\n"); s_failed++; }
    printf("ui_test: %d 回、%d 個の失敗\n", s_checked, s_failed);
    return s_failed != 0;
}
