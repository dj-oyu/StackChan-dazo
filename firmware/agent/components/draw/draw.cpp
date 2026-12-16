#include "draw.h"
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "document.h"
#include "source.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

static const char *TAG = "draw";
static constexpr size_t kIrMax = IR_MAX_BUFFER_BYTES, kPktMax = kIrMax + sizeof(ir_packet_header_t), kB64Max = (kPktMax + 2) / 3 * 4 + 16;   // {"svg":"…"} と改行も入る
static constexpr size_t kPicMax = 64 * 1024;
static constexpr int64_t kLinkUs = 3000 * 1000, kResendUs = 2500 * 1000, kAskUs = 500 * 1000, kShotUs = 20 * 1000 * 1000;
static constexpr int kTickMs = 33;
static constexpr uart_port_t kWire = UART_NUM_2;   // UART1 はサーボ
static constexpr int kWireBaud = 2000000;          // 相手（Guition の p4_drawing.c）と同じ

// 置き場は全部 PSRAM に、画面が初めてつながったときに 1 回だけ取る
struct Store {
    DrawPage now;                     // 今の絵。IR は ir にある
    Drawing work;                     // 変換している途中の絵（だめなら今の絵を残す）
    Deck deck;                        // 最後のスライドか文書。IR は slides にある
    svg_anim_timeline_t motion;       // 今の絵の動き
    uint8_t ir[kIrMax], work_ir[kIrMax + sizeof(svg_anim_timeline_t)], slides[kIrMaxDeck], pkt[kPktMax];
    char b64[kB64Max], text[kSvgMax], pic[kPicMax];
    DocWork doc;
    char again[kSayMax + 2 * kSlides], fresh[kSayMax];   // 話し直す文 / まだ話していないページの話す文
    svg_ttf_font_t font;
    alignas(16) char source[4][kSource];   // スライドの元の中身（source.h）。受け取った最後のもの、見せているもの、話したもの、次に書く所。16 は jscan の 4.7
};
static Store *s;
static bool s_font;                   // 画面の字と同じ区画 font を、<text> にも使う
static struct { js_val input; char *why; size_t n; bool ok, deck; } s_job;   // draw_show から絵のタスクへ渡す仕事
static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;      // s_job が終わった
static int s_first;                   // draw_script の話す文が始まるページ
static std::atomic<int> s_deck, s_turn;   // 最後のスライドの印の番号（'0'〜'9'。なければ 0）/ めくってほしいページ（なければ 0）
static std::atomic<int> s_page, s_pages;   // 映しているスライドか文書のページ。どちらでもなければ 0 / 全部のページ
static js_val s_draft, s_live;        // 受け取った最後の中身（変換できなかったページがあっても残す。次はここに足す）/ 見せているスライドの中身（スライドでなければ「ない」）
static js_val s_told;                 // 最後に話したスライドの中身。足したあとは、これと違うページだけを話す
static int s_have;                    // 今の絵の番目（1, 2, …）。なければ 0
static std::atomic<int64_t> s_start;  // 動きの始まり
static std::atomic<uint32_t> s_id;    // 今の絵の番号。まだ送っていなければ 0
static std::atomic<uint32_t> s_shown; // 相手が映している絵
static std::atomic<int> s_width, s_height;   // 相手の画面の大きさ
static std::atomic<int64_t> s_heard;  // 最後に svglink が来た時刻。0 は、まだ来ていない
static std::atomic<int64_t> s_wire_heard;    // そのうち、UART の線から来たもの。線が生きていれば、送るのも線へ

static DrawPicture s_pic;             // 今の絵の写真。ここからの 3 つは、主のタスクだけが使う
static DrawShot s_shot = SHOT_NONE;
static struct { char kind; int arg; } s_ask;   // 画面から来て、まだ扱っていない操作: 'p'（何番目の <a> が押された）か 'f'（フリック ±1）。主のタスクだけが使う。次の 4 行も同じ
static int s_expect;                  // 押されて読み直すページ。読み上げがそこに来るまでは、前の読み上げが終わっても「読み終えた」としない
static bool s_reading;                // 今のスライドを読み上げている
static const char *s_answer;          // 返事として渡す <a> の中の文字（draw_answer で 1 回だけ）
static bool s_second;                 // 最後のスライドは、2 周目に入っている
static int64_t s_asked;               // 最後に頼んだ時刻

