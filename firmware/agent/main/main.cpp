#include "apps/photo.h"
// 起動の順番と、イベントの口。状態を進めるのはこのタスクだけ。画面は mu のタスクが描くので、状態と画面の中身は mu の鍵を持って触る
// （入力を待つ間だけ放す。その間に mu が描く）。
//   UART / USB の口: 仕様と同じ名前のイベントを 1 行ずつ受け、遷移のたびに状態を JSON 1 行で返す（sc_console の形式）。
//     QEMU のテスト（test/qemu）も、手で打って確かめるときも、この口を使う
//   実機では、Wi-Fi・ブラウザのページ（net/）からのイベントもキューで受ける。セントリーモードの映像の比べもここで回す
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include "apps/log.h"
#include "apps/text.h"
#include "apps/touch.h"
#include "apps/ui.h"
#include "devices/devices.h"
#include "devices/vstream.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "face3d.h"
#include "jscan_cls.h"
#include "lip_aim.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "mode.h"
#include "muse_pair.h"
#include "mu_debug.h"   // mu.h と g_mu_swap
#include "robot/robot.h"
#include "sc_console.h"
#include "sdkconfig.h"
#include "voice/voice.h"
#if !CONFIG_SC_BOARD_QEMU
#include "voice/cloud_stt.h"
#endif
#if CONFIG_SC_BOARD_QEMU
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#else
#include "brain/brain.h"
#include "dict.h"
#include "draw.h"
#include "net/music.h"
#include "net/net.h"
#if !CONFIG_SC_BOARD_MOSAICO
#include "driver/usb_serial_jtag.h"
#endif
#endif

static QueueHandle_t s_events;
#if CONFIG_SC_BOARD_QEMU
static constexpr bool kDevice = false;
#else
static constexpr bool kDevice = true;   // 設定を打っている間は、口にもログにも何も出さない（sc_console_report）
#endif

// 手で打って確かめるときに読む 1 行（テストは JSON の行だけを見る）
static void log_summary(const sc_world_t *w) {
    static const char *SCREEN[] = {"Boot", "Onboarding", "Avatar", "Settings"};
    static const char *MODE[] = {"Idle", "Talk", "Announce", "Sentry", "VChat"};
    static const char *TALK[] = {"-", "connecting", "listening", "responding"};
    ESP_LOGI("mode", "%s %s talk=%s wifi=%d net=%d queue=%d%s", SCREEN[w->screen], MODE[w->mode], TALK[w->talk],
             w->wifi, w->internet, (int)w->queue, w->asleep ? " asleep" : "");
}

// ---------- ログ画面（apps/log） ----------
static vprintf_like_t s_log_out = vprintf;   // もとの出し先（シリアル）。ログは、ためるほかに、ここにも出す
static std::atomic<uint32_t> s_no_mem; static volatile uint32_t s_fail_n, s_fail_caps;   // 確保に失敗した回数と、最後の大きさと種類。どのタスクでも起きるので、ここでは覚えるだけ

static int on_log(const char *fmt, va_list ap) {
    va_list copy;
    va_copy(copy, ap);
    log_vprintf(fmt, copy);
    va_end(copy);
    return s_log_out(fmt, ap);
}

static void start_log() {
    char *mem = (char *)heap_caps_malloc_prefer(kLogMem, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (!mem) { ESP_LOGE("main", "ログ画面のメモリがない"); return; }
    log_init(mem);
    s_log_out = esp_log_set_vprintf(on_log);
    heap_caps_register_failed_alloc_callback([](size_t n, uint32_t caps, const char *) { s_no_mem++; s_fail_n = n; s_fail_caps = caps; });
    const char *why = "そのほか";
    esp_log_level_t level = ESP_LOG_WARN;
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: case ESP_RST_USB: case ESP_RST_EXT: why = "電源か USB"; level = ESP_LOG_INFO; break;
    case ESP_RST_SW: why = "自分で再起動"; level = ESP_LOG_INFO; break;
    case ESP_RST_PANIC: why = "エラーで停止"; break;
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: why = "止まったまま動かなくなった"; break;
    case ESP_RST_BROWNOUT: why = "電圧が足りない"; break;
    default: break;
    }
    ESP_LOG_LEVEL(level, LOG_NOTE, "起動した（%s）", why);
}

#if !CONFIG_SC_BOARD_QEMU
// 電池の残量と充電の様子を、アバターの頭の目盛りに出す。読めなければ、前のまま。電源の抜き挿しが見てすぐ分かるように、2 秒ごとに読む
static void battery_tick() {
    static const char *const kName[CHARGES] = {"none", "charging", "full"};
    static int64_t next;
    static int last = -1, last_charge = -1;
    const int64_t now = esp_timer_get_time();
    if (now < next) return;
    next = now + 2 * 1000 * 1000;
    BatteryState b;
    if (!devices_battery(&b)) return;
    const FaceCharge charge = b.charging ? CHARGE_ON : b.full ? CHARGE_FULL : CHARGE_NONE;
    if (b.percent == last && charge == last_charge) return;
    ESP_LOGI("main", "battery=%d charge=%s", b.percent, kName[charge]);
    last = b.percent, last_charge = charge;
    robot_battery(b.percent / 100.0f, charge);
}
#endif

