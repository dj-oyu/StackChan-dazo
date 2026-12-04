#include "sc_console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------- 名前の表（Quint の名前 <-> C の値） ----------
static const char *SCREEN[] = {"Boot", "Onboarding", "Avatar", "Settings", "Updating", "SafeMode", "PowerOff"};
static const char *ONBOARD[] = {"OForm", "OTrying", "OFailed"};
static const char *MODE[] = {"Idle", "Talk", "Announce", "Sentry", "VChat"};
static const char *PROVIDER[] = {"PText", "PRealtime"};
static const char *VPHASE[] = {"VIdle", "VListening", "VThinking", "VSpeaking"};
static const char *TALK[] = {"TNone", "TConnecting", "TListening", "TResponding"};
static const char *BATTERY[] = {"BOk", "BLow", "BCritical"};
static const char *HOW[] = {"EndDone", "EndTouch", "EndFail"};
static const char *CHANNEL[] = {"Head", "Led", "Face"};
static const char *REQSRC[] = {"Remote", "Tool", "Status", "Tracker", "IdleAnim", "Beat"};
static const char *SOURCE[] = {"FromTelegram", "FromCron", "FromVoice", "FromDevice"};
static const char *KBD[] = {"KOff", "KSetting", "KAsk"};
static const char *LOGVIEW[] = {"LOff", "LBrief", "LAll"};
static const char *OUTFIT[] = {"Bare", "Hacker"};
static const char *LAYER[] = {"MKana", "MAlpha", "MDigit"};
static const char *DIR[] = {"DC", "DL", "DU", "DR", "DD"};
static const char *MSG[] = {"Chat", "CmdStop", "CmdResume"};
static const char *KIND[] = {"Motion", "Photo", "Sound", "CronSet", "Memory", "WearBare", "WearHacker"};
static const char *OUTCOME[] = {"TOk", "TBadArgs", "TUnknown", "TDenied", "TBusy", "TFail", "TTimeout"};
static const char *LLM[] = {"RText", "RTools", "RTruncated", "ErrRetryable", "ErrFatal", "ErrParse", "RRateLimited", "RPaused"};
static const char *PHASE[] = {"Ready", "AwaitLlm", "Backoff", "RunTool", "Done"};
static const char *FAIL[] = {"FTruncated", "FRejected", "FBadResponse", "FRateLimited", "FUnreachable", "FMaxRounds"};
static const char *MOOD[] = {"Calm", "Thinking", "Replying", "Sorry"};
static const char *ARENA[] = {"ANone", "ATts", "AStt", "AListen", "ACamera", "ARealtime"};
static const char *EVENT[] = {
    "powerOn", "bootDone", "markHealthy", "crash",
    "onboardSubmit", "onboardResult", "onboardRetry", "onboardSkip",
    "guideNext", "guidePrev",
    "safeRetry", "factoryReset", "settingsOpen", "settingsClose", "settingsReboot", "outfitNext", "providerNext",
    "logOpen", "logSwitch", "logScroll", "logClose", "bubbleShow",
    "otaStart", "otaDone", "batteryTo", "sleep", "touch",
    "kbdSetting", "kbdAsk", "kbdCancel",
    "kbDown", "kbMove", "kbHold", "kbSlide", "kbUp",
    "wifiUp", "wifiDown", "internetUp", "internetDown",
    "tailnetUp", "tailnetDown", "remoteConnect", "remoteDisconnect",
    "remoteCmd", "remoteRelease", "ntpSync", "sentryStart", "sentryStop", "sentryFrame",
    "wake", "heard", "heardNothing", "chatReply", "speakEnd", "talkConnected", "talkConnectFail", "userSpoke", "responseDone",
    "bargeIn", "talkEnd", "talkDrop", "voiceCall", "voiceToolRun",
    "noticeIn", "drainQueue", "announceEnd", "personFound", "personLost",
    "beatOn", "beatOff", "toolLeaseExpire",
    "tgArrive", "cronFire", "agentStart", "llm", "backoffElapsed",
    "runTool", "finish",
};
_Static_assert(sizeof(EVENT) / sizeof(EVENT[0]) == SC_EV_COUNT, "EVENT table must match sc_event_kind_t");
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int lookup(const char *const *tab, int n, const char *s) {
    for (int i = 0; s && i < n; i++)
        if (strcmp(tab[i], s) == 0) return i;
    return -1;
}

// ---------- JSON ----------
static const char *b(bool v) { return v ? "true" : "false"; }

