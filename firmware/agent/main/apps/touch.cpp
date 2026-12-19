#include "apps/touch.h"
#include <stdlib.h>

static constexpr int kFlick = 16, kSlide = 12;                               // 向きが変わる距離、カーソルが 1 字動く距離（点）
static constexpr int64_t kKeyHoldUs = 400 * 1000, kScreenHoldUs = 1000 * 1000;   // ⌫ と空白の長押し、画面の長押し
static constexpr int64_t kTypingUs = 60 * 1000 * 1000, kFieldUs = 5 * 1000 * 1000;   // さわらないと閉じるまで（キーボード、入力欄）

// 今の指。x0, y0, t0 は触れ始め（長押しのあとは、長押しになった所）。used なら、離すまで何もしない
static struct { bool down, used; int x0, y0, x, y, slid; int64_t t0; sc_screen_t screen; sc_kbd_t kbd; sc_log_view_t log; } s;

static bool in_close(int x, int y) { return x >= kCloseX && y < kKeyTop; }
static bool in_mark(int x, int y) { return x >= kMarkX && y < kMarkH; }
static int key_at(int x, int y) {
    int col = x / kKeyW, row = (y - kKeyTop) / kKeyH;
    return x < 0 || y < kKeyTop || col > 3 || row > 3 ? -1 : row * 4 + col;
}
static int item_at(int x, int y) {   // 項目の番号。下の「戻る」「服装」「音声」「カメラ」「再起動」は、その次の 5 つ
    if (x < 0 || y < 0) return -1;
    if (y < kItemBottom) return y / kItemH * 2 + (x >= kItemW);
    return SC_SETTING_ITEMS + (x >= kButtonX[1]) + (x >= kButtonX[2]) + (x >= kButtonX[3]) + (x >= kButtonX[4]);
}

static bool typing(const sc_world_t *w, bool start, bool end, int64_t t, sc_event_t *e) {
    const sc_press_t &p = w->kb.press;
    if (start) {
        e->kind = SC_EV_KB_DOWN;
        e->arg = key_at(s.x, s.y);
        return true;
    }
    if (p.kind == SC_PNONE) {
        e->kind = SC_EV_KBD_CANCEL;
        return end && in_close(s.x0, s.y0) && in_close(s.x, s.y);
    }
    if (end) {
        e->kind = SC_EV_KB_UP;
        return true;
    }
    int dx = s.x - s.x0, dy = s.y - s.y0;
    if (p.kind == SC_PKEY) {
        e->kind = SC_EV_KB_MOVE;
        e->arg = abs(dx) < kFlick && abs(dy) < kFlick ? SC_DC : abs(dx) > abs(dy) ? (dx < 0 ? SC_DL : SC_DR) : (dy < 0 ? SC_DU : SC_DD);
        return e->arg != (int)p.dir;
    }
    if (p.phase == SC_GROWING) {
        if (t - s.t0 < kKeyHoldUs) return false;
        s.x0 = s.x;
        s.slid = 0;
        e->kind = SC_EV_KB_HOLD;
        return true;
    }
    e->kind = SC_EV_KB_SLIDE;
    e->arg = dx / kSlide;
    if (e->arg == s.slid) return false;
    s.slid = e->arg;
    return true;
}

static bool held(const sc_world_t *w, sc_event_t *e) {
    if (w->log != SC_LOFF) return false;
    if (w->screen == SC_ONBOARDING) e->kind = SC_EV_ONBOARD_SKIP;
    else if (w->mode == SC_SENTRY) e->kind = SC_EV_SENTRY_STOP;
    else e->kind = in_mark(s.x0, s.y0) && in_mark(s.x, s.y) ? SC_EV_LOG_OPEN : SC_EV_SETTINGS_OPEN;
    return true;
}

