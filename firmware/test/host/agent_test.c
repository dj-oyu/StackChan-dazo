// zclaw のエージェント（patches/zclaw.patch で直した agent.c）と、包み（zclaw.c の zclaw_start・zclaw_submit・zclaw_cancel）のテスト。
// 実機と同じソースを、TEST_BUILD なしでビルドする。Claude の返事は、このファイルの llm_request が台本どおりに返す。
// タスクは 1 つ: キューが空のときの xQueueReceive が longjmp で pump へ戻るので、agent.c のタスクの関数をそのまま回せる。
// 道具の表は、このファイルの 2 つ（probe・robot_motion）。引数は、にせの cJSON（zc_cjson.c）で読む
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "llm.h"
#include "memory.h"
#include "ratelimit.h"
#include "telegram.h"
#include "tools.h"
#include "zc_agent.h"

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { if (g_fail++ < 30) { \
    printf("FAIL line %d: %s | ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

// ---------- FreeRTOS と置き場の代わり ----------
struct mock_queue { size_t size, cap, n; char *items; };
static jmp_buf s_idle;
static TaskFunction_t s_task_fn;
static int s_allocs, s_gives, s_waits;
static TickType_t s_waited;
static void (*s_on_wait)(void);   // 送り直しを待っている間に起こること

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size) {
    QueueHandle_t q = calloc(1, sizeof *q);
    q->size = item_size;
    q->cap = length;
    q->items = malloc((size_t)length * item_size);
    return q;
}
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks) {
    (void)ticks;
    if (q->n == q->cap) return pdFALSE;
    memcpy(q->items + q->n++ * q->size, item, q->size);
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks) {
    if (q->n == 0 && ticks == portMAX_DELAY) longjmp(s_idle, 1);   // 実機なら、ここで次の 1 通を待つ
    if (q->n == 0) return pdFALSE;
    memcpy(item, q->items, q->size);
    memmove(q->items, q->items + q->size, --q->n * q->size);
    return pdTRUE;
}
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t priority, TaskHandle_t *out, BaseType_t core) {
    (void)name; (void)stack; (void)arg;
    CHECK(priority == 4 && core == 1, "優先度 %u コア %d", priority, core);   // 6 章: コア 1、声（5）より下
    s_task_fn = fn;
    *out = (TaskHandle_t)&s_task_fn;
    return pdPASS;
}
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks) {
    (void)clear;
    if (ticks == 0) return 0;   // ターンの頭で、残った知らせを消すだけ
    s_waits++;
    s_waited = ticks;
    if (s_on_wait) s_on_wait();
    return 0;
}
BaseType_t xTaskNotifyGive(TaskHandle_t task) { (void)task; s_gives++; return pdPASS; }
void *heap_caps_calloc(size_t n, size_t size, unsigned caps) { (void)caps; s_allocs++; return calloc(n, size); }
void *heap_caps_aligned_alloc(size_t align, size_t size, unsigned caps) {   // 16 バイト揃え。テストでは返さない
    (void)caps;
    s_allocs++;
    char *p = malloc(size + align);
    return p + (align - (size_t)p % align);
}
static void pump(void) { if (!setjmp(s_idle)) s_task_fn(NULL); }

// ---------- zclaw のほかの部品の代わり ----------
esp_err_t llm_init(void) { return ESP_OK; }
const char *llm_get_model(void) { return "test-model"; }
void ratelimit_init(void) {}
static bool s_limited;
static int s_recorded;
bool ratelimit_check(char *reason, size_t n) { snprintf(reason, n, "limit"); return !s_limited; }
void ratelimit_record_request(void) { s_recorded++; }
esp_err_t telegram_init(void) { return ESP_OK; }
esp_err_t telegram_start(QueueHandle_t in, QueueHandle_t out) { (void)in; (void)out; return ESP_OK; }
esp_err_t telegram_send(const char *text) { (void)text; return ESP_OK; }
static int s_poll_paused;
void telegram_pause_polling(void) { s_poll_paused++; }
void telegram_resume_polling(void) { s_poll_paused--; }
bool memory_get(const char *key, char *value, size_t n) { (void)key; (void)value; (void)n; return false; }

