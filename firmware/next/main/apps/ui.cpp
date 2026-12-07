#include "apps/ui.h"
#include "apps/touch.h"
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "qrcode.h"

static const char *TAG = "ui";

// Telegram の準備の手順。docs/telegram-setup.html を本体の画面（320x240）の大きさに縮めたもの。
// ページ数は仕様の TG_GUIDE_PAGES と同じ。文面を変えたら、手順書のほうも合わせる。
// draw_text は日本語の禁則（行頭の「、」など）を知らないので、改行は 1 行 14 字ほどで手で入れる
struct TgGuidePage {
    const char *title;
    const char *body;
};
static const TgGuidePage kTgGuide[] = {
    {"Telegram の準備",
     "Telegram で話しかけるには、\n次の 2 つを用意します。\n・ボットのトークン\n・あなたの chat ID\nスマホと PC で 10 分ほどです。"},
    {"ボットを作る",
     "スマホの Telegram で\n@BotFather を開き、\n/newbot を送ります。"},
    {"名前を決める",
     "名前：表示される名前。\nあとで変えられます。\nユーザー名：英数字と _ で\n5〜32 文字、最後は bot。\nあとで変えられません。"},
    {"トークンをしまう",
     "届いた「123456:AA…」が\nトークンです。\nパスワードと同じに扱い、\n人に見せないこと。\n漏れたら /token で作り直す。"},
    {"ボットに話しかける",
     "自分のボットを開いて、\nStart を押してから\n何か 1 通送ります。\n先に話しかけないと、\nボットからは送れません。"},
    {"chat ID を調べる",
     "PC で次を開きます。\napi.telegram.org/bot\n<トークン>/getUpdates\n「chat」の「id」の数字が\nchat ID です。"},
    {"StackChan に入れる",
     "ここを長押しでホームへ、\nもう一度長押しで設定へ。\nトークンと chat ID を\n入れて、再起動します。\n返事をするのは、\nこの chat ID だけです。"},
};
static_assert(sizeof(kTgGuide) / sizeof(kTgGuide[0]) == SC_TG_GUIDE_PAGES, "ページ数は仕様と同じ");

static constexpr uint16_t kBg = rgb565(0x10151d), kTitle = rgb565(0x8fb8ff), kDim = rgb565(0x8a94a6), kText = rgb565(0xe6ebf2);
static constexpr int kPad = 10;

static const char *s_title = "", *s_body = "", *s_hint = "";
static char s_page[26];   // "%d / %d" が入る長さ
static int s_shown_guide = -2;           // 今出している手順のページ（-1 は手順を出していない）
static sc_screen_t s_shown_screen = SC_POWEROFF;
static sc_onboard_t s_shown_onboard = SC_OFORM;
static bool s_shown_sentry = false;
// 見張りの間だけ出す、本体のページの QR コード。1 行が 1 つの数で、ビット x が左から x 番目のマス
static uint32_t s_qr[32];
static int s_qr_n;   // 1 辺のマスの数。0 は QR コードがない

void ui_set_url(const char *url) {
    s_qr_n = 0;
    s_shown_screen = SC_POWEROFF;   // 次の ui_show で描き直す
    if (!url[0]) return;
    esp_qrcode_config_t cfg = {};
    cfg.display_func = [](esp_qrcode_handle_t qr) {
        s_qr_n = esp_qrcode_get_size(qr);
        for (int y = 0; y < s_qr_n; y++) {
            s_qr[y] = 0;
            for (int x = 0; x < s_qr_n; x++)
                if (esp_qrcode_get_module(qr, x, y)) s_qr[y] |= 1u << x;
        }
    };
    cfg.max_qrcode_version = 3;   // 29 × 29 マスまで。IPv4 の URL（最長 23 字）は入る
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    if (esp_qrcode_generate(&cfg, url) != ESP_OK) ESP_LOGE(TAG, "QR コードを作れない");
}

