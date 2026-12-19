#include "brain/brain.h"
#include "producer.h"
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zc_json.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "zclaw.h"

static const char *TAG = "brain", *NOTE = "sc";   // NOTE の行は、ログ画面の要点に出る（apps/log.h）。会話の文は入れない
static constexpr size_t kReplyMax = 128 * 1024, kTelegramMax = 4095, kUserMax = ZCLAW_TEXT_MAX + 64;
static constexpr size_t kChatMax = 256 * 1024, kTextMax = 16 * 1024, kChatSpare = 64 * 1024;   // 会話の置き場（頭・履歴・尻）と、返事の文。Web の結果も履歴に入る
static BrainPorts s_ports;
static const sc_world_t *s_w;
static constexpr size_t kSpeechMax = 24 * 1024, kScriptMax = 16 * 1024;
static char *s_speech, *s_script;   // 読み上げる文（スライドの話す文と返事をつないだもの）/ このターンで出したスライドの話す文。なければ ""
static bool s_again;                      // 前のスライドの見せ直し。話す文だけを読み、返事の文は付けない
static Chat s_chat;

static void *psram_alloc(size_t n) { return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT); }
// JSON を読み書きする置き場は、16 バイトに揃え、大きさを 16 の倍数にする（jscan の 4.7）
static char *aligned_alloc16(size_t n) { return (char *)heap_caps_aligned_alloc(16, n, MALLOC_CAP_SPIRAM); }

// ---------- 通信のタスク ----------
struct Job {
    enum { LISTEN, ASK, SEND } kind;
    char *text;   // ASK は会話の置き場を指す（持たない）。SEND は free で消す
    bool owned = false;   // 写真を含む ASK の一時領域
};
static QueueHandle_t s_jobs;
static char *s_body;                     // ASK の返事。s_net が DONE の間だけ、主のタスクが読む
static zclaw_result_t s_result;
static int s_status;
static std::atomic<int> s_net;           // NET_IDLE → （送る）NET_BUSY → （返事が来た）NET_DONE → NET_IDLE
enum { NET_IDLE, NET_BUSY, NET_DONE };

static void worker(void *) {
    Job j;
    for (;;) {
        xQueueReceive(s_jobs, &j, portMAX_DELAY);
        if (j.kind == Job::LISTEN) {
            if (!zclaw_listen()) ESP_LOGW(TAG, "Telegram を受けられない（設定がないか、メモリが足りない）");
        } else if (j.kind == Job::ASK) {
            s_status = -1;
            int64_t t0 = esp_timer_get_time();
            s_result = zclaw_ask(j.text, s_body, kReplyMax, &s_status);
            if (j.owned) free(j.text);
            int ds = (int)((esp_timer_get_time() - t0) / 100000);   // 0.1 秒の数
            if (s_result == ZCLAW_NO_REPLY) ESP_LOGW(NOTE, "Claude と通信できなかった（%d.%d 秒）", ds / 10, ds % 10);
            else if (s_status > 0) ESP_LOG_LEVEL(s_status == 200 ? ESP_LOG_INFO : ESP_LOG_WARN, NOTE, "Claude から返事（HTTP %d、%d.%d 秒）", s_status, ds / 10, ds % 10);
            s_net = NET_DONE;
        } else {
            for (char *p = j.text; *p;) {   // 長い返事は分けて送る
                size_t n = chat_chunk(p, kTelegramMax);
                char keep = p[n];
                p[n] = '\0';
                if (!zclaw_send(p)) ESP_LOGW(TAG, "Telegram に返事を送れなかった");
                p[n] = keep;
                p += n;
            }
            free(j.text);
        }
    }
}

static bool submit(const Job &j) { return xQueueSend(s_jobs, &j, 0) == pdTRUE; }

