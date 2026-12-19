// 指の動きからイベントを決める処理（agent/main/apps/touch.cpp）のテスト。sc_core と合わせて動かす
#include <stdio.h>
#include <string.h>
#include "apps/touch.h"
#include "apps/ui.h"

static int s_failed;
#define CHECK(c) \
    do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); s_failed++; } } while (0)

static sc_world_t w;
static int64_t s_t;
static int s_events;   // 起きたイベントの数
static sc_event_kind_t s_last;

static void feed(bool down, int x, int y, int ms = 10) {
    s_t += ms * 1000;
    sc_event_t e;
    if (!touch_event(&w, down, x, y, s_t, &e)) return;
    CHECK(sc_apply(&w, &e) == SC_OK);
    s_events++;
    s_last = e.kind;
}
static void post(sc_event_kind_t k, int arg = 0) {
    sc_event_t e = {};
    e.kind = k;
    e.arg = arg;
    CHECK(sc_apply(&w, &e) == SC_OK);
}
static void tap(int x, int y) { feed(true, x, y); feed(true, x + 3, y - 3, 60); feed(false, 0, 0); }
static void start(bool configured = true) {
    feed(false, 0, 0);
    sc_init(&w, configured, SC_BARE, SC_PTEXT);
    post(SC_EV_BOOT_DONE);
    s_events = 0;
}
static void start_typing(int item = 5) {
    start();
    post(SC_EV_SETTINGS_OPEN);
    post(SC_EV_KBD_SETTING, item);
}
static int cx(int cell) { return cell % 4 * kKeyW + kKeyW / 2; }
static int cy(int cell) { return kKeyTop + cell / 4 * kKeyH + kKeyH / 2; }
static void flick(int cell, sc_dir_t d) {
    static const int DX[] = {0, -1, 0, 1, 0}, DY[] = {0, 0, -1, 0, 1};
    feed(true, cx(cell), cy(cell));
    if (d != SC_DC) feed(true, cx(cell) + DX[d] * 25 + 4, cy(cell) + DY[d] * 25 + 4, 30);
    feed(false, 0, 0);
}
// 1 字を打つ。今のモードになければ、モードと大文字のキーも使う
static bool type(char c) {
    char low[2] = {c >= 'A' && c <= 'Z' ? (char)(c + 32) : c, 0};
    for (int layer = 0; layer < 3; layer++) {
        for (int cell = 0; cell < SC_KB_CELLS; cell++)
            for (int d = SC_DC; d <= SC_DD; d++) {
                const char *s = d == SC_DC ? sc_kb_shown(&w.kb, cell) : sc_kb_hint(&w.kb, cell, (sc_dir_t)d);
                if (w.kb.mode == SC_MKANA || (w.kb.mode == SC_MDIGIT && cell == 15) || strcmp(s, low) != 0) continue;
                flick(cell, (sc_dir_t)d);
                if (low[0] != c) flick(12, SC_DC);
                return true;
            }
        flick(15, SC_DC);
    }
    return false;
}