static bool tapped(const sc_world_t *w, sc_event_t *e) {
    if (w->log != SC_LOFF) {
        static const sc_event_kind_t KIND[] = {SC_EV_LOG_CLOSE, SC_EV_LOG_SWITCH, SC_EV_LOG_SCROLL, SC_EV_LOG_SCROLL};
        int i = s.x / kKeyW;
        if (s.y0 >= kLogTop || s.y >= kLogTop || s.x < 0 || i > 3 || i != s.x0 / kKeyW) return false;
        e->kind = KIND[i];
        e->arg = i == 2 ? 1 : -1;   // ▲ は古いほうへ
        return true;
    }
    // 声の会話の間: 喋っていれば黙らせて続きを聞く（Realtime は返事を取り消す）。聞いている・考えている間は終わる
    if (w->screen == SC_AVATAR && (w->mode == SC_VCHAT || w->mode == SC_TALK)) {
        e->kind = w->mode == SC_VCHAT && w->voice.phase == SC_VSPEAKING ? SC_EV_SPEAK_END
                  : w->talk == SC_TRESPONDING ? SC_EV_BARGE_IN : SC_EV_TALK_END;
        e->how = SC_END_TOUCH;
    } else if (w->screen == SC_AVATAR) {
        // 顔に触れると、声の会話を始める（テキストだけのプロバイダーは本体で聞く、Realtime はつなぐ）。
        // そうでなければ、消えている画面をつける・吹き出しを進める・入力欄を出す。出ていれば、入力欄でキーボードを開く
        bool face = s.y0 < kFieldTop && s.y < kFieldTop;
        e->kind = SC_EV_WAKE;
        if (!(face && !w->asleep && w->bubble == 0 && sc_can(w, e)))
            e->kind = w->field && s.y0 >= kFieldTop && s.y >= kFieldTop ? SC_EV_KBD_ASK : SC_EV_TOUCH;
    }
    else if (w->screen == SC_ONBOARDING) e->kind = s.x < kItemW ? SC_EV_GUIDE_PREV : SC_EV_GUIDE_NEXT;
    else if (w->screen == SC_SETTINGS) {
        static const sc_event_kind_t BUTTON[] = {SC_EV_SETTINGS_CLOSE, SC_EV_OUTFIT_NEXT, SC_EV_PROVIDER_NEXT, SC_EV_STREAM_TOGGLE, SC_EV_SETTINGS_REBOOT};
        int i = item_at(s.x, s.y);
        if (i < 0 || i != item_at(s.x0, s.y0)) return false;
        e->kind = i < SC_SETTING_ITEMS ? SC_EV_KBD_SETTING : BUTTON[i - SC_SETTING_ITEMS];
        e->arg = i;
    } else return false;
    return true;
}

// 最後にさわるか、キーボードや入力欄が出てから、さわらないまま時間がたったか
static bool idle(const sc_world_t *w, bool touched, int64_t t) {
    static struct { int64_t since; sc_kbd_t kbd; bool field; } last;
    if (touched || last.kbd != w->kbd || last.field != w->field) last = {t, w->kbd, w->field};
    return t - last.since > (w->kbd != SC_KOFF ? kTypingUs : kFieldUs);
}

void touch_activity(const sc_world_t *w, int64_t t) { idle(w, true, t); }

bool touch_event(const sc_world_t *w, bool down, int x, int y, int64_t t, sc_event_t *e) {
    bool start = down && !s.down, end = !down && s.down;
    if (idle(w, down || end, t)) {
        *e = {};
        e->kind = SC_EV_KBD_CANCEL;
        return sc_can(w, e);
    }
    if (!down && !end) return false;
    if (start) s = {true, false, x, y, x, y, 0, t, w->screen, w->kbd, w->log};
    else if (down) { s.x = x; s.y = y; }
    s.down = down;
    if (s.screen != w->screen || s.kbd != w->kbd || s.log != w->log) s.used = true;   // 触れている間に画面が変わったら、その指では何もしない
    if (s.used) return false;
    *e = {};
    if (w->kbd != SC_KOFF) return typing(w, start, end, t, e) && sc_can(w, e);
    s.used = down && t - s.t0 > kScreenHoldUs && held(w, e) && sc_can(w, e);
    return s.used || (end && tapped(w, e) && sc_can(w, e));
}

bool replay_tap(const sc_world_t *w, sc_event_t *e) {
    *e = {};
    e->how = SC_END_TOUCH;
    e->kind = w->mode == SC_ANNOUNCE ? SC_EV_ANNOUNCE_END : w->mode == SC_VCHAT ? SC_EV_TALK_END : SC_EV_NOTICE;
    return w->screen == SC_AVATAR && w->kbd == SC_KOFF && w->ag.phase == SC_READY && (e->kind != SC_EV_NOTICE || w->mode == SC_IDLE);
}