// ---------- 返事を渡す ----------
static void deliver(sc_source_t to, const char *text) {
    if (to == SC_FROM_DEVICE || to == SC_FROM_VOICE) {   // 本体で頼まれた返事は、吹き出しとコンソールに出す
        s_ports.show(text);
        jw w;   // 1 回目で長さを数え、ちょうどの置き場に書く
        jw_init(&w, nullptr, 0);
        jw_obj(&w); jw_key(&w, "reply"); jw_str(&w, text); jw_obj_end(&w);
        char *s = (char *)psram_alloc(w.len + 1);
        if (s) {
            jw_init(&w, s, w.len + 1);
            jw_obj(&w); jw_key(&w, "reply"); jw_str(&w, text); jw_obj_end(&w);
        }
        printf("%s\n", s && jw_end(&w) >= 0 ? s : "{\"reply\":\"\"}");
        fflush(stdout);
        free(s);
        return;
    }
    char *copy = (char *)psram_alloc(strlen(text) + 1);
    if (!copy) return;
    strcpy(copy, text);
    if (submit({Job::SEND, copy})) return;
    ESP_LOGW(TAG, "返事を送る順番待ちがいっぱい");
    free(copy);
}

static const char *failure(sc_fail_reason_t why) {
    static char http[96];
    switch (why) {
    case SC_F_TRUNCATED: return "返事が長くなりすぎて、途中で切れちゃった。短く聞いてみて。";
    case SC_F_BAD_RESPONSE: return "返事をうまく読めなかった。もう一度話しかけてみて。";
    case SC_F_RATE_LIMITED: return "たくさん話しすぎたみたい。少し時間をおいて、また話しかけて。";
    case SC_F_UNREACHABLE: return "Claude につながらなかった。ネットにつながっているか確かめて、あとでもう一度話しかけて。";
    case SC_F_MAX_ROUNDS: return "何度も試したけど、終わらなかった。頼み方を変えてみて。";
    case SC_F_REJECTED: break;
    }
    if (s_chat.refused) return "ごめんね、そのお願いには答えられないんだ。";
    if (s_result == ZCLAW_NO_KEY) return "Claude の API キーがまだ入っていないよ。設定画面で入れてから、再起動してね。";
    if (s_status == 401 || s_status == 403) return "Claude の API キーが使えなかった。キーを確かめてね。";
    if (s_status == 402 || s_status == 429) return "Claude の利用上限か残高のせいで、使えないみたい。Claude Console で確かめてね。";
    snprintf(http, sizeof http, "Claude に断られた（HTTP %d）。", s_status);
    return http;
}

// ---------- 受け取った文。仕様の受信キュー（inbox）と同じ順番・同じ数 ----------
static char (*s_text)[ZCLAW_TEXT_MAX];   // SC_MAX_INBOX 件
static char *s_user;                     // 送る文（kUserMax バイト）
static int s_texts;

static char *s_photos[SC_MAX_INBOX], *s_photo;
static void drop_photo() { free(s_photo); s_photo = nullptr; }

static void push_text(const char *text, char *photo = nullptr) {
    if (s_texts == SC_MAX_INBOX) { free(photo); return; }
    s_photos[s_texts] = photo;
    size_t n = chat_chunk(text, ZCLAW_TEXT_MAX - 1);
    memcpy(s_text[s_texts], text, n);
    s_text[s_texts++][n] = '\0';
}
void brain_typed(const char *text, char *photo) { push_text(text, photo); }

static void match_inbox() {   // 再起動や、口から打ったイベントで、数がずれることがある
    while (s_texts > s_w->ag.inbox_len) free(s_photos[--s_texts]);
    while (s_texts < s_w->ag.inbox_len) push_text("（文のないメッセージ）");
}