static void dump_call(const sc_call_t *c) { printf("{\"id\":%d,\"kind\":\"%s\"}", (int)c->id, KIND[c->kind]); }

static void dump_entry(const sc_entry_t *e) {
    switch (e->kind) {
    case SC_E_USER: printf("\"EUser\""); break;
    case SC_E_TEXT: printf("\"EText\""); break;
    case SC_E_TOOL_USE: printf("{\"EToolUse\":"); dump_call(&e->call); printf("}"); break;
    case SC_E_TOOL_RESULT:
        printf("{\"EToolResult\":{\"id\":%d,\"isError\":%s,\"outcome\":\"%s\"}}",
               (int)e->result_id, b(e->is_error), OUTCOME[e->outcome]);
        break;
    }
}

static void dump_owner(const char *key, int o) {
    if (o == SC_NO_OWNER) printf("\"%s\":\"NoOwner\"", key);
    else printf("\"%s\":{\"Owner\":\"%s\"}", key, REQSRC[o]);
}

// JSON の文字列を 1 つ出す。Quint の文字列には " と \ を書けないので、仕様と同じ <dq> と <bs> にする
static void put_str(const char *s, int n) {
    putchar('"');
    for (int i = 0; i < n; i++) {
        if (s[i] == '"') fputs("<dq>", stdout);
        else if (s[i] == '\\') fputs("<bs>", stdout);
        else putchar(s[i]);
    }
    putchar('"');
}
static void put_cstr(const char *s) { put_str(s, (int)strlen(s)); }

// UTF-8 の文字列を、1 字ずつの JSON の文字列の列にする（仕様の List[str] と同じ形）
static void dump_chars(const char *s) {
    printf("[");
    for (int o = 0; s[o]; o += sc_kb_utf8_len(s[o])) {
        if (o) putchar(',');
        put_str(s + o, sc_kb_utf8_len(s[o]));
    }
    printf("]");
}

