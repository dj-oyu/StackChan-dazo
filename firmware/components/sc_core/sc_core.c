// StackChan の状態遷移（firmware/spec/stackchan.qnt と 1 対 1）。
// 関数の名前は仕様の canX / fX に合わせている。仕様を変えたら、同じところを変える。
#include <string.h>
#include "sc_core.h"
#include "kbd.h"

#define REQ(ch, src) (1u << ((ch) * SC_SRC_COUNT + (src)))

static uint32_t req_src_mask(sc_req_src_t src) { return REQ(SC_CH_HEAD, src) | REQ(SC_CH_FACE, src); }

// ============================================================
// 方針
// ============================================================
// 本体で文字を打っている間は首を止め、ウェイクワードも聞かない（画面だけ）
static sc_res_t want_res(sc_screen_t s, sc_mode_t m, bool asleep, sc_kbd_t k, sc_vphase_t vp) {
    bool home = s == SC_AVATAR;
    bool typing = k != SC_KOFF;
    bool idle_awake = home && m == SC_IDLE && !asleep && !typing;
    sc_res_t r = {
        .wakenet = home && m == SC_IDLE && !typing,
        .tracker = idle_awake,
        .idle_motion = idle_awake,
        .beat = idle_awake,
        .realtime = home && m == SC_TALK,
        .tts = home && (m == SC_ANNOUNCE || (m == SC_VCHAT && vp == SC_VSPEAKING)),
        .stt = home && m == SC_VCHAT && vp == SC_VLISTENING,
        .display = !asleep,
        .camera = home && m == SC_SENTRY,
    };
    return r;
}

// 喋っている（この間は画面と音のほかは何も進めない。エージェントも止める）
static bool speaking(const sc_world_t *w) { return w->res.tts; }

static int prio(sc_req_src_t s) {
    switch (s) {
    case SC_SRC_REMOTE: return 5;
    case SC_SRC_TOOL: return 4;
    case SC_SRC_STATUS: return 3;
    case SC_SRC_TRACKER:
    case SC_SRC_BEAT: return 2;
    default: return 1;  // IdleAnim
    }
}

int sc_owner_of(uint32_t req, sc_channel_t ch) {
    int best = SC_NO_OWNER;
    for (int s = 0; s < SC_SRC_COUNT; s++)
        if ((req & REQ(ch, s)) && (best == SC_NO_OWNER || prio((sc_req_src_t)s) > prio((sc_req_src_t)best)))
            best = s;
    return best;
}

sc_mood_t sc_mood(const sc_agent_t *a) {
    if (a->phase == SC_READY) return SC_CALM;
    if (a->phase != SC_DONE) return SC_THINKING;
    return a->result.kind == SC_REPLIED ? SC_REPLYING : SC_SORRY;
}

#define ALLOW (-1)
// 実行の前の検査。ALLOW か、止めた理由の結果を返す
static int precheck(const sc_world_t *w, sc_tool_kind_t k, sc_source_t src) {
    if (k == SC_K_CRONSET && src == SC_FROM_CRON) return SC_TDENIED;
    if (k == SC_K_CRONSET && w->cron_count >= SC_MAX_CRON) return SC_TDENIED;
    if (k == SC_K_PHOTO) {   // 仕様の photoOk: 声の会話からは会話の間、ほかからは待機中か見張りの間のホーム
        if (src == SC_FROM_VOICE) return w->mode == SC_VCHAT ? ALLOW : SC_TBUSY;
        return (w->mode == SC_IDLE || w->mode == SC_SENTRY) && w->screen == SC_AVATAR ? ALLOW : SC_TBUSY;
    }
    if (k == SC_K_MOTION) return w->screen == SC_AVATAR && w->kbd == SC_KOFF && w->mode != SC_SENTRY ? ALLOW : SC_TBUSY;
    return ALLOW;
}

static bool ran_ok(sc_tool_outcome_t o) { return o == SC_TOK || o == SC_TBADARGS || o == SC_TUNKNOWN; }

static bool agent_active(const sc_world_t *w) {
    return w->configured && (w->screen == SC_AVATAR || w->screen == SC_SETTINGS);
}

static sc_tool_outcome_t final_outcome(const sc_world_t *w, sc_tool_kind_t k, sc_source_t src, sc_tool_outcome_t ran) {
    int p = precheck(w, k, src);
    return p == ALLOW ? ran : (sc_tool_outcome_t)p;
}