static void receive() {
    static char *msg;
    static bool have;
    if (!msg) msg = (char *)psram_alloc(ZCLAW_TEXT_MAX);
    if (!have) have = msg && zclaw_receive(msg);
    if (!have) return;
    sc_event_t e = {};
    e.kind = SC_EV_TG_ARRIVE;
    e.msg = strcmp(msg, "/stop") == 0 ? SC_MSG_STOP : strcmp(msg, "/resume") == 0 ? SC_MSG_RESUME : SC_MSG_CHAT;
    if (!sc_can(s_w, &e)) return;   // 受け取れるようになるまで、持っておく
    have = false;
    int before = s_w->ag.inbox_len;
    s_ports.post(&e);
    if (s_w->ag.inbox_len > before) push_text(msg);
    else if (e.msg == SC_MSG_RESUME) deliver(SC_FROM_TELEGRAM, "再開したよ。話しかけてね。");
    else deliver(SC_FROM_TELEGRAM, "今は止まっているよ。/resume で再開するよ。");
}

// ---------- 1 ターン ----------
static bool s_turn;          // 今のターンは、ここで始めたもの（口からイベントで始めたターンには手を出さない）
static bool s_asked;         // 今の AwaitLlm で、もう送った
static bool s_looking;       // 出した絵の写真を待っている
static bool s_composing;     // 曲を頼んで、断られないかを見ている
static int64_t s_retry_at;

static void post(sc_event_kind_t kind) {
    sc_event_t e = {};
    e.kind = kind;
    s_ports.post(&e);
}

static int64_t s_producer_until;
static Setlist s_set;
void brain_producer_link(bool live) {
    if (!brain_producer_live() || !live) s_set = Setlist{};
    s_producer_until = live ? esp_timer_get_time() + 4000000 : 0;
}
bool brain_producer_live() { return esp_timer_get_time() < s_producer_until; }

static void start_turn() {
    if (s_w->ag.inbox_len == 0) return;
    size_t n = strlen(s_text[0]);
    snprintf(s_user, kUserMax, "%s%s", s_text[0], n + 4 >= ZCLAW_TEXT_MAX ? "\n（長いので、ここで切れた）" : "");
    memmove(s_text[0], s_text[1], (size_t)--s_texts * ZCLAW_TEXT_MAX);
    s_photo = s_photos[0];
    memmove(s_photos, s_photos + 1, s_texts * sizeof *s_photos);
    s_photos[s_texts] = nullptr;
    post(SC_EV_AGENT_START);
    if (s_w->ag.source != SC_FROM_DEVICE || s_w->ag.phase != SC_AWAIT_LLM) drop_photo();
    s_turn = s_w->ag.phase == SC_AWAIT_LLM;
    s_asked = s_looking = s_composing = false;
    if (s_script) *s_script = '\0';
    s_again = false;
    if (!s_turn) return;
    ESP_LOGI(NOTE, "頼みごとを受けた（%s）", s_w->ag.source == SC_FROM_DEVICE ? "本体" : s_w->ag.source == SC_FROM_VOICE ? "声" : "Telegram");
    int w, h;
    s_ports.screen(&w, &h);
    s_chat.producer = brain_producer_live() && s_w->ag.source == SC_FROM_DEVICE;
    chat_screen(&s_chat, w, h, s_ports.music_ready());
    chat_begin(&s_chat, s_user, s_w->ag.turn_start == 0);
}

static void got(sc_event_t e) {
    s_asked = false;
    s_ports.post(&e);
    if (s_w->ag.phase != SC_BACKOFF) drop_photo();
    if (s_w->ag.phase == SC_BACKOFF) s_retry_at = esp_timer_get_time() + (2000LL << (s_w->ag.attempt - 2)) * 1000;   // 2 秒、4 秒
}