static bool fresh(int64_t at) { return at && esp_timer_get_time() - at < kLinkUs; }
static bool linked() { return fresh(s_heard); }

static void say_line(const char *line, size_t n) {   // 相手に 1 行送る。改行も line に入れる。1 回で渡すので、ほかのタスクの行と混ざらない
    if (fresh(s_wire_heard)) uart_write_bytes(kWire, line, n);
    else fwrite(line, 1, n, stdout);
}

static bool say_packet(const uint8_t *p, size_t len) {
    static const char head[] = "{\"svg\":\"";
    size_t out = 0;
    memcpy(s->b64, head, sizeof head - 1);
    if (mbedtls_base64_encode((unsigned char *)s->b64 + sizeof head - 1, kB64Max - sizeof head - 3, &out, p, len)) return false;
    memcpy(s->b64 + sizeof head - 1 + out, "\"}\n", 3);
    say_line(s->b64, sizeof head - 1 + out + 3);
    return true;
}

static uint32_t send(ir_packet_type_t type, const void *payload, size_t n) {   // 送ったパケットの crc32
    const size_t len = ir_packet_pack(s->pkt, kPktMax, type, 0, (const uint8_t *)payload, n);
    if (!len || !say_packet(s->pkt, len)) return 0;
    ir_packet_header_t h;
    memcpy(&h, s->pkt, sizeof h);
    return h.crc32;
}

static bool send_packet(const uint8_t *p, size_t n, void *) { return say_packet(p, n); }

static void send_moves(float ms, bool all) {   // 前に送ったときから変わった部品だけを送る（all なら全部）
    svg_anim_step(&s->motion, ms, all, false, s->pkt, kPktMax, send_packet, nullptr);
}

static void put(const DrawPage &p, int page) {   // この絵を出す。送るのは task
    s->now = p;
    memcpy(s->ir, p.ir, p.ir_len);
    drawing_motion(p, s->motion);
    s->now.ir = s->ir;
    s_page = page, s_pages = page ? s->deck.pages : 0;
    s_have++;
    s_id = 0;
    s_start = esp_timer_get_time();
}

static void waiting() {   // これから書くページがあれば、why に足す
    char names[200];
    const size_t o = strlen(s_job.why);
    if (deck_waiting(s_draft, names, sizeof names)) snprintf(s_job.why + o, s_job.n - o, "svg がないので出していないページ: %s。", names);
}

static void rest(Slides &d) { d.phase = d.page[d.at].links ? SLIDE_WAITING : SLIDE_ENDED; }   // 読み上げずに、このページを見せている

// スライドの引数を、前の中身と合わせて変換する。だめなら、見せていたスライドを戻す
static bool read_slides(svg_ttf_font_t *font) {
    int to = 0;
    while (s->source[to] == s_draft.p || s->source[to] == s_live.p || s->source[to] == s_told.p) to++;
    const int32_t len = deck_merge(s_draft, s_job.input, s->source[to], kSource, s_job.why, s_job.n);
    if (len < 0) return false;
    s_draft = js_parse(s->source[to], (size_t)len);
    s_deck = s_deck == '9' || !s_deck ? '0' : s_deck + 1;   // 前のスライドの話がまだ残っていても、取り違えない
    auto read = [&](js_val all, char *why, size_t n) { return deck_read(s->deck, (char)(int)s_deck, all, s->work, font, s->slides, kIrMaxDeck, s->text, why, n); };
    if (read(s_draft, s_job.why, s_job.n)) {
        s_live = s_draft;
        s_first = deck_fresh(s_live, s_told, (char)(int)s_deck, s->fresh, sizeof s->fresh);
        s_second = js_type(s_told) != JS_NONE && strcmp(s->fresh, s->deck.say) != 0;   // 前に見せたページが混ざっている
        return true;
    }
    waiting();
    const size_t o = strlen(s_job.why);
    snprintf(s_job.why + o, s_job.n - o, "書いたものは全部取ってあるので、続きは、書くページのほかは name だけでよい。");
    char why[128];
    if (js_type(s_live) != JS_NONE) read(s_live, why, sizeof why);
    return false;
}