// ============================================================
// 共通
// ============================================================
static void agent0(sc_agent_t *a) {
    memset(a, 0, sizeof *a);
    a->phase = SC_READY;
    a->source = SC_FROM_TELEGRAM;
    a->result.kind = SC_NO_RESULT;
}

void sc_init(sc_world_t *w, bool configured, sc_outfit_t outfit, sc_provider_t provider) {
    memset(w, 0, sizeof *w);
    w->screen = SC_BOOT;
    w->configured = configured;
    w->outfit = outfit;
    w->provider = provider;
    w->mode = SC_IDLE;
    w->res = want_res(SC_BOOT, SC_IDLE, false, SC_KOFF, SC_VIDLE);
    sc_kb_start(&w->kb, SC_MKANA);
    w->talk = SC_TNONE;
    agent0(&w->ag);
}

// 音声チャットが終わる（voice.qnt の vEnd）。返事が届け終わっていない頼みごとは、捨てたと数える
static void v_end(sc_voice_t *v) {
    if (v->phase == SC_VTHINKING || v->phase == SC_VSPEAKING) v->abandoned++;
    v->phase = SC_VIDLE;
}
// VChat の段階を進め、資源を表に合わせる（仕様の chatTo）
static void chat_to(sc_world_t *w, sc_vphase_t p) {
    w->voice.phase = p;
    w->res = want_res(w->screen, w->mode, w->asleep, w->kbd, p);
}
// 声からの頼みごとが、受信キューにもターンにも残っていない
static bool voice_free(const sc_world_t *w) {
    for (int i = 0; i < w->ag.inbox_len; i++)
        if (w->ag.inbox[i] == SC_FROM_VOICE) return false;
    return !(w->ag.phase != SC_READY && w->ag.source == SC_FROM_VOICE);
}
static bool can_chat_reply(const sc_world_t *w) {
    return w->mode == SC_VCHAT && w->voice.phase == SC_VTHINKING && w->ag.phase == SC_DONE && w->ag.source == SC_FROM_VOICE;
}

// 画面とモードを変えるときは必ずここを通す（exit → enter）。キーボードもここで開け閉めする（k）
static void go_k(sc_world_t *w, sc_screen_t s, sc_mode_t m, bool asleep, sc_kbd_t k) {
    if (m != SC_VCHAT) v_end(&w->voice);   // VChat を出たら、音声チャットは終わる
    sc_res_t r = want_res(s, m, asleep, k, w->voice.phase);
    bool keep_tracker = r.tracker && w->res.tracker;
    bool keep_beat = r.beat && w->res.beat;
    uint32_t req = w->req & ~req_src_mask(SC_SRC_IDLEANIM) & ~req_src_mask(SC_SRC_STATUS);
    if (k != SC_KOFF || m == SC_SENTRY) {  // 打ち始めたら・見張りの間は、首はスマホだけ（遠隔操作は残す）
        for (int src = 0; src < SC_SRC_COUNT; src++)
            if (src != SC_SRC_REMOTE) req &= ~REQ(SC_CH_HEAD, src);
    }
    if (!keep_tracker) req &= ~req_src_mask(SC_SRC_TRACKER);
    if (!keep_beat) req &= ~req_src_mask(SC_SRC_BEAT);
    if (r.idle_motion) req |= REQ(SC_CH_HEAD, SC_SRC_IDLEANIM) | REQ(SC_CH_FACE, SC_SRC_IDLEANIM);
    if (m != SC_IDLE) req |= REQ(SC_CH_FACE, SC_SRC_STATUS);

    w->req = s == SC_AVATAR ? req : 0;
    w->person = w->person && keep_tracker;
    w->talk = m == SC_TALK ? SC_TCONNECTING : SC_TNONE;   // Talk と Sentry には Idle からしか入らない
    w->still = 0;
    w->saw_motion = false;
    w->screen = s;
    w->mode = m;
    w->asleep = asleep;
    w->res = r;
    w->kbd = k;
    w->field = false;
    w->log = SC_LOFF;
    w->log_back = 0;
    if (k == SC_KOFF) sc_kb_start(&w->kb, SC_MKANA);   // 閉じると、打った字も押している途中の操作も捨てる
}
// 画面やモードを変える go は、いつもキーボードを閉じる
static void go(sc_world_t *w, sc_screen_t s, sc_mode_t m, bool asleep) { go_k(w, s, m, asleep, SC_KOFF); }