static void await_llm() {
    sc_event_t e = {};
    e.kind = SC_EV_LLM;
    e.llm = SC_R_ERR_RETRYABLE;
    if (!s_asked && s_w->internet) {
        if (s_net != NET_IDLE) return;   // 前のターンの返事を待っている（来たら捨てる）
        char *tmp = s_photo ? aligned_alloc16(kChatMax) : nullptr;
        const char *req = s_photo ? chat_photo_request(&s_chat, s_user, s_photo, tmp, kChatMax)
                                  : chat_request(&s_chat);   // 会話の置き場の先頭。送り終わるまで、置き場に書かない
        if (!req) {
            free(tmp);
            ESP_LOGW(NOTE, "会話が長くなりすぎて、送れなかった");
            e.llm = SC_R_ERR_PARSE;
            got(e);
            return;
        }
        s_net = NET_BUSY;
        ESP_LOGI(NOTE, "Claude に送る（%d 回目）", (int)s_w->ag.attempt);
        s_asked = submit({Job::ASK, (char *)req, tmp != nullptr});
        if (s_asked) return;
        free(tmp);
        s_net = NET_IDLE;
    } else if (s_asked && s_net != NET_DONE) {
        return;
    } else if (s_asked) {
        if (s_w->internet) {   // オフラインのときは、届いていても仕様どおり送り直す
            if (s_result == ZCLAW_DONE) e.llm = chat_accept(&s_chat, s_status, s_body, strlen(s_body));
            else if (s_result == ZCLAW_NO_KEY) e.llm = SC_R_ERR_FATAL;
            else if (s_result == ZCLAW_LIMIT) e.llm = SC_R_RATE_LIMITED;
            else if (s_result == ZCLAW_TOO_LARGE) e.llm = SC_R_ERR_PARSE;
        }
        if (s_result == ZCLAW_DONE && e.llm == SC_R_ERR_PARSE) {
            static char shape[200];
            chat_shape(s_body, strlen(s_body), shape, sizeof shape);
            ESP_LOGW(TAG, "読めなかった返事の形: %s", shape);
        }
        s_net = NET_IDLE;
        if (e.llm == SC_R_TOOLS) e.tools_len = s_chat.calls;
        if (e.llm == SC_R_PAUSED) ESP_LOGI(NOTE, "Web で調べている途中。続きを頼む");
        for (int i = 0; i < e.tools_len; i++) {   // 知らない名前は Motion として TUnknown、引数がおかしい服は TBadArgs で返す
            const ChatCall &c = s_chat.call[i];
            e.tools[i] = c.tool == CHAT_DRAW || c.tool == CHAT_MUSIC || c.tool == CHAT_PRODUCE ? SC_K_DRAW : c.tool != CHAT_OUTFIT ? SC_K_MOTION : c.value == SC_HACKER ? SC_K_WEAR_HACKER : SC_K_WEAR_BARE;
        }
        ESP_LOGI(TAG, "llm: result=%d status=%d → %d", s_result, s_status, e.llm);
    }
    got(e);
}