// ---------- Claude の代わり: 台本を順に返す ----------
typedef struct { int status; const char *body; void (*during)(void); } step_t;
static step_t s_script[8];
static int s_steps, s_step, s_status;
static char s_req[8][70000];   // 送られた JSON
static uint32_t s_now;         // 今のターン（取り消すときに使う）

int llm_last_status(void) { return s_status; }
esp_err_t llm_request(const char *request, char *buf, size_t n) {
    CHECK(s_step < s_steps, "台本にない頼み（%d 回目）", s_step + 1);
    if (s_step >= s_steps) { s_status = -1; return ESP_FAIL; }
    step_t *st = &s_script[s_step];
    snprintf(s_req[s_step++], sizeof s_req[0], "%s", request);
    js_val v = js_parse(request, strlen(request));   // 送る JSON は、会話の置き場（16 バイト揃え）にある
    CHECK(js_type(v) == JS_OBJ, "送る JSON が読めない");
    s_status = st->status;
    snprintf(buf, n, "%s", st->body ? st->body : "");
    if (st->during) st->during();
    if (st->status == 0) return ESP_ERR_INVALID_STATE;   // 鍵がない
    return st->status == 200 ? ESP_OK : ESP_FAIL;
}
static void script(int n, const step_t *steps) {
    memcpy(s_script, steps, (size_t)n * sizeof *steps);
    s_steps = n;
    s_step = 0;
}
#define SCRIPT(...) script((int)(sizeof((step_t[]){__VA_ARGS__}) / sizeof(step_t)), (step_t[]){__VA_ARGS__})
#define TEXT(t) "{\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"" t "\"}]}"
#define USE(id, name, input) "{\"type\":\"tool_use\",\"id\":\"" id "\",\"name\":\"" name "\",\"input\":" input "}"
#define TOOLS(blocks) "{\"stop_reason\":\"tool_use\",\"content\":[" blocks "]}"

// ---------- 道具の表 ----------
static char s_ran[256];   // 動かした道具と引数を、順に
static bool probe(const cJSON *in, char *result, size_t n) {
    cJSON *v = cJSON_GetObjectItem(in, "n");
    if (!cJSON_IsNumber(v)) { snprintf(result, n, "Error: n"); return false; }
    snprintf(s_ran + strlen(s_ran), sizeof s_ran - strlen(s_ran), "probe%d ", v->valueint);
    snprintf(result, n, "probe %d ok", v->valueint);
    return true;
}
static bool motion(const cJSON *in, char *result, size_t n) {
    cJSON *v = cJSON_GetObjectItem(in, "motion");
    snprintf(s_ran + strlen(s_ran), sizeof s_ran - strlen(s_ran), "motion:%s ", cJSON_IsString(v) ? v->valuestring : "?");
    snprintf(result, n, "動き始めた。");
    return true;
}
static const tool_def_t TOOLS_TABLE[] = {
    {"probe", "テスト用", "{\"type\":\"object\",\"properties\":{\"n\":{\"type\":\"integer\"}}}", probe},
    {"robot_motion", "動く", "{\"type\":\"object\",\"properties\":{\"motion\":{\"type\":\"string\"}}}", motion},
};
const tool_def_t *tools_get_all(int *count) { *count = 2; return TOOLS_TABLE; }
bool tools_execute(const char *name, const cJSON *in, char *result, size_t n) {
    for (int i = 0; i < 2; i++)
        if (strcmp(TOOLS_TABLE[i].name, name) == 0) return TOOLS_TABLE[i].execute(in, result, n);
    snprintf(result, n, "Unknown tool: %s", name);
    return false;
}