int main() {
    // タップ・フリック。少しずれただけでは向きを変えない。中央に戻せば中央の字
    start_typing();
    tap(cx(1), cy(1));
    CHECK(!strcmp(w.kb.text, "a"));
    flick(1, SC_DL);
    CHECK(!strcmp(w.kb.text, "ab"));
    feed(true, cx(1), cy(1));
    feed(true, cx(1) - 30, cy(1));
    CHECK(w.kb.press.dir == SC_DL);
    feed(true, cx(1) - 5, cy(1));
    feed(false, 0, 0);
    CHECK(!strcmp(w.kb.text, "aba"));
    flick(0, SC_DU);
    flick(0, SC_DD);
    CHECK(!strcmp(w.kb.text, "aba/_"));
    tap(cx(3), cy(3));
    CHECK(!strcmp(w.kb.text, "aba/"));

    // 空白の長押しでカーソル、⌫ の長押しで選んで消す。長押しした所から数える
    feed(true, cx(7), cy(7));
    feed(true, cx(7) + 6, cy(7), 300);
    CHECK(w.kb.press.phase == SC_GROWING);
    feed(true, cx(7) + 6, cy(7), 200);
    CHECK(w.kb.press.phase == SC_ARMED && w.kb.cur == 4);
    feed(true, cx(7) + 6 - 25, cy(7));
    CHECK(w.kb.cur == 2);
    int before = s_events;
    feed(true, cx(7) + 6 - 25, cy(7));
    CHECK(s_events == before);   // 同じ所なら何も起こさない
    feed(false, 0, 0);
    CHECK(!strcmp(w.kb.text, "aba/") && w.kb.cur == 2);
    feed(true, cx(3), cy(3));
    feed(true, cx(3), cy(3), 500);
    feed(true, cx(3) - 13, cy(3));
    feed(false, 0, 0);
    CHECK(!strcmp(w.kb.text, "aa/") && w.kb.cur == 1);

    // ▽（閉じる）は、同じ所で離したときだけ
    feed(true, 300, 20);
    feed(true, 100, 20);
    feed(false, 0, 0);
    CHECK(w.kbd == SC_KSETTING);
    tap(300, 20);
    CHECK(w.kbd == SC_KOFF && w.n.saves == 0);

    // 長い鍵（108 字。試験用の字）を、指だけで打って決める
    char key[109] = "sk-ant-api03-";
    static const char MIX[] = "aZ09_b-QxY7m";
    for (int i = (int)strlen(key); i < 108; i++) key[i] = MIX[i % 12];
    start();
    feed(true, 160, 120);
    feed(true, 160, 120, 1100);
    CHECK(w.screen == SC_SETTINGS);
    feed(true, 160, 120, 1100);
    feed(false, 0, 0);
    CHECK(w.kbd == SC_KOFF && s_events == 1);   // 長押しの指を離しても、項目は選ばない
    feed(true, 240, 150);
    CHECK(w.kbd == SC_KOFF);   // 離したときに開く
    feed(false, 0, 0);
    CHECK(w.kbd == SC_KSETTING && w.kbd_item == 5 && w.kb.press.kind == SC_PNONE);
    for (const char *p = key; *p; p++) CHECK(type(*p));
    CHECK(!strcmp(w.kb.text, key));
    tap(cx(11), cy(11));
    CHECK(w.kbd == SC_KOFF && w.n.saves == 1 && w.kbd_item == 5);

    // 設定画面: 指をすべらせたら選ばない。「戻る」「再起動」
    feed(true, 20, 20);
    feed(true, 20, 100);
    feed(false, 0, 0);
    CHECK(w.kbd == SC_KOFF);
    tap(20, 100);
    CHECK(w.kbd == SC_KSETTING && w.kbd_item == 2);
    tap(300, 20);
    // 下の段は「戻る」「服装」「音声」「カメラ」「再起動」。服装・音声（AI プロバイダー）・カメラは押すたびに替わる。となりのボタンへすべらせたら何もしない
    tap(100, 220);
    CHECK(w.screen == SC_SETTINGS && w.outfit == SC_HACKER);
    tap(62, 230);
    tap(110, 190);
    CHECK(w.outfit == SC_HACKER && w.kbd == SC_KOFF);
    feed(true, 100, 220);
    feed(true, 200, 220);
    feed(false, 0, 0);
    CHECK(w.screen == SC_SETTINGS && w.outfit == SC_HACKER && w.provider == SC_PTEXT);
    tap(152, 220);
    CHECK(w.provider == SC_PREALTIME && w.outfit == SC_HACKER);
    tap(175, 190);
    CHECK(w.provider == SC_PTEXT && w.screen == SC_SETTINGS && !w.stream);
    tap(230, 220);
    CHECK(w.stream && w.screen == SC_SETTINGS);
    tap(240, 190);
    CHECK(!w.stream && w.provider == SC_PTEXT);
    tap(30, 220);
    CHECK(w.screen == SC_AVATAR && w.outfit == SC_HACKER);
    post(SC_EV_SETTINGS_OPEN);
    tap(280, 220);
    CHECK(w.screen == SC_BOOT && s_last == SC_EV_SETTINGS_REBOOT);

    // 押している間にほかの理由で閉じたり開いたりしても、その指では何も起きない
    start_typing();
    feed(true, cx(1), cy(1));
    post(SC_EV_KBD_CANCEL);
    s_events = 0;
    feed(true, cx(1), cy(1), 1500);
    feed(false, 0, 0);
    CHECK(s_events == 0 && w.kbd == SC_KOFF);
    feed(true, cx(1), cy(1));
    post(SC_EV_KBD_SETTING, 0);
    feed(true, cx(2), cy(2));
    feed(false, 0, 0);
    CHECK(s_events == 0 && w.kbd == SC_KSETTING && w.kb.text_len == 0);

    // 画面の外の値でも壊れない
    feed(true, 4095, 4095);
    feed(false, 0, 0);
    feed(true, -5, 239);
    feed(false, 0, 0);
    CHECK(w.kbd == SC_KSETTING);

    // ホーム: 消えているときは、触れるとつくだけ。顔に触れると入力欄が出て、触れなければ 5 秒で消える
    start();
    post(SC_EV_SLEEP);
    tap(160, 120);
    CHECK(!w.asleep && !w.field);
    tap(160, 220);
    CHECK(w.field && w.kbd == SC_KOFF);   // 欄が出る前にその場所に触れても、キーボードは開かない
    feed(false, 0, 0, 4000);
    tap(160, 120);
    CHECK(w.field && w.kbd == SC_KOFF);
    feed(false, 0, 0, 4900);
    CHECK(w.field);
    feed(false, 0, 0, 200);
    CHECK(!w.field);

    // 入力欄の中で離したときだけ、キーボードが開く。触れている間は消えない
    tap(160, 120);
    feed(true, 160, 220);
    feed(true, 160, 120);
    feed(false, 0, 0);
    CHECK(w.field && w.kbd == SC_KOFF);
    feed(false, 0, 0, 4900);
    feed(true, 160, 220);
    feed(true, 160, 220, 900);
    feed(false, 0, 0);
    CHECK(w.kbd == SC_KASK && w.kb.press.kind == SC_PNONE);

    // ▽ で閉じると、下書きつきの入力欄に戻る。1 分触れなくても同じ。触れると、待つ時間は最初から
    tap(cx(0), cy(0));
    tap(300, 20);
    CHECK(w.kbd == SC_KOFF && w.field && !strcmp(w.draft.pre, "あ"));
    tap(160, 220);
    CHECK(w.kbd == SC_KASK && !strcmp(w.kb.pre, "あ"));
    feed(false, 0, 0, 59000);
    tap(cx(1), cy(1));
    feed(false, 0, 0, 59000);
    CHECK(w.kbd == SC_KASK);
    feed(false, 0, 0, 1100);
    CHECK(w.kbd == SC_KOFF && w.field && !strcmp(w.draft.pre, "あか"));
    feed(false, 0, 0);
    feed(false, 0, 0, 4900);
    CHECK(w.field);
    feed(false, 0, 0, 200);
    CHECK(!w.field && !strcmp(w.draft.pre, "あか"));

    // 入力欄が出ていても、長押しで設定が開く。設定のキーボードも 1 分で閉じ、打った字は残らない
    tap(160, 120);
    feed(true, 160, 220);
    feed(true, 160, 220, 1100);
    feed(false, 0, 0);
    CHECK(w.screen == SC_SETTINGS && !w.field);
    tap(240, 150);
    tap(cx(1), cy(1));
    CHECK(w.kbd == SC_KSETTING && w.kb.text_len == 1);
    feed(false, 0, 0, 61000);
    CHECK(w.kbd == SC_KOFF && w.screen == SC_SETTINGS && w.kb.text_len == 0 && w.n.saves == 0);
    CHECK(!strcmp(w.draft.pre, "あか"));
    s_events = 0;
    feed(false, 0, 0, 120000);
    CHECK(s_events == 0);

    // 隅のマークの中で長押しすると、ログが開く。マークから出ていたら、ほかの所と同じで設定が開く。短く触れただけなら入力欄
    start();
    feed(true, 310, 10);
    feed(true, kMarkX + 2, kMarkH - 2, 900);
    CHECK(w.log == SC_LOFF);
    feed(true, kMarkX + 2, kMarkH - 2, 200);
    CHECK(w.log == SC_LBRIEF && w.screen == SC_AVATAR);
    feed(true, 20, 20, 1500);
    feed(false, 0, 0);
    CHECK(w.log == SC_LBRIEF && s_events == 1);   // 開いた指では何もしない

    // ログの上の段: 戻る・要点／全部・▲・▼。押し始めと同じボタンで離したときだけ。本文では何も起きず、長押しもしない
    tap(kKeyW + 40, 20);
    CHECK(w.log == SC_LALL);
    tap(2 * kKeyW + 40, 20);
    tap(2 * kKeyW + 40, 20);
    CHECK(w.log_back == 2);
    tap(3 * kKeyW + 40, 20);
    CHECK(w.log_back == 1);
    s_events = 0;
    tap(160, 120);
    feed(true, 20, 20);
    feed(true, 120, 20);
    feed(false, 0, 0);
    feed(true, 310, 10);
    feed(true, 310, 10, 1500);
    feed(false, 0, 0);
    CHECK(s_events == 1 && s_last == SC_EV_LOG_SCROLL && w.log_back == 0);   // 最後は ▼
    tap(3 * kKeyW + 40, 20);
    feed(false, 0, 0, 120000);
    CHECK(s_events == 1 && w.log == SC_LALL);   // いちばん新しい所より先には進まず、時間でも閉じない
    tap(40, 20);
    CHECK(w.log == SC_LOFF);
    feed(true, 310, 10);
    feed(true, 200, 10, 1100);
    feed(false, 0, 0);
    CHECK(w.screen == SC_SETTINGS);

    // 吹き出し: どこに触れても次のページ。時間では閉じない。出ていてもマークと設定の長押しは使える
    start();
    post(SC_EV_BUBBLE_SHOW, 2);
    feed(false, 0, 0, 120000);
    CHECK(w.bubble == 2);
    tap(160, 220);
    CHECK(w.bubble == 1 && !w.field);
    feed(true, 310, 10);
    feed(true, 310, 10, 1100);
    feed(false, 0, 0);
    CHECK(w.log == SC_LBRIEF && w.bubble == 1);
    tap(40, 20);
    tap(160, 60);
    CHECK(w.bubble == 0 && !w.field && w.kbd == SC_KOFF);

    // 見張り: 長押しで終わる。その指で設定は開かない
    start();
    post(SC_EV_WIFI_UP);
    post(SC_EV_REMOTE_CONNECT);
    post(SC_EV_SENTRY_START);
    tap(160, 120);
    CHECK(w.mode == SC_SENTRY);
    feed(true, 160, 120);
    feed(true, 160, 120, 1100);
    CHECK(w.mode == SC_IDLE);
    feed(true, 160, 120, 1100);
    feed(false, 0, 0);
    CHECK(w.screen == SC_AVATAR);

    // 声の会話（テキストだけのプロバイダー）: ネットにつながっていれば、顔に触れると聞き始める。入力欄は顔の下の帯で開く
    start();
    post(SC_EV_WIFI_UP);
    post(SC_EV_INTERNET_UP);
    tap(160, 120);
    CHECK(w.mode == SC_VCHAT && w.voice.phase == SC_VLISTENING && !w.field);
    tap(160, kFieldTop + 10);   // 聞いている間は、どこに触れても会話が終わる
    CHECK(w.mode == SC_IDLE && !w.field);
    tap(160, kFieldTop + 10);
    CHECK(w.mode == SC_IDLE && w.field);
    w.field = false;
    tap(160, 120);
    CHECK(w.mode == SC_VCHAT);
    w.voice.phase = SC_VSPEAKING;   // 喋っている間に触れると黙らせて、続きを聞く
    tap(160, 120);
    CHECK(w.mode == SC_VCHAT && w.voice.phase == SC_VLISTENING && w.voice.interrupted == 1);
    tap(160, 120);
    CHECK(w.mode == SC_IDLE);
    // 声の会話の間は、顔の下の帯に今の段を出す（聞いている・声が来た・文字にしている・考えている）。喋っている間は字幕
    CHECK(strcmp(ui_voice_cue(SC_VLISTENING, UI_WAITING), "きいてるよ") == 0);
    CHECK(strcmp(ui_voice_cue(SC_VLISTENING, UI_HEARING), "うんうん") == 0);
    CHECK(strcmp(ui_voice_cue(SC_VLISTENING, UI_WRITING), "もじにしてる") == 0);
    CHECK(strcmp(ui_voice_cue(SC_VTHINKING, UI_WAITING), "かんがえちゅう") == 0);
    CHECK(ui_voice_cue(SC_VSPEAKING, UI_WAITING) == nullptr && ui_voice_cue(SC_VIDLE, UI_HEARING) == nullptr);
    // 喋っている間の字幕（docs/caption-design.md）。ニコニコ動画のコメントのように、句ごとに画面全体の段を右から左へ流す。
    // 右の端の外から左の端の外まで、幅によらず kFlowUs（7 秒）で横切る
    CHECK(ui_comment_x(0, 100) == kScreenW && ui_comment_x(kFlowUs, 100) == -100 && ui_comment_x(kFlowUs / 2, 100) == (kScreenW - 100) / 2);
    CHECK(kFlowUs >= 6000000 && kFlowUs <= 8000000);
    CHECK(ui_comment_y(0) >= 0 && ui_comment_y(kLanes - 1) + kLineH <= kScreenH && ui_comment_y(1) - ui_comment_y(0) == kLineH);   // 段は画面全体
    // 長い文は句（読点の後ろ）で分ける
    CHECK(ui_phrase_end("はい、そうです。") == strlen("はい、"));
    CHECK(ui_phrase_end("ok, then") == strlen("ok, "));
    CHECK(ui_phrase_end("一つ，二つ") == strlen("一つ，"));
    CHECK(ui_phrase_end("区切りなし") == strlen("区切りなし"));
    // 段がふさがっていないか。B（幅 b、0 秒に出た）がいる段に、A（幅 a）を now に出してよいか
    CHECK(!ui_lane_free(0, 100, kFlowUs / 10, 100));      // B の尻がまだ右の端から入りきっていない
    CHECK(ui_lane_free(0, 100, kFlowUs / 2, 100));        // 同じ幅なら、同じ速さなので追いつかない
    CHECK(!ui_lane_free(0, 20, kFlowUs / 10, 320));       // 幅の広い A は速いので、B が出きる前に追いつく
    CHECK(ui_lane_free(0, 20, kFlowUs * 6 / 10, 320));    // 遅れて出れば追いつかない
    post(SC_EV_BUBBLE_SHOW, 1);   // 吹き出しが出ていれば、まず閉じる
    tap(160, 120);
    CHECK(w.mode == SC_IDLE && w.bubble == 0);
    w.provider = SC_PREALTIME;   // Realtime の会話（Talk）: 顔に触れるとつなぎ始める
    tap(160, 120);
    CHECK(w.mode == SC_TALK && w.talk == SC_TCONNECTING);
    post(SC_EV_TALK_CONNECTED, 0);
    post(SC_EV_USER_SPOKE, 0);
    tap(160, 120);   // 返事の途中に触れると、黙らせて聞き直す
    CHECK(w.mode == SC_TALK && w.talk == SC_TLISTENING);
    tap(160, 120);   // 聞いている間に触れると終わる
    CHECK(w.mode == SC_IDLE);

    // 隣の画面でスライドを話し直す: 喋っていても、聞いていても、先にやめる。考えている間は話し直さない
    sc_event_t e;
    w.provider = SC_PTEXT, w.bubble = 0;
    CHECK(replay_tap(&w, &e) && e.kind == SC_EV_NOTICE);
    post(SC_EV_NOTICE, 0);
    e = {}, e.kind = SC_EV_DRAIN_QUEUE, e.ok = true;
    CHECK(sc_apply(&w, &e) == SC_OK && w.mode == SC_ANNOUNCE && replay_tap(&w, &e));
    CHECK(sc_apply(&w, &e) == SC_OK && w.mode == SC_IDLE && w.n.interrupted == 1);
    for (int phase = SC_VLISTENING; phase <= SC_VSPEAKING; phase += SC_VSPEAKING - SC_VLISTENING) {
        tap(160, 120);
        w.voice.phase = (sc_vphase_t)phase;
        CHECK(w.mode == SC_VCHAT && replay_tap(&w, &e) && sc_apply(&w, &e) == SC_OK && w.mode == SC_IDLE);
    }
    w.ag.phase = SC_AWAIT_LLM;
    CHECK(!replay_tap(&w, &e));
    w.ag.phase = SC_READY;

    // 初期設定: 右で次、左で前、長押しでホームへ（ホームの長押しで設定を開ける）
    start(false);
    tap(300, 120);
    tap(300, 120);
    tap(20, 120);
    CHECK(w.guide == 1);
    feed(true, 160, 120);
    feed(true, 160, 120, 1100);
    feed(false, 0, 0);
    CHECK(w.screen == SC_AVATAR);

    printf("touch: %d failed\n", s_failed);
    return s_failed != 0;
}