static void run_tool() {
    int i = s_chat.calls - s_w->ag.pending_len;
    if (i < 0 || i >= s_chat.calls) { s_turn = false; return; }   // 口からのイベントで、ずれた
    const ChatCall &c = s_chat.call[i];
    sc_event_t e = {};
    e.kind = SC_EV_RUN_TOOL;
    e.ran = c.tool == CHAT_UNKNOWN ? SC_TUNKNOWN : c.value < 0 ? SC_TBADARGS : SC_TOK;
    static char drawn[512];
    const char *jpeg = nullptr;
    size_t jpeg_len = 0;
    if (s_looking) {   // 写真が届くか、あきらめるまで、ここで待つ（主のタスクは止めない）
        const DrawShot shot = s_ports.shot(&jpeg, &jpeg_len);
        if (shot == SHOT_WAIT) return;
        s_looking = false;
        e.ran = SC_TOK;   // 絵は出ている
        const bool room = s_chat.w.cap - s_chat.w.len > jpeg_len + kChatSpare;   // このあとの返事が入る分は残す
        snprintf(drawn + strlen(drawn), sizeof drawn - strlen(drawn), shot == SHOT_NONE ? "ただし、写真は撮れなかった。" : !room ? "ただし、会話が長くなったので、写真は付けられない。"
                                                                                                  : shot == SHOT_MOMENTS ? "画面の写真を付けた。0.3、1.6、3.1、5.3 秒の絵を、左上から順に並べたもの。"
                                                                                                  : "画面の写真を付けた。");
        if (shot == SHOT_NONE || !room) jpeg = nullptr;
    } else if (c.tool == CHAT_DRAW) {   // 絵は仕様の検査（precheck）に止められないので、先に出してから結果を渡す。画面がなければ、ないツールと同じ
        js_val name, input;
        const DrawResult r = chat_call(&s_chat, i, &name, &input) ? s_ports.draw(input, drawn, sizeof drawn) : DRAW_BAD;
        e.ran = r == DRAW_OK ? SC_TOK : r == DRAW_BAD ? SC_TBADARGS : SC_TUNKNOWN;
        if (r == DRAW_OK && *s_ports.script() && s_script) {
            strlcpy(s_script, s_ports.script(), kScriptMax);
            s_again = js_type(js_get(input, "page")) == JS_NUM;
        }
        s_looking = r == DRAW_OK && js_is_true(js_get(input, "look"));
        if (s_looking) return;
    }
    Setlist cue = s_set;
    if (c.tool == CHAT_PRODUCE) {
        js_val name, input;
        e.ran = !brain_producer_live() ? SC_TUNKNOWN :
            chat_call(&s_chat,i,&name,&input) && cue.update(input) ? SC_TOK : SC_TBADARGS;
    }
    if (c.tool == CHAT_MUSIC) {   // 絵と同じく、仕様には結果だけを渡す
        js_val name, input;
        const int r = s_composing ? s_ports.music(nullptr, drawn, sizeof drawn) : chat_call(&s_chat, i, &name, &input) ? s_ports.music(&input, drawn, sizeof drawn) : 1;
        s_composing = r == 2;
        if (s_composing) return;
        e.ran = r ? SC_TBADARGS : SC_TOK;
    }
    s_ports.post(&e);
    sc_tool_outcome_t o = s_w->execs[s_w->execs_len - 1].outcome;   // 仕様が決めた結果。TOk のときだけ動く
    const char *text = "動かせなかった。";
    if (c.tool == CHAT_PRODUCE && o == SC_TOK) {
        s_set = cue;
        char hex[97] = {};
        for (size_t j=0; cue.title[j]; ++j) snprintf(hex+2*j,3,"%02x",(unsigned char)cue.title[j]);
        printf("\n@produce %d %d %s\n",cue.mood,cue.energy,hex);
        fflush(stdout);
        text = "USBに送出";
    } else if (c.tool == CHAT_DRAW || c.tool == CHAT_MUSIC) {
        text = drawn;
    } else if (c.tool == CHAT_OUTFIT && o == SC_TOK) {
        text = s_w->outfit == SC_HACKER ? "今はハッカーの服を着ている。" : "今は普段の姿。";
    } else if (o == SC_TOK) {
        s_ports.play(c.value);
        bool remote = sc_owner_of(s_w->req, SC_CH_HEAD) == SC_SRC_REMOTE;
        text = remote ? "始めた。ただし、スマホで首を操作している間は、動きは見えない。" : "動き始めた。";
    } else if (o == SC_TBUSY) {
        text = "今は動けない（設定の画面、文字の入力中、見張りのどれか）。";
    } else if (o == SC_TBADARGS) {
        text = "引数には、決まった名前のどれかを入れてください。";
    } else if (o == SC_TUNKNOWN) {
        text = "そのツールはない。";
    }
    chat_result_jpeg(&s_chat, i, o, text, jpeg, jpeg_len);
}

