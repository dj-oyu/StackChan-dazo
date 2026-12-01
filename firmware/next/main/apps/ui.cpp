#include "apps/ui.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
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
     "設定ページに、トークンと\nchat ID を入れて送信します。\n返事をするのは、\nこの chat ID だけです。"},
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

void ui_band(const Band &b) {
    fill_rect(b, 0, 0, kScreenW, kScreenH, kBg);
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
    case SC_SETTINGS: show_text("設定", ""); break;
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
    bool form = w->screen == SC_ONBOARDING && w->onboard == SC_OFORM;
    int guide = form ? (int)w->guide : -1;
    bool sentry = w->mode == SC_SENTRY;
    if (guide == s_shown_guide && w->screen == s_shown_screen && w->onboard == s_shown_onboard && sentry == s_shown_sentry)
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
