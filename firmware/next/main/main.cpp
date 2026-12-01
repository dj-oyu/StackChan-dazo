// 起動の順番と、イベントの口。状態を進めるのも、画面を描くのもこのタスクだけ。
//   UART / USB の口: 仕様と同じ名前のイベントを 1 行ずつ受け、遷移のたびに状態を JSON 1 行で返す（sc_console の形式）。
//     QEMU のテスト（test/qemu）も、手で打って確かめるときも、この口を使う
//   実機では、Wi-Fi・ブラウザのページ（net/）からのイベントもキューで受ける。セントリーモードの映像の比べもここで回す
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "apps/ui.h"
#include "devices/devices.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "face3d.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "mode.h"
#include "robot/robot.h"
#include "sc_console.h"
#include "sdkconfig.h"
#if CONFIG_SC_BOARD_QEMU
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#else
#include "driver/usb_serial_jtag.h"
#include "net/net.h"
#endif

static QueueHandle_t s_events;

// 手で打って確かめるときに読む 1 行（テストは JSON の行だけを見る）
static void log_summary(const sc_world_t *w) {
    static const char *SCREEN[] = {"Boot", "Onboarding", "Avatar", "Settings", "Updating", "SafeMode", "PowerOff"};
    static const char *MODE[] = {"Idle", "Talk", "Announce", "Sentry"};
    static const char *TALK[] = {"-", "connecting", "listening", "responding"};
    ESP_LOGI("mode", "%s %s talk=%s wifi=%d net=%d queue=%d%s", SCREEN[w->screen], MODE[w->mode], TALK[w->talk],
             w->wifi, w->internet, (int)w->queue, w->asleep ? " asleep" : "");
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

// ---------- 画面: 顔か、2D の画面のどちらか ----------
static_assert(kFaceW == kScreenW && kFaceH == kScreenH && kFaceBandRows >= kBandRows, "顔は画面と同じ大きさ");
static bool s_face_on;
static int64_t s_next_face;   // 次に顔を描く時刻
static constexpr int64_t kFaceUs = 100 * 1000;   // 顔は 10 fps まで。実機で測ってから見直す

static void draw_screen() {
    for (int y = 0; y < kScreenH; y += kBandRows) {
        uint16_t *px = devices_band();
        if (s_face_on) face3d_band(y, kBandRows, px);
        else ui_band({px, y, kBandRows});
        devices_send_band(y, px);
    }
}

static void show() {
    const sc_world_t *w = mode_world();
    bool face = w->screen == SC_AVATAR && w->mode != SC_SENTRY && !w->asleep;
    if (face != s_face_on) ESP_LOGI("ui", "avatar=%d", face);   // QEMU のテストが見る
    s_face_on = face;
    if (!ui_show(w) || face) return;   // 顔は face_tick が描く
    int64_t t = esp_timer_get_time();
    draw_screen();
    ESP_LOGI("main", "ui: drawn in %d ms", (int)((esp_timer_get_time() - t) / 1000));
}

// 顔を 1 枚描く時刻なら描く
static void face_tick() {
    static int64_t last, busy, update;
    static int frames;
    int64_t t = esp_timer_get_time();
    if (!s_face_on || t < s_next_face) return;
    s_next_face = s_next_face + kFaceUs > t ? s_next_face + kFaceUs : t + kFaceUs;
    float dt = (float)(t - last) * 1e-6f;
    last = t;
    robot_face_update(dt < 0.2f ? dt : 0.2f);   // しばらく止まっていたときは、続きからゆっくり動かす
    update += esp_timer_get_time() - t;
    draw_screen();
    busy += esp_timer_get_time() - t;
    if (++frames < 100) return;
    ESP_LOGI("main", "face: 1 枚 %d us（うち頂点の計算 %d us）", (int)(busy / frames), (int)(update / frames));
    busy = update = frames = 0;
}

static void apply(const sc_event_t *e) {
    int32_t alerts = mode_world()->n.stall_alerts;
    sc_err_t err = mode_post(e);
    if (err != SC_OK) {
        printf("{\"error\":\"%s\"}\n", err == SC_ERR_CAPACITY ? "capacity" : "not_enabled");
        return;
    }
    const sc_world_t *w = mode_world();
    if (e->kind == SC_EV_REMOTE_CMD) { s_last_remote = esp_timer_get_time(); s_have_prev = false; }   // 首を動かしたら比べ直す
    if (e->kind == SC_EV_SENTRY_START) s_next_check = esp_timer_get_time() + 3 * 1000 * 1000;   // 首が決めた向きに戻るのを待つ
#if !CONFIG_SC_BOARD_QEMU
    if (e->kind == SC_EV_WIFI_UP) ui_set_url(net_url());   // 見張りの画面の QR コード
    if (e->kind == SC_EV_INTERNET_UP) net_tailnet_start();
    if (w->n.stall_alerts > alerts) net_tg_send_photo("StackChan: 動きが止まりました（5 分間変化なし）");
#else
    (void)alerts;
#endif
    show();
    log_summary(w);
    sc_console_dump(w);
    fflush(stdout);
}

static void console_line(char *line) {
#if !CONFIG_SC_BOARD_QEMU
    if (strncmp(line, "cfg ", 4) == 0) {   // 設定を書く: cfg <key> <value>（next/provision.ps1 が送る）
        char *key = line + 4, *value = strchr(key, ' ');
        if (value) *value++ = '\0';
        printf("{\"cfg\":\"%s\"}\n", value && net_save_config(key, value) ? "ok" : "bad");
        fflush(stdout);
        return;
    }
#endif
    sc_event_t e;
    bool configured = false;
    switch (sc_console_parse(line, &e, &configured)) {
    case SC_LINE_EMPTY: return;
    case SC_LINE_BAD: printf("{\"error\":\"bad_line\"}\n"); return;
    case SC_LINE_INIT:
        mode_init(configured);
        show();
        sc_console_dump(mode_world());
        fflush(stdout);
        return;
    case SC_LINE_EVENT: apply(&e); return;
    }
}

static void state_json(char *buf, size_t n) {   // ページの /state（別のタスクから読むが、数を読むだけ）
    static const char *MODE[] = {"Idle", "Talk", "Announce", "Sentry"};
    const sc_world_t *w = mode_world();
    snprintf(buf, n, "{\"mode\":\"%s\",\"still\":%d,\"alerts\":%d,\"remote\":%s,\"tailnet\":%s,\"heap\":%u,\"heap_min\":%u}", MODE[w->mode], (int)w->still,
             (int)w->n.stall_alerts, w->remote ? "true" : "false", w->tailnet ? "true" : "false",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

static int read_byte(uint8_t *c) {
#if CONFIG_SC_BOARD_QEMU
    return uart_read_bytes(UART_NUM_0, c, 1, pdMS_TO_TICKS(20));
#else
    return usb_serial_jtag_read_bytes(c, 1, pdMS_TO_TICKS(20));
#endif
}

extern "C" void app_main(void) {
    s_events = xQueueCreate(16, sizeof(sc_event_t));
    devices_init();
    face3d_init();
#if CONFIG_SC_BOARD_QEMU
    mode_init(false);  // QEMU では未設定として起動する
#else
    static NetConfig cfg;
    bool configured = net_load_config(&cfg);
    mode_init(configured);
#endif
    sc_event_t boot = {};
    boot.kind = SC_EV_BOOT_DONE;
    mode_post(&boot);
    show();
#if CONFIG_SC_BOARD_QEMU
    uart_driver_install(UART_NUM_0, 1024, 0, 0, nullptr, 0);
    uart_vfs_dev_use_driver(UART_NUM_0);
#else
    usb_serial_jtag_driver_config_t uc = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb_serial_jtag_driver_install(&uc);
    if (configured) {
        net_start(&cfg, post_async);
        net_web_start(post_async, state_json);
    } else {
        ESP_LOGW("main", "Wi-Fi の設定がない。PC で next/provision.ps1 を実行して書き込む");
    }
#endif
    printf("SC_READY\n");
    fflush(stdout);

    static char line[512];
    size_t n = 0;
    int64_t last_tick = esp_timer_get_time();
    for (;;) {
        sc_event_t e;
        while (xQueueReceive(s_events, &e, 0) == pdTRUE) apply(&e);
#if !CONFIG_SC_BOARD_QEMU   // QEMU のテストはトレースどおりのイベントだけを流すので、時間で起きることは止めておく
        const sc_world_t *w = mode_world();
        sentry_tick(w);
        bool tailnet = net_tailnet_up();   // 通知の取りこぼしがないよう、状態どうしを見比べる
        if (w->internet && tailnet != w->tailnet) {
            sc_event_t t = {};
            t.kind = tailnet ? SC_EV_TAILNET_UP : SC_EV_TAILNET_DOWN;
            apply(&t);
        }
        bool remote_holds = (w->req & (1u << ((int)SC_CH_HEAD * (int)SC_SRC_COUNT + (int)SC_SRC_REMOTE))) != 0;
        if (remote_holds && esp_timer_get_time() - s_last_remote > kRemoteHoldUs) {
            sc_event_t r = {};
            r.kind = SC_EV_REMOTE_RELEASE;
            apply(&r);
        }
        if (devices_poll_long_press() && w->mode == SC_SENTRY) {   // 本体の画面の長押しで見張りを終える
            sc_event_t s = {};
            s.kind = SC_EV_SENTRY_STOP;
            apply(&s);
        }
#endif
        int64_t now = esp_timer_get_time();
        float dt = (float)(now - last_tick) * 1e-6f;
        last_tick = now;
        robot_tick(dt < 0.5f ? dt : 0.5f);   // 首も顔も、同じ動きから動かす
        face_tick();
        uint8_t c;
        if (read_byte(&c) != 1) continue;
#if CONFIG_SC_BOARD_QEMU   // 仮想液晶は 1 枚に約 350 ms かかる。イベントを待たせないように、1 秒届かなければ描く
        s_next_face = esp_timer_get_time() + 1000 * 1000;
#endif
        bool secret = n >= 4 && memcmp(line, "cfg ", 4) == 0 && c != '\n' && c != '\r';   // 設定の値は見せない
        if (!secret) putchar(c == '\r' ? '\n' : (char)c);   // 打った字を見せる
        if (c == '\n' || c == '\r') {
            line[n] = '\0';
            console_line(line);
            n = 0;
        } else if (n + 1 < sizeof line) {
            line[n++] = (char)c;
        }
    }
}