// 再起動: RAM の状態はすべて消える。消えたもの（積んだ通知・途中のターン・受信キュー）は数に残す
static void f_settings_reboot(sc_world_t *w) {
    w->n.dropped += w->queue;
    w->n.lost_turns += w->ag.phase != SC_READY ? 1 : 0;
    w->n.inbox_dropped += w->ag.inbox_len;
    // 残すもの: configured, outfit, provider, cron_count, execs, next_id, n, voice（設定画面なので、段階は VIdle）
    w->screen = SC_BOOT;
    w->guide = 0;
    w->kbd_item = 0;
    w->bubble = 0;
    sc_kb_start(&w->draft, SC_MKANA);
    w->time_synced = w->stream = false;
    w->wifi = w->internet = w->tailnet = w->remote = false;
    w->res = want_res(SC_BOOT, SC_IDLE, false, SC_KOFF, SC_VIDLE);
    w->queue = 0;
    w->req = 0;
    agent0(&w->ag);
}

// ============================================================
// 通信
// ============================================================
static void drop_remote(sc_world_t *w) {
    w->remote = false;
    w->req &= ~req_src_mask(SC_SRC_REMOTE);
}

static void fail_talk(sc_world_t *w) {
    if (w->mode == SC_TALK) {
        go(w, w->screen, SC_IDLE, false);
        w->n.talk_failed++;
    }
}

// ============================================================
// 通知とツール
// ============================================================
// AI の返事と外からの通知は積んでおき、エージェントが手すきになってから読み上げる（drainQueue）。
// Realtime の会話中といっぱいのときは、積まずに捨てて数える
static void notice_arrive(sc_world_t *w) {
    w->n.fired++;
    if (w->mode != SC_TALK && w->queue < SC_MAX_QUEUE) w->queue++;
    else w->n.dropped++;
}

static void tool_effect(sc_world_t *w, sc_tool_kind_t k, sc_tool_outcome_t o) {
    if (o != SC_TOK) return;
    switch (k) {
    case SC_K_MOTION: w->req |= req_src_mask(SC_SRC_TOOL); break;
    case SC_K_CRONSET: w->cron_count++; break;
    case SC_K_WEAR_BARE: w->outfit = SC_BARE; break;
    case SC_K_WEAR_HACKER: w->outfit = SC_HACKER; break;
    default: break;
    }
}

static void log_exec(sc_world_t *w, sc_call_t c, sc_tool_outcome_t o, sc_source_t src) {
    if (w->execs_len == SC_EXECS_CAP)
        for (w->execs_len = 0; w->execs_len < SC_EXECS_CAP - 1; w->execs_len++) w->execs[w->execs_len] = w->execs[w->execs_len + 1];
    sc_exec_t *x = &w->execs[w->execs_len++];
    x->id = c.id;
    x->kind = c.kind;
    x->outcome = o;
    x->source = src;
    x->mode = w->mode;
    x->screen = w->screen;
}

// ============================================================
// エージェント
// ============================================================
// 1 ターンで増えるのは、頼みごと 1 + 往復ごとのツールの呼び出しと結果。最後の往復が返事なら、これより少ない
_Static_assert(SC_MAX_HISTORY - 1 + 1 + SC_MAX_ROUNDS * SC_MAX_TOOLS_PER_RESP * 2 <= SC_HISTORY_CAP, "history must fit");
static void history_push(sc_agent_t *a, sc_entry_t e) { a->history[a->history_len++] = e; }

static void fail_turn(sc_agent_t *a, sc_fail_reason_t r) {
    a->phase = SC_DONE;
    a->history_len = a->turn_start;
    a->pending_len = 0;
    a->replies++;
    a->result.kind = SC_FAILED;
    a->result.reason = r;
}