// ---------- 出来事を、順に 1 行に書く ----------
static char s_log[1024];
static const char *s_busy;       // 門が断る道具の名前
static const char *s_cancel_on;  // この道具の問い合わせの中で取り消す
static bool s_check_turn = true;
static zc_source_t s_last_source;
static int s_last_status;
static zc_verdict_t on_event(const zc_event_t *e, void *ctx) {
    char t[200] = "", a[200] = "";
    size_t used = strlen(s_log);
    CHECK(ctx == (void *)s_log, "ctx が渡らない");
    if (s_check_turn) CHECK(e->turn == s_now, "ターンの番号 %u（今は %u）", (unsigned)e->turn, (unsigned)s_now);
    s_last_source = e->source;
    if (e->kind == ZC_REPLY) snprintf(t, sizeof t, "%.*s", (int)e->text.n, e->text.p);
    else if (e->text.p) js_str(e->text, t, sizeof t);
    if (e->args.p) snprintf(a, sizeof a, "%.*s", (int)e->args.n, e->args.p);
    switch (e->kind) {
    case ZC_TURN_START: snprintf(s_log + used, sizeof s_log - used, "START "); break;
    case ZC_THINKING: snprintf(s_log + used, sizeof s_log - used, "THINK(%s) ", t); break;
    case ZC_SEARCHING: snprintf(s_log + used, sizeof s_log - used, "SEARCH(%s) ", t); break;
    case ZC_TOOL: snprintf(s_log + used, sizeof s_log - used, "TOOL(%s %s) ", t, a); break;
    case ZC_WAITING: snprintf(s_log + used, sizeof s_log - used, "WAIT(%d) ", e->seconds); break;
    case ZC_REPLY: snprintf(s_log + used, sizeof s_log - used, "REPLY(%s) ", t); break;
    case ZC_TURN_END: snprintf(s_log + used, sizeof s_log - used, "END(%s)", e->ok ? "ok" : e->reason); s_last_status = e->status; break;
    }
    if (e->kind == ZC_TOOL && s_cancel_on && strcmp(t, s_cancel_on) == 0) zclaw_cancel(e->turn);
    return e->kind == ZC_TOOL && s_busy && strcmp(t, s_busy) == 0 ? ZC_BUSY : ZC_ALLOW;
}

// 1 通を渡して、終わるまで回す。出来事の列を返す
static const char *turn(zc_source_t from, const char *text) {
    s_log[0] = s_ran[0] = '\0';
    s_now = zclaw_submit(from, text);
    CHECK(s_now != 0, "渡せない: %s", text);
    pump();
    CHECK(s_poll_paused == 0, "Telegram の受信を止めたまま");
    CHECK(s_step == s_steps, "台本が余った（%d / %d）", s_step, s_steps);
    return s_log;
}
#define EXPECT(got, want) do { const char *g_ = (got); CHECK(strcmp(g_, want) == 0, "%s", g_); } while (0)
static bool has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }
static void cancel_now(void) { zclaw_cancel(s_now); }
static size_t device_len(void) { return zc_agent.chat[0]->w.len; }