static bool read_job() {   // s_job の引数を読み、絵を出す
    const js_val pages = js_get(s_job.input, "pages");
    svg_ttf_font_t *font = s_font ? &s->font : nullptr;
    int64_t page = 0;
    s_job.deck = js_type(pages) == JS_ARR;
    if (!s_job.deck && js_type(pages) == JS_STR) return snprintf(s_job.why, s_job.n, "pages が配列でなく文字列になっている。"), false;
    if (s_job.deck) {
        if (!read_slides(font)) return false;
        page = s_first ? s_first : 1;
        Slides &d = s->deck.plan;
        slides_load(d), d.at = (int)page - 1;
        if (s_first && deck_route(s->deck, s->fresh, (int)page, s->again, sizeof s->again)) strlcpy(s->fresh, s->again, sizeof s->fresh);
        else s->fresh[0] = '\0', rest(d);
        int route[kSlideMax];
        const int n = slides_route(d, d.at, route), stop = route[n - 1];
        snprintf(s_job.why, s_job.n, "スライドは全部で %d ページ。%d ページ目を出した。%s%s", s->deck.pages, (int)page,
                 !s_first ? "話す文は前と同じなので、返事だけを読み上げる。" : s_second ? "新しいページと直したページの say だけを、返事と一緒に読み上げる。" : "say は、返事と一緒に読み上げる。",
                 d.page[stop].links ? "押せる所のあるページで止まり、押されるのを待つ。" : "");
        if (d.page[stop].links) snprintf(s_job.why + strlen(s_job.why), s_job.n - strlen(s_job.why), "（%d ページ目）", stop + 1);
        waiting();
    } else if (js_type(js_get(s_job.input, "text")) == JS_STR) {
        s_job.deck = true;
        s_live = {nullptr, 0}, s->fresh[0] = '\0';
        if (!doc_read(s->deck, s->doc, s_job.input, s_width, s_height, s->work, font, s->slides, kIrMaxDeck, s->text, s_job.why, s_job.n)) return false;
        s->deck.plan.pages = 0;   // 文書には押せる所がない
        snprintf(s_job.why, s_job.n, "文書を %d ページに組み、1 ページ目を出した。画面をフリックすると、前後のページになる。", s->deck.pages);
        page = 1;
    } else if (js_int(js_get(s_job.input, "page"), &page)) {
        if (!page && s->deck.pages && *s->deck.say) {   // 話す文も、もう一度渡す（初めのページから、押されるのを待つページまで）
            s_job.deck = s_second = true, page = 1;
            if (!deck_route(s->deck, s->deck.say, 1, s->fresh, sizeof s->fresh)) s->fresh[0] = '\0';
            slides_load(s->deck.plan);
        }
        if (page < 1 || page > s->deck.pages) return snprintf(s_job.why, s_job.n, "そのページはない。今あるのは %d ページ。", s->deck.pages), false;
        if (!s_job.deck && s->deck.plan.pages) s->deck.plan.at = (int)page - 1, rest(s->deck.plan);   // 読み上げずに見せる
        snprintf(s_job.why, s_job.n, s_job.deck ? "初めのページを出した。前と同じ話だけを読み上げる。返事の文は読み上げない。" : "%d ページ目を出した。", (int)page);
    }
    if (page) return put(s->deck.page[page - 1], (int)page), true;
    if (!drawing_read(s->work, s_job.input, font, s->work_ir, kIrMax, s->text, s_job.why, s_job.n)) return false;
    DrawPage one;
    if (!drawing_page(s->work, sizeof s->work_ir, &one)) return snprintf(s_job.why, s_job.n, "絵が複雑すぎる。"), false;
    put(one, 0);
    snprintf(s_job.why + strlen(s_job.why), s_job.n - strlen(s_job.why), "絵を画面に出した。");
    return true;
}