static void draw_qr(const Band &b) {
    static constexpr int kTop = 40, kBox = kScreenH - kTop;
    const int cell = kBox / (s_qr_n + 8), side = cell * (s_qr_n + 8);   // 読み取りに要る 4 マスの白い余白を、四方に付ける
    const int left = (kScreenW - side) / 2, top = kTop + (kBox - side) / 2;
    fill_rect(b, left, top, side, side, 0xFFFF);
    for (int y = 0; y < s_qr_n; y++)
        for (int x = 0; x < s_qr_n; x++)
            if (s_qr[y] >> x & 1) fill_rect(b, left + (x + 4) * cell, top + (y + 4) * cell, cell, cell, 0);
}

// ---------- 設定画面とキーボード ----------
static const struct { const char *name; bool secret; } kItems[] = {   // 並びは net.cpp の kConfigKeys と同じ
    {"Wi-Fi の名前", false}, {"Wi-Fi の鍵", true}, {"Bot トークン", true},
    {"chat ID", false}, {"Tailscale の鍵", true}, {"Claude の鍵", true},
};
static_assert(sizeof(kItems) / sizeof(kItems[0]) == SC_SETTING_ITEMS, "項目の数は仕様と同じ");
static constexpr uint16_t kKey = rgb565(0x232c3a), kLit = rgb565(0x2f6fdb), kArmed = rgb565(0xa8562a), kHint = rgb565(0xc4cede), kMark = rgb565(0x5a6475);
static constexpr int kFieldY = 32;

static const sc_world_t *s_w;
static ItemState s_item[SC_SETTING_ITEMS];
static char s_last[5];                             // カーソルの前の 1 字（秘密の項目だけ）
static int32_t s_last_len, s_last_cur, s_reveal = -1;   // s_reveal: 今見せている字
static int64_t s_reveal_until;

void ui_set_item(int item, ItemState state) {
    s_item[item] = state;
    s_shown_screen = SC_POWEROFF;   // 次の ui_show で描き直す
}

static bool masked() { return s_w->kbd == SC_KSETTING && kItems[s_w->kbd_item].secret; }

bool ui_tick() {
    static int64_t next;
    if (s_w->log != SC_LOFF && logview_stale() && esp_timer_get_time() >= next) {   // 行が続けて来ても、描き直すのは 0.5 秒に 1 回
        next = esp_timer_get_time() + 500 * 1000;
        logview_load(s_w);
        return true;
    }
    if (s_reveal < 0 || esp_timer_get_time() < s_reveal_until) return false;
    s_reveal = -1;
    return true;
}

// 打った・大文字にしたときだけ、その 1 字を 1 秒見せる
static void update_reveal() {
    const sc_kb_t &kb = s_w->kb;
    if (!masked()) { memset(s_last, 0, sizeof s_last); s_last_len = s_last_cur = 0; s_reveal = -1; return; }
    char c[5] = "";
    if (kb.cur > 0) {
        int32_t o = 0;
        for (int32_t i = 1; i < kb.cur; i++) o += sc_kb_utf8_len(kb.text[o]);
        memcpy(c, kb.text + o, sc_kb_utf8_len(kb.text[o]));
    }
    bool same = kb.text_len == s_last_len && kb.cur == s_last_cur;
    if (kb.text_len > s_last_len || (same && strcmp(c, s_last) != 0)) {
        s_reveal = kb.cur - 1;
        s_reveal_until = esp_timer_get_time() + 1000 * 1000;
    } else if (!same) s_reveal = -1;
    memcpy(s_last, c, sizeof c);
    s_last_len = kb.text_len;
    s_last_cur = kb.cur;
}

// 打った字を x から描き、カーソルの位置を返す。b が nullptr なら、描かずに位置だけ
static int draw_field(const Band *b, const sc_kb_t &kb, int x, int y, int right) {
    int32_t from, to;
    sc_kb_selection(&kb, &from, &to);
    const char *pre = kb.conv ? kb.cand : kb.pre;
    int cursor = x;
    for (int32_t i = 0, o = 0;; i++) {
        if (i == kb.cur) {
            if (b) draw_text(*b, x, y, 8 * kScreenW, kTitle, pre);
            x += text_width(pre);
            cursor = x;
            if (b && s_w->kbd != SC_KOFF) fill_rect(*b, x, y, 2, kLineH, kTitle);
        }
        if (i == kb.text_len) return cursor;
        char c[5] = {};
        memcpy(c, kb.text + o, sc_kb_utf8_len(kb.text[o]));
        o += sc_kb_utf8_len(kb.text[o]);
        const char *shown = masked() && i != s_reveal ? "●" : c;
        int w = text_width(shown);
        if (b && i >= from && i < to) fill_rect(*b, x, y, w, kLineH, kArmed);
        if (b && x > -w && x < right) draw_text(*b, x, y, kScreenW, kText, shown);
        x += w;
    }
}