int main(void) {
    zc_hooks_t hooks = {on_event, s_log};
    CHECK(zclaw_submit(ZC_FROM_VOICE, "まだ") == 0, "始める前は渡せない");
    CHECK(zclaw_start(&hooks) && zclaw_start(&hooks), "zclaw_start");
    int allocs = s_allocs;   // 置き場は、始めるときにだけ取る（4.1）

    // 1) 返事だけのターン。出来事の順番、番号、出どころ
    SCRIPT({200, TEXT("こんにちは"), NULL});
    EXPECT(turn(ZC_FROM_VOICE, "dev-one"), "START REPLY(こんにちは) END(ok)");
    CHECK(s_now == 1 && s_last_source == ZC_FROM_VOICE && s_last_status == 200 && s_recorded == 1, "turn=%u", (unsigned)s_now);
    CHECK(has(s_req[0], "dev-one") && has(s_req[0], "\"name\":\"probe\"") && has(s_req[0], "\"model\":\"test-model\"") && has(s_req[0], "web_search"), "頭と文");
    CHECK(!has(s_req[0], "\"enum\""), "今の brain の道具の定義は入らない");

    // 2) 1 回の返事に道具が 3 つ。順に動く。門が断った 1 つは動かず、結果に断ったと書く
    s_busy = "robot_motion";
    SCRIPT({200, TOOLS("{\"type\":\"text\",\"text\":\"やってみる\\nね\"}," USE("t1", "probe", "{\"n\":1}") "," USE("t2", "robot_motion", "{\"motion\":\"nod\"}") ","
                       USE("t3", "probe", "{\"n\":2}")), NULL},
           {200, TEXT("できた"), NULL});
    EXPECT(turn(ZC_FROM_KEYBOARD, "dev-two"),
           "START THINK(やってみる\nね) TOOL(probe {\"n\":1}) TOOL(robot_motion {\"motion\":\"nod\"}) TOOL(probe {\"n\":2}) REPLY(できた) END(ok)");
    EXPECT(s_ran, "probe1 probe2 ");
    s_busy = NULL;
    CHECK(has(s_req[1], "\"tool_use_id\":\"t1\",\"content\":\"probe 1 ok\"}") && has(s_req[1], "\"tool_use_id\":\"t3\",\"content\":\"probe 2 ok\"}"), "道具の結果");
    CHECK(has(s_req[1], "\"tool_use_id\":\"t2\",\"content\":\"今は動けない。\",\"is_error\":true}"), "断った結果");
    CHECK(has(s_req[1], "dev-one") && has(s_req[1], "こんにちは") && has(s_req[1], USE("t2", "robot_motion", "{\"motion\":\"nod\"}")), "履歴と、返事の content の写し");

    // 3) 知らない道具と、引数の違う道具は、動かさずに誤りを返す。Web の道具は調べる言葉を知らせ、途中で止まった返事は続きを頼む
    SCRIPT({200, TOOLS(USE("u1", "nope", "{}") "," USE("u2", "probe", "{\"n\":\"x\"}")), NULL},
           {200, "{\"stop_reason\":\"pause_turn\",\"container\":{\"id\":\"c9\"},\"content\":[{\"type\":\"server_tool_use\",\"id\":\"s1\",\"name\":\"web_search\","
                 "\"input\":{\"query\":\"あしたの天気\"}},{\"type\":\"server_tool_use\",\"id\":\"s2\",\"name\":\"web_fetch\",\"input\":{\"url\":\"https://example.com/\"}}]}", NULL},
           {200, TEXT("晴れ"), NULL});
    EXPECT(turn(ZC_FROM_VOICE, "dev-three"), "START TOOL(nope {}) TOOL(probe {\"n\":\"x\"}) SEARCH(あしたの天気) SEARCH(https://example.com/) REPLY(晴れ) END(ok)");
    EXPECT(s_ran, "");
    CHECK(has(s_req[1], "\"content\":\"Unknown tool: nope\",\"is_error\":true") && has(s_req[1], "\"content\":\"Error: n\",\"is_error\":true"), "誤りの結果");
    CHECK(has(s_req[2], "\"container\":\"c9\""), "続きを頼むときは container を返す");

    // 4) 送り直し: 待つ秒数を知らせ、通知つきで待つ（2 秒、4 秒）。3 回だめなら終わり、履歴は戻る
    size_t before = device_len();
    SCRIPT({529, "{}", NULL}, {-1, NULL, NULL}, {200, TEXT("やっと"), NULL});
    EXPECT(turn(ZC_FROM_VOICE, "dev-four"), "START WAIT(2) WAIT(4) REPLY(やっと) END(ok)");
    CHECK(s_waits == 2 && s_waited == 4000, "待ち %d 回、最後 %u", s_waits, (unsigned)s_waited);
    before = device_len();
    SCRIPT({500, "{}", NULL}, {500, "{}", NULL}, {500, "{}", NULL});
    EXPECT(turn(ZC_FROM_VOICE, "dev-down"), "START WAIT(2) WAIT(4) END(unreachable)");
    CHECK(device_len() == before && s_last_status == 500, "len %u → %u", (unsigned)before, (unsigned)device_len());

    // 5) 失敗の理由。どれも返事は出さず、履歴はターンの前に戻る
    static const struct { int status; const char *body, *want; } FAILS[] = {
        {401, "{\"type\":\"error\"}", "START END(rejected)"},
        {0, "", "START END(no_key)"},
        {200, "{\"stop_reason\":\"refusal\",\"content\":[]}", "START END(refused)"},
        {200, "{\"stop_reason\":\"max_tokens\",\"content\":[{\"type\":\"text\",\"text\":\"長\"}]}", "START END(truncated)"},
        {200, "{\"stop_reason\":\"end_turn\",\"content\":[]}", "START END(bad_response)"},
        {200, "こわれた", "START END(bad_response)"},
        {200, TOOLS("{\"type\":\"tool_use\",\"name\":\"probe\",\"input\":{}}"), "START END(bad_response)"},   // id がない
    };
    for (size_t i = 0; i < sizeof FAILS / sizeof FAILS[0]; i++) {
        char text[32];
        snprintf(text, sizeof text, "dev-fail-%d", (int)i);
        SCRIPT({FAILS[i].status, FAILS[i].body, NULL});
        EXPECT(turn(ZC_FROM_VOICE, text), FAILS[i].want);
        CHECK(device_len() == before, "失敗 %d: 履歴が残った", (int)i);
    }
    s_limited = true;
    s_steps = s_step = 0;
    EXPECT(turn(ZC_FROM_VOICE, "dev-limit"), "START END(rate_limited)");
    s_limited = false;
    step_t loop = {200, TOOLS(USE("r", "probe", "{\"n\":7}")), NULL};
    SCRIPT(loop, loop, loop, loop, loop);
    EXPECT(turn(ZC_FROM_VOICE, "dev-rounds"), "START TOOL(probe {\"n\":7}) TOOL(probe {\"n\":7}) TOOL(probe {\"n\":7}) TOOL(probe {\"n\":7}) TOOL(probe {\"n\":7}) END(max_rounds)");
    CHECK(device_len() == before, "回りすぎ: 履歴が残った");

    // 6) 取り消し: 通信の間（戻ってから止まる）、送り直しの待ちの間、道具の前、始まる前。履歴はターンの前に戻る
    SCRIPT({200, TEXT("捨てる返事"), cancel_now});
    EXPECT(turn(ZC_FROM_VOICE, "dev-cancel-a"), "START END(cancelled)");
    CHECK(device_len() == before && s_gives == 1, "取り消し: len %u → %u、知らせ %d", (unsigned)before, (unsigned)device_len(), s_gives);
    s_on_wait = cancel_now;
    SCRIPT({529, "{}", NULL});
    EXPECT(turn(ZC_FROM_VOICE, "dev-cancel-b"), "START WAIT(2) END(cancelled)");
    s_on_wait = NULL;
    s_cancel_on = "probe";   // 1 つ目の問い合わせの中で取り消す。1 つ目は動き、2 つ目の前で止まる
    SCRIPT({200, TOOLS(USE("c1", "probe", "{\"n\":5}") "," USE("c2", "robot_motion", "{\"motion\":\"nod\"}")), NULL});
    EXPECT(turn(ZC_FROM_VOICE, "dev-cancel-c"), "START TOOL(probe {\"n\":5}) END(cancelled)");
    EXPECT(s_ran, "probe5 ");
    s_cancel_on = NULL;
    CHECK(device_len() == before, "取り消し: 履歴が残った");
    s_log[0] = '\0';
    s_now = zclaw_submit(ZC_FROM_VOICE, "dev-cancel-d");
    zclaw_cancel(s_now);
    s_steps = s_step = 0;
    pump();
    EXPECT(s_log, "END(cancelled)");
    SCRIPT({200, TEXT("続き"), NULL});
    EXPECT(turn(ZC_FROM_CRON, "dev-after"), "START REPLY(続き) END(ok)");   // 取り消しは、次のターンに残らない
    CHECK(has(s_req[0], "dev-four") && has(s_req[0], "やっと") && !has(s_req[0], "dev-cancel") && !has(s_req[0], "dev-fail") && !has(s_req[0], "dev-down") &&
          !has(s_req[0], "dev-rounds") && !has(s_req[0], "捨てる返事"), "消したターンは送らない");

    // 7) 黙って捨てる道でも TURN_END が来る: 20 秒以内の同じ文、/stop のあと
    s_steps = s_step = 0;
    EXPECT(turn(ZC_FROM_CRON, "dev-after"), "END(duplicate)");
    EXPECT(turn(ZC_FROM_TELEGRAM, "/stop"), "REPLY(zclaw paused. I will ignore new messages until /resume.) END(ok)");
    EXPECT(turn(ZC_FROM_VOICE, "dev-while-paused"), "END(paused)");
    EXPECT(turn(ZC_FROM_TELEGRAM, "/resume"), "REPLY(zclaw resumed. Send /start for command help.) END(ok)");
    EXPECT(turn(ZC_FROM_KEYBOARD, "/diag"), "REPLY(Error: local admin commands are only available on the USB serial console.) END(ok)");

    // 8) 会話は 2 つ。Telegram の会話に本体の文は入らず、逆も入らない。巻き戻しも、その会話だけ
    SCRIPT({200, TEXT("テレグラムへ"), NULL});
    EXPECT(turn(ZC_FROM_TELEGRAM, "tg-one"), "START REPLY(テレグラムへ) END(ok)");
    CHECK(has(s_req[0], "tg-one") && !has(s_req[0], "dev-") && !has(s_req[0], "やっと"), "Telegram の会話に本体の文がある");
    SCRIPT({200, TEXT("本体へ"), NULL});
    EXPECT(turn(ZC_FROM_KEYBOARD, "dev-last"), "START REPLY(本体へ) END(ok)");
    CHECK(has(s_req[0], "dev-one") && has(s_req[0], "dev-after") && has(s_req[0], "続き") && !has(s_req[0], "tg-one") && !has(s_req[0], "テレグラムへ"), "本体の会話");
    before = device_len();
    size_t tg = zc_agent.chat[1]->w.len;
    SCRIPT({401, "{}", NULL});
    EXPECT(turn(ZC_FROM_TELEGRAM, "tg-bad"), "START END(rejected)");
    CHECK(device_len() == before && zc_agent.chat[1]->w.len == tg && s_last_status == 401, "Telegram の巻き戻し");
    SCRIPT({200, TEXT("また"), NULL});
    EXPECT(turn(ZC_FROM_TELEGRAM, "tg-two"), "START REPLY(また) END(ok)");
    CHECK(has(s_req[0], "tg-one") && has(s_req[0], "テレグラムへ") && !has(s_req[0], "tg-bad") && !has(s_req[0], "dev-"), "Telegram の会話の続き");

    // 9) 長すぎる文は字の境目で切る。入力キュー（8 通）がいっぱいなら 0 を返し、入った分は順に終わる
    static char longer[2000] = "lon:";
    for (int i = 0; i < 600; i++) strcat(longer, "あ");
    SCRIPT({200, TEXT("長い"), NULL});
    EXPECT(turn(ZC_FROM_KEYBOARD, longer), "START REPLY(長い) END(ok)");
    int kana = 0;
    for (const char *p = strstr(s_req[0], "lon:"); p && (p = strstr(p, "あ")) != NULL; p += 3) kana++;
    CHECK(kana == 510, "あ が %d 個", kana);   // 1535 バイトまで: 4 + 3 × 510 = 1534
    step_t ok = {200, TEXT("はい"), NULL};
    SCRIPT(ok, ok, ok, ok, ok, ok, ok, ok);
    uint32_t first = 0, last = 0;
    for (int i = 0; i < 9; i++) {
        char text[16];
        snprintf(text, sizeof text, "many-%d", i);
        last = zclaw_submit(ZC_FROM_VOICE, text);
        if (i == 0) first = last;
        CHECK((last != 0) == (i < 8) && (i >= 8 || last == first + (uint32_t)i), "%d 通目: %u", i + 1, (unsigned)last);
    }
    s_log[0] = '\0';
    s_check_turn = false;
    pump();
    int ends = 0;
    for (const char *p = s_log; (p = strstr(p, "START REPLY(はい) END(ok)")) != NULL; p++) ends++;
    CHECK(ends == 8 && s_step == 8, "終わったターン %d", ends);

    CHECK(s_allocs == allocs && allocs > 0, "始めたあとに置き場を取った（%d → %d）", allocs, s_allocs);
    printf("agent_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