static void f_llm(sc_world_t *w, const sc_event_t *e) {
    sc_agent_t *a = &w->ag;
    switch (e->llm) {
    case SC_R_TEXT:
        a->phase = SC_DONE;
        history_push(a, (sc_entry_t){.kind = SC_E_TEXT});
        a->replies++;
        a->result.kind = SC_REPLIED;
        break;
    case SC_R_TOOLS:
        a->phase = SC_RUN_TOOL;
        a->pending_len = e->tools_len;
        for (int i = 0; i < e->tools_len; i++) {
            sc_call_t c = {.id = w->next_id + i, .kind = e->tools[i]};
            a->pending[i] = c;
            history_push(a, (sc_entry_t){.kind = SC_E_TOOL_USE, .call = c});
        }
        w->next_id += e->tools_len;
        break;
    case SC_R_TRUNCATED: fail_turn(a, SC_F_TRUNCATED); break;
    case SC_R_ERR_FATAL: fail_turn(a, SC_F_REJECTED); break;
    case SC_R_ERR_PARSE: fail_turn(a, SC_F_BAD_RESPONSE); break;
    case SC_R_RATE_LIMITED: fail_turn(a, SC_F_RATE_LIMITED); break;
    case SC_R_PAUSED:   // 途中までの返事を会話に足す。回はツールと同じに数える
        if (a->round < SC_MAX_ROUNDS) { history_push(a, (sc_entry_t){.kind = SC_E_TEXT}); a->round++; a->attempt = 1; }
        else fail_turn(a, SC_F_MAX_ROUNDS);
        break;
    case SC_R_ERR_RETRYABLE:
        if (a->attempt < SC_MAX_ATTEMPTS) { a->phase = SC_BACKOFF; a->attempt++; }
        else fail_turn(a, SC_F_UNREACHABLE);
        break;
    }
}

static void f_run_tool(sc_world_t *w, sc_tool_outcome_t ran) {
    sc_agent_t *a = &w->ag;
    sc_call_t c = a->pending[0];
    sc_source_t src = a->source;
    sc_tool_outcome_t o = final_outcome(w, c.kind, src, ran);
    log_exec(w, c, o, src);
    tool_effect(w, c.kind, o);
    history_push(a, (sc_entry_t){.kind = SC_E_TOOL_RESULT, .result_id = c.id, .outcome = o, .is_error = o != SC_TOK});
    for (int i = 1; i < a->pending_len; i++) a->pending[i - 1] = a->pending[i];
    a->pending_len--;
    if (a->pending_len > 0) return;
    if (a->round < SC_MAX_ROUNDS) {
        a->phase = SC_AWAIT_LLM;
        a->round++;
        a->attempt = 1;
    } else {
        fail_turn(a, SC_F_MAX_ROUNDS);
    }
}

// ============================================================
// sc_can / sc_apply
// ============================================================
// 本体のキーボードを閉じる（頼みごとのときは首などを元に戻す）
static void close_kbd(sc_world_t *w) {
    if (w->kbd == SC_KASK) go(w, SC_AVATAR, SC_IDLE, false);
    else { w->kbd = SC_KOFF; sc_kb_start(&w->kb, SC_MKANA); }
}
// 決定してよいか。空の頼みごと・受信キューがいっぱい・止められているときは決定しない
static bool can_kbd_submit(const sc_world_t *w) {
    return w->kbd == SC_KSETTING || (w->kbd == SC_KASK && w->kb.text_len > 0 && !w->ag.paused &&
                                     w->ag.inbox_len < SC_MAX_INBOX);
}