// 仕様の canList: sc_can が許す遷移と引数。引数のない遷移は 0。列挙型は表の番号、llm の 10〜13 は道具の数 0〜3 の RTools
static void dump_can(const sc_world_t *w) {
    static const int LOG[] = {-2, -1, 0, 1, 2}, BUBBLE[] = {0, 1, SC_BUBBLE_MAX, SC_BUBBLE_MAX + 1}, ITEM[] = {-1, 0, 1, 2, 3, 4, 5, 6},
                     CELL[] = {-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, SLIDE[] = {-3, -2, -1, 0, 1, 2, 3},
                     LLMS[] = {0, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13}, ENUM[] = {0, 1, 2, 3, 4, 5, 6, 7}, ZERO[] = {0};
    _Static_assert(N(ITEM) == SC_SETTING_ITEMS + 2, "kbdSetting は -1 から SETTING_ITEMS まで");
    printf(",\"can\":[");
    bool first = true;
    for (int k = 0; k < SC_EV_COUNT; k++) {
        const int *xs = ZERO;
        int n = 1;
        switch (k) {
        case SC_EV_LOG_SCROLL: xs = LOG, n = N(LOG); break;
        case SC_EV_BUBBLE_SHOW: xs = BUBBLE, n = N(BUBBLE); break;
        case SC_EV_KBD_SETTING: xs = ITEM, n = N(ITEM); break;
        case SC_EV_KB_DOWN: xs = CELL, n = N(CELL); break;
        case SC_EV_KB_SLIDE: xs = SLIDE, n = N(SLIDE); break;
        case SC_EV_LLM: xs = LLMS, n = N(LLMS); break;
        case SC_EV_BATTERY_TO: case SC_EV_TG_ARRIVE: xs = ENUM, n = 3; break;
        case SC_EV_KB_MOVE: xs = ENUM, n = 5; break;
        case SC_EV_VOICE_TOOL_RUN: case SC_EV_RUN_TOOL: xs = ENUM, n = 7; break;
        case SC_EV_VOICE_CALL: xs = ENUM, n = (int)N(KIND); break;
        }
        for (int i = 0; i < n; i++) {
            sc_event_t e = {0};
            e.kind = (sc_event_kind_t)k;
            e.arg = xs[i];
            e.battery = (sc_battery_t)xs[i];
            e.msg = (sc_tg_msg_t)xs[i];
            e.kind_arg = (sc_tool_kind_t)xs[i];
            e.ran = (sc_tool_outcome_t)xs[i];
            if (k == SC_EV_LLM) e.llm = xs[i] < 10 ? (sc_llm_kind_t)xs[i] : SC_R_TOOLS, e.tools_len = xs[i] < 10 ? 0 : xs[i] - 10;
            if (!sc_can(w, &e)) continue;
            printf("%s[\"%s\",%d]", first ? "" : ",", EVENT[k], xs[i]);
            first = false;
        }
    }
    printf("]");
}

// 仕様の observe(w) と同じもの
static void dump_obs(const sc_world_t *w) {
    printf(",\"obs\":{");
    dump_owner("head", sc_owner_of(w->req, SC_CH_HEAD));
    printf(",");
    dump_owner("led", sc_owner_of(w->req, SC_CH_LED));
    printf(",");
    dump_owner("face", sc_owner_of(w->req, SC_CH_FACE));
    printf(",\"mood\":\"%s\",\"arena\":\"%s\",\"voiceTools\":[", MOOD[sc_mood(&w->ag)], ARENA[sc_arena_owner(w->res)]);
    bool first = true;
    for (int k = 0; k < N(KIND); k++)
        if (sc_voice_ok((sc_tool_kind_t)k)) { printf("%s\"%s\"", first ? "" : ",", KIND[k]); first = false; }
    printf("],\"kbCells\":[");
    for (int c = 0; c < SC_KB_CELLS; c++) {
        if (c) putchar(',');
        put_cstr(sc_kb_shown(&w->kb, c));
    }
    printf("],\"kbInner\":[");
    for (int d = SC_DC; d <= SC_DD; d++) {
        if (d) putchar(',');
        put_cstr(sc_kb_inner(&w->kb, (sc_dir_t)d));
    }
    printf("],\"kbHints\":[");
    for (int c = 0; c < SC_KB_CELLS; c++) {
        printf("%s[", c ? "," : "");
        for (int d = SC_DL; d <= SC_DD; d++) {
            if (d != SC_DL) putchar(',');
            put_cstr(sc_kb_hint(&w->kb, c, (sc_dir_t)d));
        }
        putchar(']');
    }
    int32_t from, to;
    sc_kb_selection(&w->kb, &from, &to);
    printf("],\"kbLitCell\":%d,\"kbLitInner\":%d,\"kbSel\":[%d,%d],\"kbCand\":", (int)sc_kb_lit_cell(&w->kb),
           (int)sc_kb_lit_inner(&w->kb), (int)from, (int)to);
    dump_chars(w->kb.cand);
    dump_can(w);
    printf("}}\n");
}

// 仕様の kb（spec/kbd.qnt の Kb）と同じ形
static void dump_kb(const char *name, const sc_kb_t *kb) {
    printf("\"%s\":{\"mode\":\"%s\",\"text\":", name, LAYER[kb->mode]);
    dump_chars(kb->text);
    printf(",\"cur\":%d,\"pre\":", (int)kb->cur);
    dump_chars(kb->pre);
    printf(",\"okuri\":%d,\"conv\":%s,\"sel\":%d,\"press\":", (int)kb->okuri, b(kb->conv), (int)kb->sel);
    const sc_press_t *p = &kb->press;
    if (p->kind == SC_PNONE) printf("\"PNone\"");
    else if (p->kind == SC_PKEY) printf("{\"PKey\":{\"cell\":%d,\"dir\":\"%s\"}}", (int)p->cell, DIR[p->dir]);
    else
        printf("{\"PHold\":{\"anchor\":%d,\"base\":%d,\"cell\":%d,\"phase\":\"%s\"}}", (int)p->anchor,
               (int)p->base, (int)p->cell, p->phase == SC_GROWING ? "Growing" : "Armed");
    printf("},");
}

void sc_console_dump(const sc_world_t *w) {
    printf("{\"w\":{\"screen\":\"%s\",\"onboard\":\"%s\",\"asleep\":%s,\"overlay\":%s,\"guide\":%d,\"kbd\":\"%s\",",
           SCREEN[w->screen], ONBOARD[w->onboard], b(w->asleep), b(w->overlay), (int)w->guide, KBD[w->kbd]);
    dump_kb("kb", &w->kb);
    printf("\"kbdItem\":%d,\"field\":%s,", (int)w->kbd_item, b(w->field));
    dump_kb("draft", &w->draft);
    printf("\"log\":\"%s\",\"logBack\":%d,\"bubble\":%d,\"outfit\":\"%s\",\"provider\":\"%s\",", LOGVIEW[w->log],
           (int)w->log_back, (int)w->bubble, OUTFIT[w->outfit], PROVIDER[w->provider]);
    const sc_voice_t *v = &w->voice;
    printf("\"voice\":{\"phase\":\"%s\",\"n\":{\"heard\":%d,\"answered\":%d,\"interrupted\":%d,\"bannered\":%d,\"abandoned\":%d}},",
           VPHASE[v->phase], (int)v->heard, (int)v->answered, (int)v->interrupted, (int)v->bannered, (int)v->abandoned);
    printf("\"configured\":%s,\"healthy\":%s,\"bootFailures\":%d,\"otaPending\":%s,\"runningNew\":%s,",
           b(w->configured), b(w->healthy), (int)w->boot_failures, b(w->ota_pending), b(w->running_new));
    printf("\"battery\":\"%s\",\"timeSynced\":%s,\"cronCount\":%d,", BATTERY[w->battery], b(w->time_synced),
           (int)w->cron_count);
    printf("\"wifi\":%s,\"internet\":%s,\"tailnet\":%s,\"remote\":%s,", b(w->wifi), b(w->internet),
           b(w->tailnet), b(w->remote));
    printf("\"mode\":\"%s\",\"res\":{\"wakenet\":%s,\"tracker\":%s,\"idleMotion\":%s,\"beat\":%s,"
           "\"realtime\":%s,\"tts\":%s,\"stt\":%s,\"display\":%s,\"camera\":%s},",
           MODE[w->mode], b(w->res.wakenet), b(w->res.tracker), b(w->res.idle_motion), b(w->res.beat),
           b(w->res.realtime), b(w->res.tts), b(w->res.stt), b(w->res.display), b(w->res.camera));
    printf("\"talk\":\"%s\",\"voiceCall\":[", TALK[w->talk]);
    if (w->voice_call_len) dump_call(&w->voice_call);
    printf("],\"queue\":%d,\"person\":%s,\"still\":%d,\"sawMotion\":%s,\"req\":[", (int)w->queue, b(w->person),
           (int)w->still, b(w->saw_motion));
    bool first = true;
    for (int ch = 0; ch < SC_CH_COUNT; ch++)
        for (int s = 0; s < SC_SRC_COUNT; s++)
            if (w->req & (1u << (ch * SC_SRC_COUNT + s))) {
                printf("%s[\"%s\",\"%s\"]", first ? "" : ",", CHANNEL[ch], REQSRC[s]);
                first = false;
            }
    const sc_agent_t *a = &w->ag;
    printf("],\"ag\":{\"phase\":\"%s\",\"source\":\"%s\",\"round\":%d,\"attempt\":%d,\"pending\":[",
           PHASE[a->phase], SOURCE[a->source], (int)a->round, (int)a->attempt);
    for (int i = 0; i < a->pending_len; i++) { if (i) printf(","); dump_call(&a->pending[i]); }
    printf("],\"history\":[");
    for (int i = 0; i < a->history_len; i++) { if (i) printf(","); dump_entry(&a->history[i]); }
    printf("],\"turnStart\":%d,\"replies\":%d,\"result\":", (int)a->turn_start, (int)a->replies);
    if (a->result.kind == SC_NO_RESULT) printf("\"NoResult\"");
    else if (a->result.kind == SC_REPLIED) printf("\"Replied\"");
    else printf("{\"Failed\":\"%s\"}", FAIL[a->result.reason]);
    printf(",\"paused\":%s,\"inbox\":[", b(a->paused));
    for (int i = 0; i < a->inbox_len; i++) printf("%s\"%s\"", i ? "," : "", SOURCE[a->inbox[i]]);
    printf("]},\"execs\":[");
    for (int i = 0; i < w->execs_len; i++) {
        const sc_exec_t *x = &w->execs[i];
        printf("%s{\"id\":%d,\"kind\":\"%s\",\"outcome\":\"%s\",\"source\":\"%s\",\"mode\":\"%s\",\"screen\":\"%s\"}",
               i ? "," : "", (int)x->id, KIND[x->kind], OUTCOME[x->outcome], SOURCE[x->source], MODE[x->mode],
               SCREEN[x->screen]);
    }
    const sc_counters_t *n = &w->n;
    printf("],\"nextId\":%d,\"n\":{\"fired\":%d,\"spoken\":%d,\"interrupted\":%d,\"bannered\":%d,"
           "\"injected\":%d,\"dropped\":%d,\"inboxDropped\":%d,\"pausedDropped\":%d,\"lostTurns\":%d,"
           "\"talkFailed\":%d,\"cancelledCalls\":%d,\"stallAlerts\":%d,\"saves\":%d}}",
           (int)w->next_id, (int)n->fired, (int)n->spoken, (int)n->interrupted, (int)n->bannered,
           (int)n->injected, (int)n->dropped, (int)n->inbox_dropped, (int)n->paused_dropped,
           (int)n->lost_turns, (int)n->talk_failed, (int)n->cancelled_calls, (int)n->stall_alerts, (int)n->saves);
    dump_obs(w);
}

void sc_console_dict(sc_kb_t *kb) {
    static const char *const ARI[] = {"書", "欠"}, *const NASI[] = {"漢字", "感じ"};
    int32_t stem = sc_kb_stem(kb), n = stem > sc_kb_utf8_len(kb->pre[0]) ? 2 : 0;
    const char *word = kb->sel >= n ? "" : stem < kb->pre_bytes ? ARI[kb->sel] : NASI[kb->sel];
    sc_kb_offer(kb, word, (int32_t)strlen(word), n);
}

// 実機では、設定を打っている間のことは何も出さない（押したキー・断ったこと・回数からも、打った字が分かるため）
bool sc_console_report(const sc_world_t *w, sc_kbd_t was, bool ok, bool device) {
    if (device && (was == SC_KSETTING || w->kbd == SC_KSETTING)) return false;
    if (ok) sc_console_dump(w);
    else printf("{\"error\":\"not_enabled\"}\n");
    return ok;
}

// ---------- 入力 ----------
sc_line_t sc_console_parse(char *line, sc_event_t *e, bool *configured, sc_outfit_t *outfit, sc_provider_t *provider) {
    char *tok[16];
    int nt = 0;
    char *save = NULL;
    for (char *p = strtok_r(line, " \r\n", &save); p && nt < 16; p = strtok_r(NULL, " \r\n", &save)) tok[nt++] = p;
    if (nt == 0) return SC_LINE_EMPTY;
    if (strcmp(tok[0], "init") == 0) {
        int o = nt > 2 ? lookup(OUTFIT, N(OUTFIT), tok[2]) : SC_BARE;
        int p = nt > 3 ? lookup(PROVIDER, N(PROVIDER), tok[3]) : SC_PTEXT;
        if (o < 0 || p < 0) return SC_LINE_BAD;
        *configured = nt > 1 && strcmp(tok[1], "1") == 0;
        *outfit = (sc_outfit_t)o;
        *provider = (sc_provider_t)p;
        return SC_LINE_INIT;
    }
    // 手で打つときのために、後ろの引数は省略できる（それぞれの表の最初の値になる）
    static const char *const DEFAULTS[10] = {NULL, "0", "BOk", "EndDone", "Chat", "Motion", "TOk", "RText", "0", "0"};
    for (; nt < 10; nt++) tok[nt] = (char *)DEFAULTS[nt];
    int v[8] = {
        lookup(EVENT, N(EVENT), tok[0]), strcmp(tok[1], "1") == 0, lookup(BATTERY, N(BATTERY), tok[2]),
        lookup(HOW, N(HOW), tok[3]),     lookup(MSG, N(MSG), tok[4]), lookup(KIND, N(KIND), tok[5]),
        lookup(OUTCOME, N(OUTCOME), tok[6]), lookup(LLM, N(LLM), tok[7]),
    };
    for (int i = 0; i < 8; i++)
        if (v[i] < 0) return SC_LINE_BAD;
    memset(e, 0, sizeof *e);
    e->kind = (sc_event_kind_t)v[0];
    e->ok = v[1];
    e->battery = (sc_battery_t)v[2];
    e->how = (sc_announce_end_t)v[3];
    e->msg = (sc_tg_msg_t)v[4];
    e->kind_arg = (sc_tool_kind_t)v[5];
    e->ran = (sc_tool_outcome_t)v[6];
    e->llm = (sc_llm_kind_t)v[7];
    e->arg = atoi(tok[8]);
    e->tools_len = atoi(tok[9]);
    if (e->tools_len < 0 || e->tools_len > SC_MAX_TOOLS_PER_RESP || 10 + e->tools_len > nt) return SC_LINE_BAD;
    for (int i = 0; i < e->tools_len; i++) {
        int k = lookup(KIND, N(KIND), tok[10 + i]);
        if (k < 0) return SC_LINE_BAD;
        e->tools[i] = (sc_tool_kind_t)k;
    }
    return SC_LINE_EVENT;
}