static void task(void *) {
    int sent = 0;
    uint32_t id = 0;
    int64_t sent_at = 0;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kTickMs))) {
            s_job.ok = read_job();
            xSemaphoreGive(s_done);
        }
        const int turn = s_turn.exchange(0);
        if (turn && turn != s_page && turn <= s->deck.pages) {
            put(s->deck.page[turn - 1], turn);
            ESP_LOGI(TAG, "%d ページ目にめくった", turn);
        }
        if (!linked()) { sent = 0; continue; }
        const int64_t now = esp_timer_get_time();
        const float ms = (float)((now - s_start) % (3600LL * 1000000)) * 1e-3f;   // 1 時間で折り返す（float の細かさを保つ）
        if (s_have && (sent != s_have || (s_shown != id && now - sent_at > kResendUs))) {
            id = send(IR_PKT_SCENE_FULL, s->now.ir, s->now.ir_len);
            send_moves(ms, true);
            send(IR_PKT_FRAME_COMMIT, nullptr, 0);
            fflush(stdout);
            sent = s_have, sent_at = esp_timer_get_time(), s_id = id;
            ESP_LOGI(TAG, "絵を送った（IR %u B、動く部品 %u 個、%d ms）", (unsigned)s->now.ir_len, (unsigned)s->now.nodes, (int)((sent_at - now) / 1000));
        } else if (s_have && s->now.nodes) {
            send_moves(ms, false);
            fflush(stdout);
        }
    }
}

static void link_up(const char *line) {
    unsigned shown;
    int w, h;
    if (sscanf(line, "svglink %u %d %d", &shown, &w, &h) != 3 || w <= 0 || h <= 0) return;   // 大きさを名乗らない相手には出さない
    if (!s) {
        if (!s_done) s_done = xSemaphoreCreateBinary();
        s = (Store *)heap_caps_aligned_calloc(16, 1, sizeof *s, MALLOC_CAP_SPIRAM);
        // flash に書かないので、スタックは PSRAM でよい。声（コア 1）を待たせないよう、低い優先度で動かす
        // SVG の変換もここでする。use の入れ子がいちばん深いと、スタックを 22 KB 使う（主のタスクは 12 KB）
        if (!s || !s_done || xTaskCreatePinnedToCoreWithCaps(task, "draw", 32768, nullptr, 2, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "絵の置き場を取れない");
            heap_caps_free(s);
            s = nullptr;
            return;
        }
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "font");
        const void *ttf;
        esp_partition_mmap_handle_t handle;
        s_font = p && esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ttf, &handle) == ESP_OK && svg_ttf_open(&s->font, (const uint8_t *)ttf, p->size);
        ESP_LOGI(TAG, "絵の画面がつながった（%d×%d、PSRAM %u KB、残り %u KB）", w, h, (unsigned)(sizeof *s / 1024), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    }
    s_width = w, s_height = h;
    s_shown = shown;
    s_heard = esp_timer_get_time();
}

void draw_screen(int *w, int *h) {
    const bool on = linked();
    *w = on ? (int)s_width : 0;
    *h = on ? (int)s_height : 0;
}

DrawResult draw_show(js_val input, char *why, size_t n) {
    if (!linked()) return snprintf(why, n, "絵の画面がつながっていないので、絵は出せない。"), DRAW_NO_SCREEN;
    const int64_t t0 = esp_timer_get_time();
    s_job = {input, why, n, false, false};
    s_ask = {}, s_expect = 0, s_answer = nullptr;
    xTaskNotifyGive(s_task);
    xSemaphoreTake(s_done, portMAX_DELAY);
    if (!s_job.ok) { ESP_LOGW(TAG, "絵を断った: %s", why); return DRAW_BAD; }
    ESP_LOGI(TAG, "%s: 読むのに %d ms", s_job.deck ? "スライドか文書" : "絵", (int)((esp_timer_get_time() - t0) / 1000));
    s_pic = {s->pic, kPicMax, 0, 0, 0};
    s_shot = SHOT_WAIT;
    s_asked = 0;
    return DRAW_OK;
}

const char *draw_script() { return s && s_job.ok && s_job.deck ? s->fresh : ""; }

void draw_turn(int deck, int page) {
    if (!s) return;
    Slides &d = s->deck.plan;
    if (!deck || deck != s_deck || !d.pages) {   // 今のスライドを読み上げていない
        if (s_reading && !s_expect && d.phase == SLIDE_READING) slides_said(d);   // 読み終えた: 押されるのを待つか、終わり
        s_reading = false;
        return;
    }
    s_reading = true;
    if (s_expect && page != s_expect) return;   // 押す前の読み上げが、まだ残っている
    s_expect = 0;
    s_turn = page;
    s_told = s_live;
    if (page >= 1 && page <= d.pages) d.at = page - 1, d.phase = SLIDE_READING;   // 待たずに進んだ（sayDone）
}