bool sc_can(const sc_world_t *w, const sc_event_t *e) {
    const sc_agent_t *a = &w->ag;
    switch (e->kind) {
    case SC_EV_BOOT_DONE: return w->screen == SC_BOOT;
    case SC_EV_ONBOARD_SKIP: return w->screen == SC_ONBOARDING;
    case SC_EV_GUIDE_NEXT: return w->screen == SC_ONBOARDING && w->guide < SC_TG_GUIDE_PAGES - 1;
    case SC_EV_GUIDE_PREV: return w->screen == SC_ONBOARDING && w->guide > 0;
    case SC_EV_SETTINGS_OPEN: return w->screen == SC_AVATAR && w->mode == SC_IDLE && !w->asleep && w->kbd == SC_KOFF;
    case SC_EV_SETTINGS_CLOSE: return w->screen == SC_SETTINGS && w->kbd == SC_KOFF;
    case SC_EV_STREAM_END: return w->stream;
    case SC_EV_SETTINGS_REBOOT:
    case SC_EV_STREAM_TOGGLE:
    case SC_EV_PROVIDER_NEXT:
    case SC_EV_OUTFIT_NEXT: return w->screen == SC_SETTINGS && w->kbd == SC_KOFF;
    case SC_EV_SLEEP: return w->screen == SC_AVATAR && w->mode == SC_IDLE && !w->asleep && w->kbd == SC_KOFF;
    case SC_EV_TOUCH: return w->screen == SC_AVATAR &&
               (w->asleep ||
                (w->mode == SC_IDLE && w->kbd == SC_KOFF && w->log == SC_LOFF && w->configured && !w->field));
    case SC_EV_LOG_OPEN:
        return w->screen == SC_AVATAR && w->mode == SC_IDLE && !w->asleep && w->kbd == SC_KOFF && w->log == SC_LOFF;
    case SC_EV_LOG_SWITCH:
    case SC_EV_LOG_CLOSE: return w->log != SC_LOFF;
    case SC_EV_LOG_SCROLL:
        return w->log != SC_LOFF && (e->arg == 1 || e->arg == -1) && w->log_back + e->arg >= 0 &&
               w->log_back + e->arg <= SC_LOG_BACK_MAX;
    case SC_EV_BUBBLE_SHOW: return agent_active(w) && e->arg >= 1 && e->arg <= SC_BUBBLE_MAX;
    case SC_EV_BUBBLE_EXPIRE: return w->bubble > 0;
    case SC_EV_KBD_SETTING:
        return e->arg >= 0 && e->arg < SC_SETTING_ITEMS && w->kbd == SC_KOFF && w->screen == SC_SETTINGS;
    case SC_EV_KBD_ASK: return w->field;
    case SC_EV_KBD_CANCEL: return w->kbd != SC_KOFF || w->field;
    case SC_EV_KB_DOWN: return w->kbd != SC_KOFF && w->kb.press.kind == SC_PNONE && e->arg >= 0 && e->arg < SC_KB_CELLS;
    case SC_EV_KB_MOVE: return w->kbd != SC_KOFF && sc_kb_can_move(&w->kb) && e->arg >= SC_DC && e->arg <= SC_DD;
    case SC_EV_KB_HOLD: return w->kbd != SC_KOFF && sc_kb_can_hold(&w->kb);
    case SC_EV_KB_SLIDE: return w->kbd != SC_KOFF && sc_kb_can_slide(&w->kb);
    case SC_EV_KB_UP: return w->kbd != SC_KOFF && w->kb.press.kind != SC_PNONE;
    case SC_EV_SLIDE_REPLY: return !a->paused && a->inbox_len < SC_MAX_INBOX;

    case SC_EV_WIFI_UP: return w->configured && !w->wifi && (w->screen == SC_AVATAR || w->screen == SC_SETTINGS);
    case SC_EV_WIFI_DOWN: return w->wifi;
    case SC_EV_INTERNET_UP: return w->wifi && !w->internet;
    case SC_EV_TAILNET_UP: return w->internet && !w->tailnet;
    case SC_EV_TAILNET_DOWN: return w->tailnet;
    case SC_EV_REMOTE_CONNECT: return w->wifi && !w->remote;   // LAN でも tailnet 越しでも、Wi-Fi の上
    case SC_EV_REMOTE_DISCONNECT: return w->remote;
    case SC_EV_REMOTE_CMD: return w->remote && w->screen == SC_AVATAR;
    case SC_EV_REMOTE_RELEASE: return (w->req & req_src_mask(SC_SRC_REMOTE)) != 0;
    case SC_EV_NTP_SYNC: return w->internet && !w->time_synced;
    case SC_EV_SENTRY_START: return w->remote && w->screen == SC_AVATAR && w->mode == SC_IDLE && w->kbd == SC_KOFF;
    case SC_EV_SENTRY_STOP: return w->mode == SC_SENTRY;
    case SC_EV_SENTRY_FRAME: return w->mode == SC_SENTRY;

    case SC_EV_WAKE:   // テキストだけのプロバイダーなら VChat になる。前の会話の頼みごとが片づくまでは始めない
        return w->screen == SC_AVATAR && w->mode == SC_IDLE && w->kbd == SC_KOFF && w->internet && w->configured &&
               (w->provider == SC_PREALTIME || voice_free(w));
    case SC_EV_HEARD:
        return w->mode == SC_VCHAT && w->voice.phase == SC_VLISTENING && !a->paused && a->inbox_len < SC_MAX_INBOX;
    case SC_EV_HEARD_NOTHING: return w->mode == SC_VCHAT && w->voice.phase == SC_VLISTENING;
    case SC_EV_CHAT_REPLY: return can_chat_reply(w);
    case SC_EV_SPEAK_END: return w->mode == SC_VCHAT && w->voice.phase == SC_VSPEAKING;
    case SC_EV_TALK_CONNECTED: return w->talk == SC_TCONNECTING;
    case SC_EV_TALK_CONNECT_FAIL: return w->talk == SC_TCONNECTING;
    case SC_EV_USER_SPOKE: return w->talk == SC_TLISTENING;
    case SC_EV_RESPONSE_DONE:
    case SC_EV_BARGE_IN: return w->talk == SC_TRESPONDING;
    case SC_EV_TALK_END: return w->mode == SC_TALK || w->mode == SC_VCHAT;
    case SC_EV_TALK_DROP: return w->mode == SC_TALK && w->talk != SC_TCONNECTING;
    case SC_EV_NOTICE: return true;
    case SC_EV_DRAIN_QUEUE:   // 読み上げを始めるのは、エージェントが手すきのときだけ
        return w->screen == SC_AVATAR && w->mode == SC_IDLE && w->kbd == SC_KOFF && w->queue > 0 && a->phase == SC_READY;
    case SC_EV_ANNOUNCE_END: return w->mode == SC_ANNOUNCE;
    case SC_EV_PERSON_FOUND: return w->res.tracker && !w->person;
    case SC_EV_PERSON_LOST: return w->person;
    case SC_EV_BEAT_ON: return w->res.beat && !(w->req & REQ(SC_CH_FACE, SC_SRC_BEAT));
    case SC_EV_BEAT_OFF: return (w->req & REQ(SC_CH_FACE, SC_SRC_BEAT)) != 0;
    case SC_EV_TOOL_LEASE_EXPIRE: return (w->req & req_src_mask(SC_SRC_TOOL)) != 0;

    case SC_EV_TG_ARRIVE:
        return agent_active(w) && w->internet && a->phase == SC_READY && !speaking(w) &&
               (e->msg != SC_MSG_CHAT || a->inbox_len < SC_MAX_INBOX);
    case SC_EV_CRON_FIRE: return agent_active(w) && w->time_synced && w->cron_count > 0;
    case SC_EV_AGENT_START: return agent_active(w) && a->phase == SC_READY && a->inbox_len > 0 && !speaking(w);
    case SC_EV_LLM:
        return a->phase == SC_AWAIT_LLM && (w->internet || e->llm == SC_R_ERR_RETRYABLE) &&
               (e->llm != SC_R_TOOLS || (e->tools_len >= 1 && e->tools_len <= SC_MAX_TOOLS_PER_RESP));
    case SC_EV_BACKOFF_ELAPSED: return a->phase == SC_BACKOFF;
    case SC_EV_RUN_TOOL: return a->phase == SC_RUN_TOOL && a->pending_len > 0 && ran_ok(e->ran);
    case SC_EV_FINISH: return a->phase == SC_DONE && !can_chat_reply(w);   // 声の返事は、読み上げに渡してから片づける
    default: return false;
    }
}