// つながった・切れた・メモリが足りないことを、要点に残す
static void note_tick(const sc_world_t *w) {
    static bool wifi, internet, tailnet;
    static uint32_t no_mem;
    if (w->wifi != wifi) ESP_LOGI(LOG_NOTE, "Wi-Fi %s", w->wifi ? "につながった" : "が切れた");
    if (w->internet != internet) ESP_LOGI(LOG_NOTE, "インターネット%s", w->internet ? "につながった" : "が切れた");
    if (w->tailnet != tailnet) ESP_LOGI(LOG_NOTE, "Tailscale %s", w->tailnet ? "につながった" : "が切れた");
    wifi = w->wifi;
    internet = w->internet;
    tailnet = w->tailnet;
    uint32_t n = s_no_mem;
    if (n != no_mem) ESP_LOGW(LOG_NOTE, "メモリの確保に失敗した（%u 回。最後は %u B caps 0x%x、内蔵の空き %u 最大 %u）", (unsigned)(n - no_mem), (unsigned)s_fail_n, (unsigned)s_fail_caps, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    no_mem = n;
}

// 別のタスク（Wi-Fi・ページ）からのイベント。キューに積むだけ
static void post_async(const sc_event_t *e) { xQueueSend(s_events, e, 0); }

// ---------- セントリーモード: 1 分ごとに映像を比べる ----------
static uint8_t s_prev[kGrayW * kGrayH];
static bool s_have_prev;
static int64_t s_next_check;
static int64_t s_last_remote;
static constexpr int64_t kCheckUs = 60LL * 1000 * 1000;
static constexpr int64_t kRemoteHoldUs = 30LL * 1000 * 1000;   // 最後の首の操作から、遠隔操作が首を持ち続ける時間

// 前の映像と比べて、はっきり変わった点（輝度の差 24 より大）が 2% を超えたら「変わった」
static bool frame_changed(const uint8_t *now) {
    int moved = 0;
    for (int i = 0; i < kGrayW * kGrayH; i++) moved += abs((int)now[i] - (int)s_prev[i]) > 24;
    return moved * 100 > kGrayW * kGrayH * 2;
}

static void sentry_tick(const sc_world_t *w) {
    int64_t now = esp_timer_get_time();
    if (w->mode != SC_SENTRY) { s_have_prev = false; return; }
    if (now < s_next_check) return;
    s_next_check = now + kCheckUs;
    uint8_t g[kGrayW * kGrayH];
    if (!devices_camera_gray(g)) return;
    if (s_have_prev) {
        sc_event_t e = {};
        e.kind = SC_EV_SENTRY_FRAME;
        e.ok = frame_changed(g);
        post_async(&e);
    }
    memcpy(s_prev, g, sizeof g);
    s_have_prev = true;
}

// ---------- 画面: 顔か、2D の画面のどちらか（mu の部品 1 つ。描くのは mu のタスク） ----------
static_assert(kFaceW == kPanelW && kFaceH == kPanelH && kFaceBandRows >= kBandRows && kPanelH % kBandRows == 0, "顔は液晶と同じ大きさ");
static bool s_face_on, s_dirty;   // 顔を出すか / 2D の画面を描き直すか
static int64_t s_next_draw;       // 次に描いてよい時刻
static constexpr int64_t kFaceUs = 100 * 1000;   // 顔は 10 fps まで。実機で測ってから見直す
static int s_talk_fps = 30;       // 声が鳴っている間の口（日本語の 1 拍は 100〜150 ms なので、10 fps では追えない）
static int s_body_fps = 10;       // そのうち、画面を全部描き直すこま。残りは口の行だけ
static int64_t s_next_mouth;
static bool s_use_lips = true;    // 読み上げの口を、音素に合わせるか（false なら Realtime と同じ乱数）
static int64_t s_talk_until;      // 声が鳴り終わって、少しの間まで
static LipAim s_aim = {.sound_us = 7000};   // 口と画面の時刻合わせ。音は、読み上げの時計（voice_lips）より 7 ms 遅れて出る（I2S の DMA が送り終えた時刻で測った）
static mu_obj_t *s_screen;        // 液晶いっぱい。描き直すときはいつも全部なので、mu の帯はいつも液晶の幅
static int64_t s_update_us;       // 顔の頂点の計算にかかった時間（100 枚分）

// 顔は液晶の大きさで描き、2D の画面は液晶に合わせて広げる（apps/text.h の band_at）
static void draw_screen(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *) {
    const int y = dc->buf_area.y1, rows = mu_h(&dc->buf_area);
    assert(mu_w(&dc->buf_area) == kPanelW && rows <= kFaceBandRows);
    const Band b = band_at(dc->buf, y, rows);
    if (s_face_on) {
        face3d_band(y, rows, dc->buf);
        ui_home(b);
    } else {
        if (kUiScaled) memset(dc->buf, 0, kPanelW * rows * sizeof *dc->buf);   // 上下の余りで、画面が塗らないところ
        ui_band(b);
    }
}

// mu が 1 枚描き終えるたびに（mu のタスクで、鍵を持って）呼ぶ
static void drawn(const mu_frame_stats_t *f, void *) {
    static int64_t busy, render, px;
    static int frames;
    if (!s_face_on) {   // ログを見ている間に出すと、その行でまた描き直すことになる
        if (mode_world()->log == SC_LOFF && (!kDevice || mode_world()->kbd != SC_KSETTING)) ESP_LOGI("main", "ui: drawn in %d ms", (int)(f->total_us / 1000));
        return;
    }
    busy += f->total_us, render += f->render_us, px += f->px;
    LipReport r;
    if (f->watched && lip_seen(s_aim, f->watched, f->watched < s_talk_until, &r))
        ESP_LOGI("main", "talk: 口 %.1f fps（いちばん空いたところ %d ms）、音より平均 %+.0f ms（最大 %.0f ms）。口が見えるまで %d ms、全部描く 1 枚では %d ms", r.fps, r.gap_ms,
                 r.off_ms, r.worst_ms, (int)(s_aim.lag_us[0] / 1000), (int)(s_aim.lag_us[1] / 1000));
    if (++frames < 100) return;
    ESP_LOGI("main", "face: 1 枚 %d us（描く %d us、送り待ち %d us、画面の %d%%。ほかに頂点の計算 %d us）", (int)(busy / frames),
             (int)(render / frames), (int)((busy - render) / frames), (int)(px * 100 / frames / (kPanelW * kPanelH)), (int)(s_update_us / frames));
    busy = render = px = s_update_us = frames = 0;
}

static void screen_init() {
    mu_obj_t *scr = mu_screen_create();
    s_screen = mu_obj_create(scr, 0, 0, kPanelW, kPanelH);
    s_screen->draw = draw_screen;
    s_screen->flags |= MU_OPAQUE;
    mu_screen_load(scr);
    mu_add_frame_hook(drawn, nullptr);
    mu_watch_row(kPanelH * 7 / 10);   // 口のあたり。口だけを描いた後は、その口の行
}

static void show() {
#if CONFIG_SC_BOARD_MOSAICO
    if (mode_world()->kbd != SC_KASK) photo_clear();
#endif
    const sc_world_t *w = mode_world();
    bool face = w->screen == SC_AVATAR && w->mode != SC_SENTRY && !w->asleep && w->kbd == SC_KOFF && w->log == SC_LOFF;
    if (face != s_face_on) ESP_LOGI("ui", "avatar=%d", face);   // QEMU のテストが見る
    s_face_on = face;
    s_dirty = ui_show(w) || s_dirty;
}

// これから描く 1 枚の口を、それが見えている間に鳴る音の形にする
static void aim_mouth(int64_t now, bool full) {
    static FaceMouth shown;
    const LipWindow w = lip_aim(s_aim, now, full);
    if (s_use_lips && voice_lips(w.from, w.until, &shown)) robot_mouth(shown);
}

// 描く時刻なら、mu に 1 枚描かせる。2D の画面は、たまったイベントを全部受けてから 1 回だけ描く
static void draw_tick() {
    static int64_t last;
    int64_t t = esp_timer_get_time();
    s_dirty = ui_tick() || s_dirty;
    if (s_face_on && !s_dirty && t < s_next_draw && t < s_talk_until && t >= s_next_mouth) {   // 間のこま: 口だけ
        int y0, y1;
        s_next_mouth = std::max(s_next_mouth + 1000000 / s_talk_fps, t);
        aim_mouth(t, false);
        robot_face_mouth(&y0, &y1);
        mu_watch_row(y1 - 1);   // 口のいちばん下が液晶に出たら、見えた
        s_update_us += esp_timer_get_time() - t;
        const mu_area_t rows = {0, (int16_t)y0, kPanelW - 1, (int16_t)(y1 - 1)};
        if (y1 > y0) mu_obj_invalidate_area(&rows);
        return;
    }
    if (t < s_next_draw || (!s_face_on && !s_dirty)) return;
    const bool all = s_dirty;
    s_dirty = false;
    if (!s_face_on) return mu_obj_invalidate(s_screen);
    const int64_t every = t < s_talk_until ? 1000000 / s_body_fps : kFaceUs;
    s_next_mouth = t + 1000000 / s_talk_fps;
    s_next_draw = s_next_draw + every > t ? s_next_draw + every : t + every;
    float dt = (float)(t - last) * 1e-6f, at;   // at: 字幕の文のどこまで声が来たか
    last = t;
    EXT_RAM_BSS_ATTR static char cap[512];   // 読み上げている文（字幕。喋っていなければ空）
    const bool flow = (voice_caption(cap, sizeof cap, &at), ui_set_caption(cap, at, t));   // 字幕が流れている（流れ切った次の 1 枚も）
    aim_mouth(t, true);
    robot_face_update(dt < 0.2f ? dt : 0.2f);   // しばらく止まっていたときは、続きからゆっくり動かす
    s_update_us += esp_timer_get_time() - t;
    int y0, y1;   // 待機で画面の表示が変わらなければ、顔の変わった行だけ描き直す（字幕は流れるので全部）
    face3d_changed_rows(&y0, &y1);
    const mu_area_t rows = {0, (int16_t)y0, kPanelW - 1, (int16_t)(y1 - 1)};
    if (all || flow || mode_world()->mode != SC_IDLE) mu_obj_invalidate(s_screen);
    else if (y1 > y0) mu_obj_invalidate_area(&rows);
}

// 口パク: Realtime は、声の大きさと乱数で動かす（robot_tick）。読み上げは、描く直前に音素に合わせる（aim_mouth。鳴るのはどちらか 1 つ）
static void mouth_tick(int64_t now) {
    const float level = kDevice ? voice_level() + voice_rt_level() : 0;
    if (level > 0.01f || robot_lively()) {
        if (now >= s_talk_until) s_next_draw = now;   // 話し始めたら、次の 1 枚を待たない
        s_talk_until = now + 300 * 1000;
    }
    robot_voice(level);
}

// 変換中なら、見せる候補を入れる。QEMU のテストでは、仕様と同じ代わりの辞書を引く。読みと候補はログに出さない
static void offer_candidate() {
    sc_kb_t *kb = mode_kb();
    if (!kb->conv) return;
#if CONFIG_SC_BOARD_QEMU
    sc_console_dict(kb);
#else
    DictWord d = dict_find(kb->pre, sc_kb_stem(kb), kb->sel, text_drawable);
    sc_kb_offer(kb, d.text, d.bytes, d.n);
#endif
}

#if !CONFIG_SC_BOARD_QEMU
static char s_heard[512];   // 声で聞き取ったかな（エージェントに渡す）
static bool s_called;      // 顔を触って話しかけた（返事のあとで続きを聞いているのではない）
static const char *s_answer;   // スライドの #reply で押された <a> の中の文字（draw_answer。渡すまで残る）
#endif

static void apply_input(const sc_event_t *e, [[maybe_unused]] bool physical) {
    const sc_world_t *w = mode_world();
    int32_t alerts = w->n.stall_alerts, inbox = w->ag.inbox_len, saves = w->n.saves;
    sc_kbd_t was = w->kbd;
    sc_outfit_t outfit = w->outfit;
    sc_provider_t provider = w->provider;
    const bool stream = w->stream;
    static char typed[sizeof w->kb.text];   // 決めると消えるので、先に写しておく
    if (was != SC_KOFF) memcpy(typed, w->kb.text, sizeof typed);
    if (mode_post(e) != SC_OK) {
        sc_console_report(w, was, false, kDevice);
        return;
    }
    offer_candidate();
    if (e->kind == SC_EV_REMOTE_CMD) { s_last_remote = esp_timer_get_time(); s_have_prev = false; }   // 首を動かしたら比べ直す
    if (e->kind == SC_EV_SENTRY_START) s_next_check = esp_timer_get_time() + 3 * 1000 * 1000;   // 首が決めた向きに戻るのを待つ
#if !CONFIG_SC_BOARD_QEMU
    if (e->kind == SC_EV_WIFI_UP) ui_set_url(net_url());   // 見張りの画面の QR コード
    if (e->kind == SC_EV_INTERNET_UP) net_tailnet_start();
    if (w->n.stall_alerts > alerts) net_tg_send_photo("StackChan: 動きが止まりました（5 分間変化なし）");
    if (w->ag.inbox_len > inbox && w->ag.inbox[inbox] == SC_FROM_DEVICE) {
        char *photo = nullptr;
#if CONFIG_SC_BOARD_MOSAICO
        if (physical && was == SC_KASK && e->kind == SC_EV_KB_UP && w->kbd == SC_KOFF) photo = photo_take();
#endif
        brain_typed(e->kind == SC_EV_SLIDE_REPLY ? s_answer : typed, photo);
    }
    if (w->ag.inbox_len > inbox && w->ag.inbox[inbox] == SC_FROM_VOICE) brain_typed(s_heard);
    if (w->n.saves > saves) ui_set_item(w->kbd_item, net_save_config(kConfigKeys[w->kbd_item], typed) ? ITEM_SAVED : ITEM_FAILED);
    if (e->kind == SC_EV_WAKE || e->kind == SC_EV_HEARD || e->kind == SC_EV_SPEAK_END) s_called = e->kind == SC_EV_WAKE || (e->kind == SC_EV_SPEAK_END && e->how == SC_END_TOUCH);
    if (w->outfit != outfit) net_save_choice("outfit", w->outfit == SC_HACKER);
    if (w->provider != provider) net_save_choice("provider", w->provider == SC_PREALTIME);
#if CONFIG_SC_BOARD_MOSAICO
    if (w->stream != stream) vstream_set(w->stream);
#endif
    if (e->kind == SC_EV_SETTINGS_REBOOT) esp_restart();   // 保存した設定は、起動するときに読む
#else
    (void)alerts;
    (void)inbox;
    (void)saves;
    (void)outfit;
    (void)provider;
    (void)stream;
#endif
    if (was != SC_KOFF) memset(typed, 0, sizeof typed);
    show();
    if (sc_console_report(w, was, true, kDevice)) log_summary(w);
    fflush(stdout);
}
static void apply(const sc_event_t *e) { apply_input(e, false); }


#if !CONFIG_SC_BOARD_QEMU
static void show_reply(const char *text) {   // 本体への返事を、吹き出しに出す
    sc_event_t e = {};
    e.kind = SC_EV_BUBBLE_SHOW;
    e.arg = 1;
    if (!sc_can(mode_world(), &e)) return;
    e.arg = ui_set_reply(text);
    if (e.arg > 0) apply(&e);
}

// 吹き出しが見えている間を数え、30 秒さわらなければ閉じる（ユーザーの希望）。ページが替わったら数え直す
static void bubble_tick(const sc_world_t *w) {
    static int64_t since;
    static int32_t page;
    const int64_t now = esp_timer_get_time();
    const bool seen = s_face_on && w->bubble > 0 && (w->mode == SC_IDLE || (w->mode == SC_VCHAT && w->voice.phase != SC_VSPEAKING));
    if (!seen || w->bubble != page) since = now, page = w->bubble;
    if (!seen || now - since < 30 * 1000 * 1000) return;
    sc_event_t e = {};
    e.kind = SC_EV_BUBBLE_EXPIRE;
    apply(&e);
}

// 声の会話: 聞き終わったら頼みごととして渡し（渡せなければ終わる）、返事を喋り終えたら知らせる
static void chat_tick(const sc_world_t *w) {
    sc_event_t e = {};
    e.kind = w->voice.phase == SC_VSPEAKING ? SC_EV_SPEAK_END : SC_EV_HEARD;
    e.how = SC_END_DONE;
    int heard = e.kind == SC_EV_HEARD && w->voice.phase == SC_VLISTENING ? voice_heard(s_heard, sizeof s_heard) : -1;
    const UiListen st = (UiListen)voice_listen_stage();   // 画面の帯と顔に今の段を出す（聞き取ったかなは、考えている間に）
    if (heard < 0 && w->voice.phase == SC_VLISTENING && song_hushes_mic(draw_song_playing(), s_called, st)) heard = 0;   // 曲が鳴り始めた
    ui_set_listen(st);
    if (heard > 0) ui_set_heard(s_heard);
    robot_status(w->voice.phase == SC_VSPEAKING ? STATUS_SPEAK : w->voice.phase == SC_VTHINKING || st == UI_WRITING ? STATUS_THINK
                 : st == UI_HEARING ? STATUS_HEAR : STATUS_LISTEN);   // 文字にしている間も、考えている顔
    if (heard == 0 || (heard > 0 && !sc_can(w, &e))) e.kind = SC_EV_HEARD_NOTHING;
    if (heard >= 0 || (e.kind == SC_EV_SPEAK_END && !voice_busy() && sc_can(w, &e))) apply(&e);
}

// Realtime の会話: voice/realtime.cpp で起きたこと（VoiceRt の並び）を、仕様のイベントにして渡す
static void talk_tick(const sc_world_t *w) {
    static const sc_event_kind_t KIND[] = {SC_EV_TALK_END, SC_EV_TALK_CONNECTED, SC_EV_TALK_CONNECT_FAIL, SC_EV_USER_SPOKE,
                                           SC_EV_RESPONSE_DONE, SC_EV_TALK_DROP, SC_EV_TALK_END, SC_EV_BARGE_IN};
    robot_status(w->talk == SC_TRESPONDING ? STATUS_SPEAK : w->talk == SC_TLISTENING ? STATUS_LISTEN : STATUS_THINK);
    for (int r; (r = voice_rt_event()) != VRT_NONE;) {
        sc_event_t e = {};
        e.kind = KIND[r];
        if (sc_can(mode_world(), &e)) apply(&e);
    }
}

// 積んだ通知は、仕様が許すとき（待機中でエージェントが手すき）に読み上げ始め、鳴り終わったら知らせる
static void speak_tick() {
    if (mode_world()->mode == SC_VCHAT) return chat_tick(mode_world());
    if (mode_world()->mode == SC_TALK) return talk_tick(mode_world());
    sc_event_t e = {};
    e.kind = mode_world()->mode == SC_ANNOUNCE ? SC_EV_ANNOUNCE_END : SC_EV_DRAIN_QUEUE;
    e.how = SC_END_DONE, e.ok = voice_ready();
    if ((e.kind == SC_EV_ANNOUNCE_END && voice_busy()) || !sc_can(mode_world(), &e)) return;
    apply(&e);
}

static bool announce(const char *text) {   // 通知として積む（読み上げは speak_tick）
    sc_event_t e = {};
    e.kind = SC_EV_NOTICE;
    const int32_t queued = mode_world()->queue;
    apply(&e);
    return mode_world()->queue > queued && voice_push(text);
}

static int ask_music(const js_val *input, char *why, size_t n) { return (int)music_call(input, why, n); }

static void music_tick() {   // 頼んだあとで曲ができなかったら、声と吹き出しで伝える
    const char *why = music_trouble();
    if (!why) return;
    show_reply(why);
    announce(why);
}

static void slides_tick() {   // スライドは、話に合わせてめくる。隣の画面が触られたら、話す文から合成し直す（音は取っておかない）
    int deck, page;
    sc_event_t e;
    const bool told = voice_page(&deck, &page), can = replay_tap(mode_world(), &e);
    if (const char *script = draw_tapped(can)) {
        if (e.kind != SC_EV_NOTICE) apply(&e);
        if (!announce(script)) ESP_LOGW("main", "スライドを話し直せない");
    } else draw_turn(told ? deck : 0, page);
    if ((s_answer = draw_answer())) {   // #reply: 中の文字を、本体で打った文として渡す
        sc_event_t r = {};
        r.kind = SC_EV_SLIDE_REPLY;
        if (sc_can(mode_world(), &r)) apply(&r);
        else ESP_LOGW("main", "スライドの返事を渡せない（止めているか、受け箱がいっぱい）");
    }
}
#endif

static void touched(bool down, int x, int y, int64_t t) {   // x, y は液晶の座標
#if CONFIG_SC_BOARD_MOSAICO
    static PhotoTap tap;
    auto action = tap.update(down, mode_world()->kbd == SC_KASK, photo_review(), screen_x(x), y);
    if (action != PhotoTap::Pass) {
        touch_activity(mode_world(), t);
        if (action != PhotoTap::Block) {
            photo_action(action, mosaico_photo);
            s_dirty = true;
        }
        return;
    }
#endif
    x = screen_x(x), y = screen_y(y);
    sc_event_t e;
    if (!touch_event(mode_world(), down, x, y, t, &e)) return;
    if (e.kind == SC_EV_LOG_SCROLL && e.arg > 0 && !logview_more()) return;   // もう古い行がない
    apply_input(&e, true);
}

static void console_line(char *line) {
#if CONFIG_SC_BOARD_MOSAICO   // USB で続けて送る中身を flash に書く（flash・crc。devices/mosaico_usb.c）・文字にする（stt pcm <サンプル数>。stt mic はマイクで聞く）。PC は agent/mosaico_usb_send.py
    if (!strcmp(line,"producer on") || !strcmp(line,"producer off")) {
        brain_producer_link(!strcmp(line,"producer on"));
        printf("\n@producer %d\n",brain_producer_live()); fflush(stdout);
        return;
    }
    if (!strcmp(line,"producer tap")) {
        const sc_world_t *w = mode_world();
        if (!brain_producer_live() || w->kbd != SC_KOFF || w->screen != SC_AVATAR ||
            w->mode != SC_IDLE || w->log != SC_LOFF || !w->configured) return;
        sc_event_t tap = {};
        if (w->asleep) { tap.kind = SC_EV_TOUCH; apply(&tap); }
        if (w->bubble) { tap.kind = SC_EV_BUBBLE_EXPIRE; if (sc_can(w,&tap)) apply(&tap); }
        if (!w->field) { tap.kind = SC_EV_TOUCH; if (sc_can(w,&tap)) apply(&tap); }
        tap.kind = SC_EV_KBD_ASK;
        if (sc_can(w,&tap)) apply(&tap);
        return;
    }
    if (mosaico_usb_command(line)) return;
    if (!strcmp(line, "snapshot")) { extern void mosaico_snapshot(); return mosaico_snapshot(); }
    if (strncmp(line, "stt ", 4) == 0) return voice_stt_test(line + 4);
    if (strcmp(line, "muse pair") == 0) muse_pair_request();
#endif
#if !CONFIG_SC_BOARD_QEMU
    if (strncmp(line, "sttfmt", 6) == 0) {   // クラウドに送る音の形式: sttfmt pcm / sttfmt opus <kbps> <complexity>（次に聞くときから）
        int kbps = 0, cplx = 5;
        if (sscanf(line, "sttfmt opus %d %d", &kbps, &cplx) < 1) kbps = 0;
        cloud_stt_format(kbps, cplx);
        printf("{\"sttfmt\":\"%s\",\"kbps\":%d,\"complexity\":%d}\n", kbps ? "opus" : "pcm", kbps, cplx);
        fflush(stdout);
        return;
    }
#endif
    if (strcmp(line, "stacks") == 0) {   // 内蔵 RAM の空きと、名前の分かるタスクのスタックの最小の空き（スタックを縮める前に測る）
        static const char *const names[] = {"main", "mu", "brain", "stt", "tts", "speaker", "ml_wg_mgr", "ml_derp_tx", "ml_coord", "ml_net_io", "tg_send",
                                            "wifi", "tiT", "sys_evt", "esp_timer", "Tmr Svc", "ipc0", "ipc1", "IDLE0", "IDLE1", "TinyUSB", "tusb_task",
                                            "zclaw", "agent", "cron", "httpd", "tg_photo", "usb"};
        printf("{\"stacks\":{\"internal\":%u,\"largest\":%u,\"min\":%u,\"dma\":%u,\"dma_largest\":%u,\"tasks\":[", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
        bool first = true;
        for (const char *n : names) {
            TaskHandle_t t = xTaskGetHandle(n);
            if (!t) continue;
            StackType_t *base = xTaskGetStackStart(t);
            printf("%s{\"name\":\"%s\",\"free_min\":%u,\"where\":\"%s\"}", first ? "" : ",", n, (unsigned)uxTaskGetStackHighWaterMark(t),
                   esp_ptr_internal(base) ? "internal" : "psram");
            first = false;
        }
        printf("]}}\n");
        fflush(stdout);
        return;
    }
    if (strncmp(line, "muprio ", 7) == 0) { vTaskPrioritySet(xTaskGetHandle("mu"), atoi(line + 7)); printf("{\"muprio\":%d}\n", (int)uxTaskPriorityGet(xTaskGetHandle("mu"))); return; }   // 描く優先度を試す
    if (strncmp(line, "muswap", 6) == 0) { if (line[6]) g_mu_swap = atoi(line + 7); printf("{\"muswap\":%d}\n", g_mu_swap); return; }   // 液晶へ送る前のバイトの入れ替え（mu_debug.h）
    if (strncmp(line, "idle ", 5) == 0) {   // 待機の動きを試す: idle <motion.cpp の kBeats の番号>
        robot_idle_play(atoi(line + 5));
        return;
    }
    if (strncmp(line, "lips ", 5) == 0) {   // 口パクを試す: lips <1 音素 / 0 乱数> <口の fps> <音より先に動かす ms> <全体の fps>
        int on = 1, lead = (int)lroundf(s_aim.lead * 1000);
        sscanf(line + 5, "%d %d %d %d", &on, &s_talk_fps, &lead, &s_body_fps);
        s_use_lips = on, s_aim.lead = lead * 1e-3f, s_talk_fps = std::max(s_talk_fps, 1), s_body_fps = std::max(s_body_fps, 1);
        printf("{\"lips\":%d,\"fps\":%d,\"lead\":%d,\"body\":%d}\n", on, s_talk_fps, lead, s_body_fps), fflush(stdout);
        return;
    }
    if (strcmp(line, "battery") == 0) {   // 電池の残量（-1 は分からない）と充電の様子、読むのにかかった時間
        BatteryState b = {-1, false, false};
        const int64_t t0 = esp_timer_get_time();
        devices_battery(&b);
        printf("{\"battery\":%d,\"charging\":%d,\"full\":%d,\"us\":%d}\n", b.percent, b.charging, b.full, (int)(esp_timer_get_time() - t0)), fflush(stdout);
        return;
    }
    if (strcmp(line, "reboot") == 0) esp_restart();   // provision.ps1 が設定を書いたあと（esptool の reset では、ESP-Mosaico はダウンロードモードに入ったまま）
#if defined(__XTENSA__)   // PIE は ESP32-S3 だけ（ESP-Mosaico の ESP32-S31 は RISC-V）
    if (strncmp(line, "rain", 4) == 0) { extern int g_rain_test; g_rain_test = atoi(line + 4); printf("{\"rain\":%d}\n", g_rain_test); return; }   // 試験用: 考え中の文字の雨（0 消す・1 地の文・2 コード入り）
    if (strcmp(line, "jscan") == 0) { jscan_probe_start(); return; }   // PIE の分類を試す（docs/jscan-spec.md の 8 章）
#endif
#if CONFIG_SC_BOARD_MOSAICO
    if (!strcmp(line, "sg90 on") || !strcmp(line, "sg90 off")) return net_save_choice("sg90", !strcmp(line, "sg90 on"));   // 次の起動から効く
#endif
#if !CONFIG_SC_BOARD_QEMU
    if (draw_command(line)) return;
    if (strncmp(line, "cfg ", 4) == 0) {   // 設定を書く: cfg <key> <value>（agent/provision.ps1 が送る）
        char *key = line + 4, *value = strchr(key, ' ');
        if (value) *value++ = '\0';
        printf("{\"cfg\":\"%s\"}\n", value && net_save_config(key, value) ? "ok" : "bad");
        fflush(stdout);
        return;
    }
    if (strncmp(line, "ask ", 4) == 0) {   // 声の代わりに頼む: ask <文>。声の会話を始めて、聞き取った文として渡す
        strlcpy(s_heard, line + 4, sizeof s_heard);
        static const sc_event_kind_t CALL[] = {SC_EV_WAKE, SC_EV_HEARD};
        for (const sc_event_kind_t kind : CALL) {
            sc_event_t e = {};
            e.kind = kind;
            if (!sc_can(mode_world(), &e)) { printf("{\"ask\":\"busy\"}\n"); return; }
            apply(&e);
        }
        return;
    }
    if (strncmp(line, "say ", 4) == 0) {   // 読み上げを試す: say <文>
        printf("{\"say\":\"%s\"}\n", announce(strcmp(line + 4, "slides") ? line + 4 : draw_script()) ? "ok" : "busy"), fflush(stdout);
        return;
    }
#endif
    sc_event_t e;
    bool configured = false;
    sc_outfit_t outfit = SC_BARE;
    sc_provider_t provider = SC_PTEXT;
    switch (sc_console_parse(line, &e, &configured, &outfit, &provider)) {
    case SC_LINE_EMPTY: return;
    case SC_LINE_BAD: printf("{\"error\":\"bad_line\"}\n"); return;
    case SC_LINE_INIT:
        mode_init(configured, outfit, provider);
        show();
        sc_console_dump(mode_world());
        fflush(stdout);
        return;
    case SC_LINE_EVENT: apply(&e); return;
    }
}

static void state_json(char *buf, size_t n) {   // ページの /state（別のタスクから読むが、数を読むだけ）
    static const char *MODE[] = {"Idle", "Talk", "Announce", "Sentry", "VChat"};
    const sc_world_t *w = mode_world();
    snprintf(buf, n, "{\"mode\":\"%s\",\"still\":%d,\"alerts\":%d,\"remote\":%s,\"tailnet\":%s,\"heap\":%u,\"heap_block\":%u,\"heap_min\":%u}", MODE[w->mode], (int)w->still,
             (int)w->n.stall_alerts, w->remote ? "true" : "false", w->tailnet ? "true" : "false",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

static int read_byte(uint8_t *c) {
#if CONFIG_SC_BOARD_QEMU
    return uart_read_bytes(UART_NUM_0, c, 1, pdMS_TO_TICKS(20));
#elif CONFIG_SC_BOARD_MOSAICO
    return devices_console_read(c);
#else
    return usb_serial_jtag_read_bytes(c, 1, pdMS_TO_TICKS(esp_timer_get_time() < s_talk_until ? 10 : 20));   // 話す間は、次の 1 枚に遅れない
#endif
}

extern "C" void app_main(void) {
    if (muse_pair_wanted()) muse_pair_run();   // Muse とのペアリングだけの起動。戻らない
    voice_init();   // 内蔵 RAM の大きな連続領域は、ほかより先に取る
    voice_listen_init();   // 文字起こしのモデル（区画を mmap する）も、起動のタスクで開く
    start_log();
    s_events = xQueueCreate(16, sizeof(sc_event_t));
    devices_init();
    mu_lock(-1);   // ここからは、入力を待つ間だけ放す
    screen_init();
    text_init();
    face3d_init();
#if CONFIG_SC_BOARD_QEMU
    mode_init(false, SC_BARE, SC_PTEXT);  // QEMU では未設定として起動する
    ui_set_reply("見本です。長い返事は、2 行ずつに分けて出します。タップすると次に進みます。\n"
                 "ここが最後のページです。タップすると閉じます。");
#else
    static NetConfig cfg;
    bool configured = net_load_config(&cfg);
    cloud_stt_load();
    mode_init(configured, net_load_choice("outfit") ? SC_HACKER : SC_BARE, net_load_choice("provider") ? SC_PREALTIME : SC_PTEXT);
    for (int i = 0; i < SC_SETTING_ITEMS; i++) ui_set_item(i, net_has_config(&cfg, i) ? ITEM_SET : ITEM_EMPTY);
    size_t dict_bytes = 0;
    int64_t t0 = esp_timer_get_time();
    const uint8_t *dict = devices_dict(&dict_bytes);
    if (dict && dict_open(dict, dict_bytes)) ESP_LOGI("main", "dict: 開いた（%d ms）", (int)((esp_timer_get_time() - t0) / 1000));
    else ESP_LOGW("main", "dict: 辞書がないか壊れている。agent/dict.ps1 で書き込む（かなのままなら打てる）");
#endif
    sc_event_t boot = {};
    boot.kind = SC_EV_BOOT_DONE;
    mode_post(&boot);
    show();
    draw_tick();
#if CONFIG_SC_BOARD_QEMU
    uart_driver_install(UART_NUM_0, 1024, 0, 0, nullptr, 0);
    uart_vfs_dev_use_driver(UART_NUM_0);
#else
#if !CONFIG_SC_BOARD_MOSAICO   // ESP-Mosaico のコンソールは devices_init が用意する（USB の CDC）
    usb_serial_jtag_driver_config_t uc = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    uc.rx_buffer_size = 1024;   // 絵の写真の 1 行（500 字まで）が、読む前にあふれないように
    usb_serial_jtag_driver_install(&uc);
    draw_wire_start(17, 18);   // 隣の画面への線。PORT.C の黄が送信、白が受信
#else   // SG90 と画面への線は H1 の同じ 2 本を使うので、どちらか一方（コンソールの sg90 on / off で選ぶ）
    if (net_load_choice("sg90")) devices_sg90_start(), robot_sg90();
    else draw_wire_start(46, 47);   // 右のヘッダー H1 の 2 番が送信、4 番が受信。TX0・RX0 の端子には起動のログが流れるので使わない
#endif
    brain_init({apply, motion_name, robot_play, draw_show, draw_script, draw_shot, draw_screen, music_ready, ask_music, show_reply, voice_push});
    if (configured) {
        net_tg_start();
        net_start(&cfg, post_async);
        net_web_start(post_async, state_json);
        muse_vm_start(state_json);
    } else {
        ESP_LOGW("main", "Wi-Fi の設定がない。PC で agent/provision.ps1 を実行して書き込む");
    }
#endif
    printf("SC_READY\n");
    fflush(stdout);

    EXT_RAM_BSS_ATTR static char line[16 * 1024];   // 絵を手で試す行（draw …）が入る長さ
    size_t n = 0;
    int64_t last_tick = esp_timer_get_time();
    for (;;) {
        sc_event_t e;
        while (xQueueReceive(s_events, &e, 0) == pdTRUE) apply(&e);
        const sc_world_t *w = mode_world();
        note_tick(w);
#if !CONFIG_SC_BOARD_QEMU   // QEMU のテストはトレースどおりのイベントだけを流すので、時間で起きることは止めておく
        sentry_tick(w);
        battery_tick();
        bool tailnet = net_tailnet_tick();   // 通知の取りこぼしがないよう、状態どうしを見比べる
        if (w->internet && tailnet != w->tailnet) {
            sc_event_t t = {};
            t.kind = tailnet ? SC_EV_TAILNET_UP : SC_EV_TAILNET_DOWN;
            apply(&t);
        }
        brain_tick(w);
        bubble_tick(w);
        bool tool_holds = false;
        for (int ch = 0; ch < SC_CH_COUNT; ch++) tool_holds |= (w->req >> (ch * SC_SRC_COUNT + SC_SRC_TOOL)) & 1;
        if (tool_holds && !robot_acting()) {   // 頼まれた動きが終わった
            sc_event_t t = {};
            t.kind = SC_EV_TOOL_LEASE_EXPIRE;
            apply(&t);
        }
        bool remote_holds = (w->req & (1u << ((int)SC_CH_HEAD * (int)SC_SRC_COUNT + (int)SC_SRC_REMOTE))) != 0;
        if (remote_holds && esp_timer_get_time() - s_last_remote > kRemoteHoldUs) {
            sc_event_t r = {};
            r.kind = SC_EV_REMOTE_RELEASE;
            apply(&r);
        }
#endif
        static TouchSample touch;
        while (devices_touch(&touch)) touched(touch.down, touch.x, touch.y, touch.t);
#if !CONFIG_SC_BOARD_QEMU
        touched(touch.down, touch.x, touch.y, esp_timer_get_time());   // 動かない指の長押しと、さわらないと閉じるもの
#endif
        int64_t now = esp_timer_get_time();
        float dt = (float)(now - last_tick) * 1e-6f;
        last_tick = now;
        if (dt > 0.5f) dt = 0.5f;
        mouth_tick(now);
        robot_tick(dt);   // 首も顔も、同じ動きから動かす
        draw_tick();
#if !CONFIG_SC_BOARD_QEMU
        speak_tick();
        slides_tick();
        music_tick();
        mu_unlock();
        draw_wire_poll();
        mu_lock(-1);
#endif
        for (size_t got = 0; got < sizeof line; got++) {   // 1 周は顔の 1 枚より長くかかるので、届いている分は続けて読む
            uint8_t c;
            mu_unlock();
            const int ok = read_byte(&c);
            mu_lock(-1);
            if (ok != 1) break;
#if CONFIG_SC_BOARD_QEMU   // 仮想液晶は 1 枚に約 350 ms かかる。イベントを待たせないように、1 秒届かなければ描く
            s_next_draw = esp_timer_get_time() + 1000 * 1000;
#endif
            bool secret = n >= 4 && memcmp(line, "cfg ", 4) == 0 && c != '\n' && c != '\r';   // 設定の値は見せない
            const bool link = n >= 3 && (memcmp(line, "svg", 3) == 0 || memcmp(line, "dra", 3) == 0) && c != '\n';   // 絵の行は長いので、見せ返さない
            if (!secret && !link) putchar(c == '\r' ? '\n' : (char)c);   // 打った字を見せる
            if (c == '\n' || c == '\r') {
                line[n] = '\0';
                console_line(line);
                n = 0;
            } else if (n + 1 < sizeof line) {
                line[n++] = (char)c;
            }
        }
    }
}