static void turned(int dir, int page) {   // フリックの結果を相手の画面の上に出してもらう（dir 0 は、めくれなかった）
    char t[48];
    say_line(t, (size_t)snprintf(t, sizeof t, "{\"turn\":%d,\"page\":%d,\"pages\":%d}\n", dir, page, (int)s_pages));
}

const char *draw_tapped(bool can) {
    const auto ask = s_ask;
    s_ask = {};
    if (!ask.kind || !s || !s_page) return nullptr;
    Slides &d = s->deck.plan;
    if (!d.pages) {   // 文書: 前後のページへ
        const int to = s_page + ask.arg;
        const bool ok = ask.kind == 'f' && to >= 1 && to <= s_pages;
        if (ask.kind == 'f') turned(ok ? ask.arg : 0, ok ? to : (int)s_page);
        if (ok) s_turn = to;
        return nullptr;
    }
    const bool reply = ask.kind == 'p' && ask.arg >= 0 && ask.arg < d.page[d.at].links && d.page[d.at].to[ask.arg] == kReply;   // 返事は、話し直せなくても渡す
    const bool ok = (can || reply) && d.at == s_page - 1;   // だめなら、画面がまだ読み上げに追いついていない
    if (ask.kind == 'p' && ask.arg < 0) {   // 押せる所の外: 読み終えた最後のページなら、初めからもう一度（巻いた矢印の印）
        if (!ok || d.phase != SLIDE_ENDED || d.at != d.pages - 1 || !slides_load(d)) return nullptr;
    } else if (!ok || !(ask.kind == 'p' ? slides_pick(d, ask.arg) : slides_flick(d, ask.arg))) {
        if (ask.kind == 'f') turned(0, s_page);
        return nullptr;
    } else if (ask.kind == 'f') turned(ask.arg, d.at + 1);
    else if (ask.kind == 'p') {   // 押されたのが分かったことを、相手に光らせてもらう（次のページより先に送る）
        char hit[24];
        say_line(hit, (size_t)snprintf(hit, sizeof hit, "{\"hit\":%u}\n", (unsigned)s->now.link[ask.arg]));
    }
    if (d.phase == SLIDE_REPLIED) return s_answer = s->deck.answer[s_page - 1][ask.arg], nullptr;
    s_turn = s_expect = d.at + 1, s_second = true;
    return deck_route(s->deck, s->deck.say, d.at + 1, s->again, sizeof s->again) ? s->again : nullptr;
}

const char *draw_answer() {
    const char *a = s_answer;
    s_answer = nullptr;
    return a;
}

static void pick(const char *line) {   // svgpick <絵の番号> <node の id>…: 触った所を含む部品（描く側の svg_renderer_pick）
    unsigned shown;
    int at = 0, best = -1;
    if (sscanf(line, "svgpick %u%n", &shown, &at) != 1 || !s || !s_page || shown != s_id) return;   // 前の絵を触った
    const DrawPage &p = s->now;
    for (int id, n; sscanf(line + at, "%d%n", &id, &n) == 1; at += n)
        for (int k = 0; k < p.links; k++) if (p.link[k] == id && k > best) best = k;   // 重なっていれば、後ろ（上に描いた方）
    s_ask = {'p', best};   // -1: 押せる所の外
}

static void flick(const char *line) {   // svgflick <-1 か 1>: 並び順の前か後ろのページ
    int dir;
    if (sscanf(line, "svgflick %d", &dir) == 1 && (dir == 1 || dir == -1)) s_ask = {'f', dir};
}

static void tap(const char *line) {   // 前の描く側: svgtap <x> <y>。画面の左の 3 分の 1 なら前、ほかは次のページ
    int x;
    if (sscanf(line, "svgtap %d", &x) == 1) s_ask = {'f', x < s_width / 3 ? -1 : 1};
}

static void ask() {   // 写真の続きを頼む。動く絵は、4 つの瞬間を 1 枚にしてもらう（ms。draw.h の SHOT_MOMENTS と、それを説明する brain.cpp の文も同じ）
    char line[48];
    if (!s_pic.len && s->now.tracks) strcpy(line, "{\"shot\":0,\"at\":[300,1600,3100,5300]}\n");
    else snprintf(line, sizeof line, "{\"shot\":%u}\n", (unsigned)s_pic.len);
    say_line(line, strlen(line));
    fflush(stdout);
    s_asked = esp_timer_get_time();
}