sc_err_t sc_apply(sc_world_t *w, const sc_event_t *e) {
    if (!sc_can(w, e)) return SC_ERR_NOT_ENABLED;
    sc_agent_t *a = &w->ag;
    switch (e->kind) {
    case SC_EV_BOOT_DONE: go(w, w->configured ? SC_AVATAR : SC_ONBOARDING, SC_IDLE, false); break;
    case SC_EV_ONBOARD_SKIP: go(w, SC_AVATAR, SC_IDLE, false); w->guide = 0; break;
    case SC_EV_GUIDE_NEXT: w->guide++; break;
    case SC_EV_GUIDE_PREV: w->guide--; break;
    case SC_EV_SETTINGS_OPEN: go(w, SC_SETTINGS, SC_IDLE, false); break;
    case SC_EV_SETTINGS_CLOSE: go(w, SC_AVATAR, SC_IDLE, false); break;
    case SC_EV_SETTINGS_REBOOT: f_settings_reboot(w); break;
    case SC_EV_OUTFIT_NEXT: w->outfit = w->outfit == SC_BARE ? SC_HACKER : SC_BARE; break;
    case SC_EV_PROVIDER_NEXT: w->provider = w->provider == SC_PTEXT ? SC_PREALTIME : SC_PTEXT; break;
    case SC_EV_STREAM_TOGGLE: case SC_EV_STREAM_END: w->stream = e->kind == SC_EV_STREAM_TOGGLE && !w->stream; break;
    case SC_EV_SLEEP: go(w, SC_AVATAR, SC_IDLE, true); break;
    case SC_EV_TOUCH:
        if (w->asleep) go(w, SC_AVATAR, SC_IDLE, false);   // 消えているのは Idle の間だけ
        else if (w->bubble > 0) w->bubble--;
        else w->field = true;
        break;
    case SC_EV_LOG_OPEN: w->log = SC_LBRIEF; w->field = false; break;
    case SC_EV_LOG_SWITCH: w->log = w->log == SC_LBRIEF ? SC_LALL : SC_LBRIEF; w->log_back = 0; break;
    case SC_EV_LOG_SCROLL: w->log_back += e->arg; break;
    case SC_EV_LOG_CLOSE: w->log = SC_LOFF; w->log_back = 0; break;
    case SC_EV_BUBBLE_SHOW: w->bubble = e->arg; w->field = false; break;
    case SC_EV_BUBBLE_EXPIRE: w->bubble = 0; break;
    case SC_EV_KBD_SETTING: w->kbd = SC_KSETTING; w->kbd_item = e->arg; sc_kb_start(&w->kb, SC_MALPHA); break;   // 鍵や token は英字から
    case SC_EV_KBD_ASK:   // 下書きの続きから
        go_k(w, SC_AVATAR, SC_IDLE, false, SC_KASK);
        w->kb = w->draft;
        sc_kb_start(&w->draft, SC_MKANA);
        break;
    case SC_EV_KBD_CANCEL:   // 頼みごとは、押している途中の操作のほかを下書きに残して入力欄に戻る
        if (w->kbd == SC_KASK) {
            w->draft = w->kb;
            w->draft.press = (sc_press_t){0};
            close_kbd(w);
            w->field = w->bubble == 0;
        } else if (w->kbd == SC_KSETTING) close_kbd(w);
        else w->field = false;
        break;
    case SC_EV_KB_DOWN: sc_kb_down(&w->kb, e->arg); break;
    case SC_EV_KB_MOVE: sc_kb_move(&w->kb, (sc_dir_t)e->arg); break;
    case SC_EV_KB_HOLD: sc_kb_hold(&w->kb); break;
    case SC_EV_KB_SLIDE: sc_kb_slide(&w->kb, e->arg); break;
    case SC_EV_KB_UP:   // 読みがないときに確定を離したら「決定」。決定できないときは何もしない（字は残る）
        if (sc_kb_is_submit(&w->kb) && can_kbd_submit(w)) {
            if (w->kbd == SC_KASK) a->inbox[a->inbox_len++] = SC_FROM_DEVICE;
            else if (w->kb.text_len > 0) w->n.saves++;
            close_kbd(w);
        } else sc_kb_up(&w->kb);
        break;
    case SC_EV_SLIDE_REPLY: a->inbox[a->inbox_len++] = SC_FROM_DEVICE; break;

    case SC_EV_WIFI_UP: w->wifi = true; break;
    case SC_EV_WIFI_DOWN:   // 上のインターネットと tailnet、遠隔操作もまとめて落ちる
        w->wifi = w->internet = w->tailnet = false;
        drop_remote(w);
        fail_talk(w);
        break;
    case SC_EV_INTERNET_UP: w->internet = true; break;
    case SC_EV_TAILNET_UP: w->tailnet = true; break;
    case SC_EV_TAILNET_DOWN: w->tailnet = false; break;
    case SC_EV_REMOTE_CONNECT: w->remote = true; break;
    case SC_EV_REMOTE_DISCONNECT: drop_remote(w); break;
    case SC_EV_REMOTE_CMD:
        if (w->asleep) go(w, SC_AVATAR, SC_IDLE, false);
        w->req |= REQ(SC_CH_HEAD, SC_SRC_REMOTE);   // スマホが持つのは首だけ
        w->still = 0;   // 見張りの間に首を動かしたら、映像を比べ直す
        break;
    case SC_EV_REMOTE_RELEASE: w->req &= ~req_src_mask(SC_SRC_REMOTE); break;
    case SC_EV_NTP_SYNC: w->time_synced = true; break;
    case SC_EV_SENTRY_START: go(w, SC_AVATAR, SC_SENTRY, false); break;
    case SC_EV_SENTRY_STOP: go(w, SC_AVATAR, SC_IDLE, false); break;
    case SC_EV_SENTRY_FRAME:   // 動いていたものが SC_STALL_CHECKS 回続けて変わらなければ、1 回だけ知らせる
        if (e->ok) { w->still = 0; w->saw_motion = true; break; }
        if (w->still < SC_STALL_CHECKS) w->still++;
        if (w->still == SC_STALL_CHECKS && w->saw_motion && w->internet) { w->saw_motion = false; w->n.stall_alerts++; }
        break;

    case SC_EV_WAKE:
        if (w->provider == SC_PREALTIME) { go(w, SC_AVATAR, SC_TALK, false); break; }
        w->voice.phase = SC_VLISTENING;
        go(w, SC_AVATAR, SC_VCHAT, false);
        break;
    case SC_EV_HEARD:
        a->inbox[a->inbox_len++] = SC_FROM_VOICE;
        w->voice.heard++;
        chat_to(w, SC_VTHINKING);
        break;
    case SC_EV_HEARD_NOTHING: go(w, SC_AVATAR, SC_IDLE, false); break;
    case SC_EV_CHAT_REPLY:   // 読み上げを始められなければ、吹き出しだけにして続きを聞く
        if (!e->ok) w->voice.bannered++;
        chat_to(w, e->ok ? SC_VSPEAKING : SC_VLISTENING);
        break;
    case SC_EV_SPEAK_END:
        if (e->how == SC_END_DONE) w->voice.answered++;
        else w->voice.interrupted++;
        chat_to(w, SC_VLISTENING);
        break;
    case SC_EV_TALK_CONNECTED: w->talk = SC_TLISTENING; break;
    case SC_EV_TALK_CONNECT_FAIL: fail_talk(w); break;
    case SC_EV_USER_SPOKE: w->talk = SC_TRESPONDING; break;
    case SC_EV_RESPONSE_DONE:
    case SC_EV_BARGE_IN: w->talk = SC_TLISTENING; break;
    case SC_EV_TALK_END: go(w, SC_AVATAR, SC_IDLE, false); break;
    case SC_EV_TALK_DROP: fail_talk(w); break;
    case SC_EV_NOTICE: notice_arrive(w); break;
    case SC_EV_DRAIN_QUEUE:
        w->queue--;
        if (e->ok) go(w, SC_AVATAR, SC_ANNOUNCE, false);
        else w->n.bannered++;
        break;
    case SC_EV_ANNOUNCE_END:
        go(w, SC_AVATAR, SC_IDLE, false);
        if (e->how == SC_END_DONE) w->n.spoken++;
        else w->n.interrupted++;
        break;
    case SC_EV_PERSON_FOUND: w->person = true; w->req |= REQ(SC_CH_HEAD, SC_SRC_TRACKER); break;
    case SC_EV_PERSON_LOST: w->person = false; w->req &= ~REQ(SC_CH_HEAD, SC_SRC_TRACKER); break;
    case SC_EV_BEAT_ON: w->req |= REQ(SC_CH_FACE, SC_SRC_BEAT); break;
    case SC_EV_BEAT_OFF: w->req &= ~REQ(SC_CH_FACE, SC_SRC_BEAT); break;
    case SC_EV_TOOL_LEASE_EXPIRE: w->req &= ~req_src_mask(SC_SRC_TOOL); break;

    case SC_EV_TG_ARRIVE:
        if (e->msg == SC_MSG_STOP) a->paused = true;
        else if (e->msg == SC_MSG_RESUME) a->paused = false;
        else if (a->paused) w->n.paused_dropped++;
        else a->inbox[a->inbox_len++] = SC_FROM_TELEGRAM;
        break;
    case SC_EV_CRON_FIRE:
        if (a->paused) w->n.paused_dropped++;
        else if (a->inbox_len >= SC_MAX_INBOX) w->n.inbox_dropped++;
        else a->inbox[a->inbox_len++] = SC_FROM_CRON;
        break;
    case SC_EV_AGENT_START:
        a->source = a->inbox[0];
        for (int i = 1; i < a->inbox_len; i++) a->inbox[i - 1] = a->inbox[i];
        a->inbox_len--;
        a->phase = SC_AWAIT_LLM;
        a->round = 1;
        a->attempt = 1;
        a->pending_len = 0;
        if (a->history_len >= SC_MAX_HISTORY) a->history_len = 0;
        a->turn_start = a->history_len;
        history_push(a, (sc_entry_t){.kind = SC_E_USER});
        a->replies = 0;
        a->result.kind = SC_NO_RESULT;
        break;
    case SC_EV_LLM: f_llm(w, e); break;
    case SC_EV_BACKOFF_ELAPSED: a->phase = SC_AWAIT_LLM; break;
    case SC_EV_RUN_TOOL: f_run_tool(w, e->ran); break;
    case SC_EV_FINISH:   // 返事（文字）は読み上げにも積む。声の会話の返事は、もう喋った
        a->phase = SC_READY;
        if (a->result.kind == SC_REPLIED && a->source != SC_FROM_VOICE) notice_arrive(w);
        break;
    default: return SC_ERR_NOT_ENABLED;
    }
    return SC_OK;
}