// 返事。スライドを出したターンでは、その話す文を前に付ける。印（\f と番号とページの 2 字）は読み上げにだけ渡し、見せる文では改行にする
static const char *reply(bool marks) {
    const char *text = s_chat.text ? s_chat.text : "";
    if (!s_script || !*s_script || !s_speech) return text;
    char *o = s_speech, *end = s_speech + kSpeechMax - 2;
    for (const char *p = s_script; *p && o < end; p++) {
        if (*p == '\f' && !marks) { if (o > s_speech) *o++ = '\n'; p += p[1] ? 1 + !!p[2] : 0; continue; }
        *o++ = *p;
    }
    if (s_again) return *o = '\0', s_speech;
    *o++ = '\n';
    strlcpy(o, text, s_speech + kSpeechMax - o);
    return s_speech;
}

static void finish_turn() {
    const sc_result_t &r = s_w->ag.result;
    const char *text = reply(false);
    if (r.kind == SC_FAILED) {
        chat_rollback(&s_chat);
        text = failure(r.reason);   // 決まった文だけで、会話の文は入らない
        ESP_LOGW(NOTE, "%s", text);
    }
    deliver(s_w->ag.source, text);
    sc_event_t e = {};
    e.kind = SC_EV_CHAT_REPLY;   // 声の会話の返事は、読み上げに渡してから片づける（渡せなければ吹き出しだけ）
    if (sc_can(s_w, &e)) e.ok = s_ports.say(r.kind == SC_FAILED ? text : reply(true)), s_ports.post(&e);
    s_turn = false;
    int queued = (int)s_w->queue;
    post(SC_EV_FINISH);   // 返事は、仕様が読み上げに積んだ（queue が増えた）ときだけ、文を渡す
    if ((int)s_w->queue > queued && !s_ports.say(reply(true))) ESP_LOGW(TAG, "返事を読み上げに渡せなかった");
}

void brain_tick(const sc_world_t *w) {
    s_w = w;
    static bool listening;
    if (w->internet && !listening) listening = submit({Job::LISTEN, nullptr});
    if (s_net == NET_DONE && !(s_turn && s_asked)) s_net = NET_IDLE;   // もう終わったターンの返事は捨てる
    match_inbox();
    if (w->ag.phase == SC_READY) {
        drop_photo();
        s_turn = s_asked = false;
        receive();
        sc_event_t e = {};
        e.kind = SC_EV_AGENT_START;
        if (sc_can(w, &e) && s_net != NET_BUSY) start_turn();   // 前の頼みを送っている間は、会話の置き場に書かない
        return;
    }
    if (!s_turn) return;
    if (w->ag.phase == SC_AWAIT_LLM) await_llm();
    else if (w->ag.phase == SC_RUN_TOOL) run_tool();
    else if (w->ag.phase == SC_DONE) finish_turn();
    else if (esp_timer_get_time() >= s_retry_at) post(SC_EV_BACKOFF_ELAPSED);
}

void brain_init(const BrainPorts &ports) {
    s_ports = ports;
    zclaw_init();
    char *chat = aligned_alloc16(kChatMax), *text = (char *)psram_alloc(kTextMax);
    if (chat && text) chat_init(&s_chat, ports.motion_name, zclaw_model(), chat, kChatMax, text, kTextMax);
    else ESP_LOGE(TAG, "会話の置き場を取れない");
    s_body = aligned_alloc16(kReplyMax);
    s_text = (char (*)[ZCLAW_TEXT_MAX])psram_alloc(SC_MAX_INBOX * ZCLAW_TEXT_MAX);
    s_user = (char *)psram_alloc(kUserMax);
    s_speech = (char *)psram_alloc(kSpeechMax);
    s_script = (char *)psram_alloc(kScriptMax);
    s_jobs = xQueueCreate(8, sizeof(Job));
    // NVS に書く（回数制限）のでスタックは内蔵に置く。TLS（約 2 秒の計算）で顔を止めないよう、core 1 で声（5）より下で動かす
    xTaskCreatePinnedToCore(worker, "brain", 8192, nullptr, 4, nullptr, 1);
    ESP_LOGI(TAG, "model=%s", zclaw_model());
}