DrawShot draw_shot(const char **jpeg, size_t *n) {
    const int64_t now = esp_timer_get_time();
    if (s_shot == SHOT_WAIT) {
        if (!linked() || now - s_start > kShotUs) s_shot = SHOT_NONE;
        else if (s_id && s_shown == s_id && now - s_asked > kAskUs) ask();   // 映ってから撮る。返事が来なければ、また頼む
    }
    *jpeg = s_pic.text;
    *n = s_pic.len;
    return s_shot;
}

static void shot_line(const char *line) {
    if (s_shot != SHOT_WAIT) return;
    const PictureStep step = picture_take(s_pic, line);
    if (step == PICTURE_MORE) ask();
    if (step == PICTURE_NONE) s_shot = SHOT_NONE;
    if (step != PICTURE_DONE) return;
    s_shot = s->now.tracks ? SHOT_MOMENTS : SHOT_OK;
    ESP_LOGI(TAG, "画面の写真が届いた（base64 で %u 字、絵を出してから %d ms）", (unsigned)s_pic.len, (int)((esp_timer_get_time() - s_start) / 1000));
}

static bool screen_line(const char *line) {   // 画面から来た行なら true
    if (strncmp(line, "svglink ", 8) == 0) return link_up(line), true;
    if (strncmp(line, "svgshot ", 8) == 0) return shot_line(line), true;
    if (strncmp(line, "svgtap ", 7) == 0) return tap(line), true;
    if (strncmp(line, "svgpick ", 8) == 0) return pick(line), true;
    if (strncmp(line, "svgflick ", 9) == 0) return flick(line), true;
    return false;
}

void draw_wire_start(int tx, int rx) {
    uart_config_t c = {};
    c.baud_rate = kWireBaud;
    c.data_bits = UART_DATA_8_BITS;
    c.source_clk = UART_SCLK_DEFAULT;
    c.stop_bits = UART_STOP_BITS_1;
    if (uart_driver_install(kWire, 1024, 0, 0, nullptr, 0) != ESP_OK || uart_param_config(kWire, &c) != ESP_OK ||
        uart_set_pin(kWire, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) ESP_LOGE(TAG, "画面への UART を始められない");
    uart_set_rx_full_threshold(kWire, 32);   // FIFO の 128 バイトのうち。既定の 120 では、割り込みが 0.04 ms 遅れるとあふれる
    gpio_pullup_en((gpio_num_t)rx);   // 線がないときに浮かせない
}

void draw_wire_poll() {
    static char line[512];   // svgshot の 1 行は 500 字まで
    static size_t n;
    const int64_t until = esp_timer_get_time() + 40 * 1000;
    for (char c; esp_timer_get_time() < until && uart_read_bytes(kWire, &c, 1, s_shot == SHOT_WAIT && s_pic.len ? pdMS_TO_TICKS(10) : 0) == 1;) {   // 写真は何十行にもなるので、続きを少し待つ
        if (c != '\n') {
            if (n < sizeof line) line[n++] = c;   // 長すぎる行は捨てる
            continue;
        }
        if (n < sizeof line) {
            line[n] = '\0';
            if (strncmp(line, "svglink ", 8) == 0) s_wire_heard = esp_timer_get_time();
            screen_line(line);
        }
        n = 0;
    }
}

bool draw_command(const char *line) {
    if (screen_line(line)) return true;
    if (strcmp(line, "drawshot") == 0) {
        const char *jpeg;
        size_t len;
        const DrawShot shot = draw_shot(&jpeg, &len);
        return printf("{\"drawshot\":%d,\"len\":%u}\n", (int)shot, (unsigned)len), true;
    }
    if (strncmp(line, "draw ", 5) != 0) return false;
    EXT_RAM_BSS_ATTR alignas(16) static char json[kDrawLine];   // jscan の 4.7
    char why[160];
    snprintf(json, sizeof json, "%s", line + 5);
    const DrawResult r = draw_show(js_parse(json, strlen(json)), why, sizeof why);
    printf("{\"draw\":%d}\n", (int)r);
    ESP_LOGI(TAG, "draw: %d %s", (int)r, why);
    return true;
}