// 打った字を、カーソルが left と right の間に見えるように描く
static void draw_line(const Band &b, const sc_kb_t &kb, int y, int left, int right) {
    const int cursor = draw_field(nullptr, kb, left, y, right);
    draw_field(&b, kb, cursor < right - kPad ? left : right + left - kPad - cursor, y, right);
}

// ---------- 返事の吹き出し（顔の下。1 ページ 2 行。ui.h の kWindowRows） ----------
static constexpr int kBubbleRows = kWindowRows, kBubbleTop = kWindowTop, kBubbleW = kScreenW - 48;
static constexpr size_t kReplyBytes = 64 * 1024;   // Claude の返事全体の上限（brain.cpp の kReplyMax）と同じ
static char *s_reply;        // 最初の返事のときに 1 回だけ確保して、使い回す
static int s_pages;
static int32_t s_bubble;     // s_from が指しているページ（まだ読んでいないページ数で数える）
static const char *s_from, *s_to;

static const char *page_end(const char *p) {
    for (int i = 0; i < kBubbleRows; i++) p = text_row_end(p, kBubbleW);
    return p;
}

int ui_set_reply(const char *text) {
    if (!s_reply) s_reply = (char *)heap_caps_malloc_prefer(kReplyBytes, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (!s_reply) { ESP_LOGE(TAG, "メモリが足りず、返事を出せない"); return 0; }
    strlcpy(s_reply, text, kReplyBytes);
    s_pages = 0;
    for (const char *p = s_reply; *p && s_pages < SC_BUBBLE_MAX; s_pages++) p = page_end(p);
    s_bubble = -1;   // ページの位置を求め直す
    return s_pages;
}

static void find_page() {
    if (!s_reply || s_w->bubble == s_bubble) return;
    s_bubble = s_w->bubble;
    s_from = s_reply;
    for (int i = s_pages - s_bubble; i > 0; i--) s_from = page_end(s_from);
    s_to = page_end(s_from);
}

static void draw_bubble(const Band &b) {
    fill_rect(b, 0, kBubbleTop, kScreenW, kScreenH - kBubbleTop, kKey);
    if (s_reply) draw_text(b, kPad, kBubbleTop + 7, kBubbleW, kText, s_from, s_to);
    draw_text(b, kScreenW - 28, kScreenH - 7 - kLineH, kScreenW, kTitle, s_w->bubble > 1 ? "▼" : "×");
}

void ui_home(const Band &b) {
    const bool window = s_w->mode == SC_VCHAT && s_w->bubble > 0 && s_w->voice.phase != SC_VSPEAKING;   // 話し終えたら、下に返事の窓
    voiceui_comments(b);   // 字幕は流れ切るまで。窓と札はその上
    if (window) draw_bubble(b);
    voiceui_tag(b, s_w, window ? kBubbleTop : kScreenH);
    if (s_w->mode != SC_IDLE) return;
    draw_text(b, kScreenW - kPad - text_width(">_"), 4, kScreenW, kMark, ">_");
    if (s_w->bubble > 0) return draw_bubble(b);
    if (!s_w->field || b.y0 + b.rows <= kFieldTop) return;
    const sc_kb_t &kb = s_w->draft;
    const int y = kFieldTop + (kScreenH - kFieldTop - kLineH) / 2, right = kScreenW - 2 * kPad;
    fill_rect(b, 0, kFieldTop, kScreenW, kScreenH - kFieldTop, kKey);
    if (kb.text_len + kb.pre_len == 0) draw_text(b, 2 * kPad, y, kScreenW, kHint, "ここをタップして入力");
    else draw_line(b, kb, y, 2 * kPad, right);
}

static void draw_center(const Band &b, int x, int y, int w, uint16_t color, const char *s) {
    draw_text(b, x + (w - text_width(s)) / 2, y, kScreenW, color, s);
}

static void draw_key(const Band &b, int cell) {
    const sc_kb_t &kb = s_w->kb;
    const int x = cell % 4 * kKeyW, y = kKeyTop + cell / 4 * kKeyH;
    if (y >= b.y0 + b.rows || y + kKeyH <= b.y0) return;
    const bool pressed = kb.press.kind != SC_PNONE && kb.press.cell == cell;
    const int lit = sc_kb_lit_cell(&kb), inner = sc_kb_lit_inner(&kb);
    const bool armed = pressed && kb.press.kind == SC_PHOLD && kb.press.phase == SC_ARMED;
    const char *label = sc_kb_shown(&kb, cell);
    fill_rect(b, x + 1, y + 1, kKeyW - 2, kKeyH - 2, armed ? kArmed : cell == lit || (pressed && lit < 0 && inner < 0) ? kLit : kKey);
    if (strcmp(label, "\xE2\x8C\xAB") == 0) label = "BS";   // ⌫ はフォントにない
    draw_center(b, x, y + (kKeyH - kLineH) / 2, kKeyW, kText, label);
    for (int d = SC_DL; d <= SC_DD; d++) {   // 行き先の字を、その向きの端に小さく
        const char *h = pressed ? sc_kb_inner(&kb, (sc_dir_t)d) : sc_kb_hint(&kb, cell, (sc_dir_t)d);
        if (!h[0]) continue;
        const int w = text_width(h) / 2, hx = d == SC_DL ? x + 6 : d == SC_DR ? x + kKeyW - 6 - w : x + (kKeyW - w) / 2;
        const int hy = d == SC_DU ? y + 1 : d == SC_DD ? y + kKeyH - 1 - kLineH / 2 : y + (kKeyH - kLineH / 2) / 2;
        draw_half(b, hx, hy, pressed && d == inner ? kTitle : kHint, h);
    }
}

static void draw_keyboard(const Band &b) {
    if (b.y0 < kKeyTop) {
        char len[32];
        const sc_kb_t &kb = s_w->kb;
        const bool setting = s_w->kbd == SC_KSETTING;
        if (kb.conv) snprintf(len, sizeof len, "候補 %d/%d", (int)kb.sel + 1, (int)kb.cand_n);
        else if (kb.okuri > 0) snprintf(len, sizeof len, "送りがなを打つ");
        else snprintf(len, sizeof len, "%d 字", (int)kb.text_len);
        draw_text(b, kPad, 4, kScreenW, kDim, setting ? kItems[s_w->kbd_item].name : "頼みごと");
        draw_text(b, kCloseX - kPad - text_width(len), 4, kScreenW, kDim, len);
        draw_line(b, kb, kFieldY, kPad, kCloseX - kPad);
        fill_rect(b, kCloseX, 0, kScreenW - kCloseX, kKeyTop, kKey);
        draw_center(b, kCloseX, (kKeyTop - kLineH) / 2, kScreenW - kCloseX, kText, "▽");
    }
    for (int cell = 0; cell < SC_KB_CELLS; cell++) draw_key(b, cell);
}

static void draw_settings(const Band &b) {
    static const char *STATE[] = {"未設定", "設定済み", "再起動で反映", "保存できません"};
    for (int i = 0; i < SC_SETTING_ITEMS; i++) {
        const int x = i % 2 * kItemW, y = i / 2 * kItemH;
        fill_rect(b, x + 1, y + 1, kItemW - 2, kItemH - 2, kKey);
        draw_center(b, x, y + 5, kItemW, kText, kItems[i].name);
        draw_center(b, x, y + 31, kItemW, s_item[i] == ITEM_FAILED ? kArmed : s_item[i] == ITEM_SAVED ? kTitle : kDim, STATE[s_item[i]]);
    }
    // 下の段。真ん中の 2 つは、名前の下に今の選択を出す。音声は AI プロバイダー（本体で聞いて喋るか、Realtime か）
    const char *LABEL[] = {"戻る", "服装", "音声", "再起動"};
    const char *NOW[] = {nullptr, s_w->outfit == SC_HACKER ? "ハッカー" : "普段", s_w->provider == SC_PREALTIME ? "クラウド" : "本体", nullptr};
    for (int i = 0; i < 4; i++) {
        const int x = kButtonX[i], w = kButtonX[i + 1] - x;
        fill_rect(b, x + 1, kItemBottom + 1, w - 2, kScreenH - kItemBottom - 2, NOW[i] ? kKey : kLit);
        draw_center(b, x, kItemBottom + (NOW[i] ? 1 : 14), w, kText, LABEL[i]);
        if (NOW[i]) draw_center(b, x, kItemBottom + 27, w, kTitle, NOW[i]);
    }
}

void ui_band(const Band &b) {
    fill_rect(b, 0, 0, kScreenW, kScreenH, kBg);
    if (s_w->kbd != SC_KOFF) return draw_keyboard(b);
    if (s_w->log != SC_LOFF) return logview_band(b);
    if (s_w->screen == SC_SETTINGS) return draw_settings(b);
    draw_text(b, kPad, kPad, kScreenW - 2 * kPad, kTitle, s_title);
    draw_text(b, kScreenW - kPad - text_width(s_page), kPad, kScreenW, kDim, s_page);
    draw_text(b, kPad, kPad + 34, kScreenW - 2 * kPad, kText, s_body);
    draw_text(b, (kScreenW - text_width(s_hint)) / 2, kScreenH - kPad - kLineH, kScreenW, kDim, s_hint);
    if (s_shown_sentry && s_qr_n) draw_qr(b);
}

static void show_text(const char *title, const char *body) {
    s_title = title;
    s_body = body;
    s_page[0] = '\0';
    s_hint = "";
}

static void show_screen(const sc_world_t *w) {
    switch (w->screen) {
    case SC_BOOT: show_text("StackChan", "起動しています…"); break;
    case SC_ONBOARDING:
        if (w->onboard == SC_OTRYING) show_text("初期設定", "確認しています…");
        else if (w->onboard == SC_OFAILED) show_text("初期設定", "つながりませんでした。\n設定ページで入力し直してください。");
        break;
    case SC_AVATAR:   // セントリーモードのほかは、main が 3D の顔を描く
        if (w->mode == SC_SENTRY) show_text("セントリーモード", "");   // 下に本体のページの QR コード
        else show_text("StackChan", "");
        break;
    case SC_SETTINGS: break;   // draw_settings が描く
    case SC_UPDATING: show_text("更新", "更新しています…\n電源を切らないでください。"); break;
    case SC_SAFEMODE: show_text("セーフモード", "起動に何度も失敗しました。\n画面をタッチすると、もう一度起動します。"); break;
    case SC_POWEROFF: show_text("", ""); break;
    }
}

static void show_guide(int page) {
    const TgGuidePage &p = kTgGuide[page];
    s_title = p.title;
    s_body = p.body;
    snprintf(s_page, sizeof s_page, "%d / %d", page + 1, SC_TG_GUIDE_PAGES);
    s_hint = page == 0 ? "右をタッチで次へ" : page == SC_TG_GUIDE_PAGES - 1 ? "左をタッチで前へ"
                                                                                       : "左で前へ ／ 右で次へ";
}

bool ui_show(const sc_world_t *w) {
    static bool typing = false;
    static int chosen;
    const bool was_typing = typing;
    s_w = w;
    typing = w->kbd != SC_KOFF;
    update_reveal();
    find_page();
    if (w->log != SC_LOFF) logview_load(w);
    bool form = w->screen == SC_ONBOARDING && w->onboard == SC_OFORM;
    int guide = form ? (int)w->guide : -1;
    bool sentry = w->mode == SC_SENTRY;
    const bool worn = w->screen == SC_SETTINGS && w->outfit * 2 + w->provider != chosen;   // 設定画面の、今の服か音声の名前が変わる
    chosen = w->outfit * 2 + w->provider;
    if (w->log == SC_LOFF && !typing && !was_typing && !worn && guide == s_shown_guide && w->screen == s_shown_screen && w->onboard == s_shown_onboard && sentry == s_shown_sentry)
        return false;
    if (form) show_guide(guide);
    else show_screen(w);
    if (guide != s_shown_guide) {
        if (form) ESP_LOGI(TAG, "guide=%d", guide);
        else ESP_LOGI(TAG, "guide=none");
    }
    s_shown_guide = guide;
    s_shown_screen = w->screen;
    s_shown_onboard = w->onboard;
    s_shown_sentry = sentry;
    return true;
}
