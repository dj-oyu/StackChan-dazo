// 実機: M5Stack CoreS3 + StackChan の胴体。ピン・番地・レジスターは元のファーム（main/hal/board/stackchan.cc、
// main/hal/hal_servo.cpp、main/hal/hal_io_expander.cpp、stackchan_camera.cc）と同じ。
//   I2C(1) SDA=12 SCL=11: AXP2101 0x34（電源・バックライト）/ AW9523 0x58（液晶・アンプのリセット）/ FT6336 0x38（タッチ）/
//                         GC0308（カメラ。esp_video が使う）/ 胴体の PY32 0x6F（サーボの電源）
//   液晶 ILI9342: SPI3 MOSI=37 SCLK=36 CS=3 DC=35、40 MHz / サーボ: UART1 TX=6 RX=7、1 Mbps
//   スピーカー: アンプ AW88298 0x36（I2C）、I2S BCK=34 WS=33 DOUT=13（レジスターの値は M5Unified の CoreS3 と同じ）
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "devices/devices.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_enc.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "linux/videodev2.h"
#include "nvs.h"

static const char *TAG = "dev";
static constexpr int kW = 320, kH = 240;

// ---------- I2C ----------
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_axp, s_aw, s_touch, s_py32, s_amp;

static i2c_master_dev_handle_t add(uint8_t addr, uint32_t hz) {
    i2c_device_config_t c = {};
    c.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    c.device_address = addr;
    c.scl_speed_hz = hz;
    i2c_master_dev_handle_t h = nullptr;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_bus, &c, &h));
    return h;
}
static void wr(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v) {
    uint8_t b[2] = {reg, v};
    i2c_master_transmit(d, b, 2, 100);
}
static uint8_t rd(i2c_master_dev_handle_t d, uint8_t reg) {
    uint8_t v = 0;
    i2c_master_transmit_receive(d, &reg, 1, &v, 1, 100);
    return v;
}
static void wait(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

// 電源（AXP2101）。元のファームの Pmic のコンストラクターと同じ順番で書く
static void power_init() {
    wr(s_axp, 0x90, rd(s_axp, 0x90) | 0b10110100);
    wr(s_axp, 0x97, 0b11110 - 2);
    wr(s_axp, 0x69, 0b00110101);
    wr(s_axp, 0x30, 0b111111);
    wr(s_axp, 0x90, 0xBF);
    wr(s_axp, 0x94, 28);
    wr(s_axp, 0x95, 28);
    wr(s_axp, 0x27, 0x00);
    wr(s_axp, 0x62, (rd(s_axp, 0x62) & 0xE0) | 13);   // 充電 700 mA
    // IO エキスパンダー（AW9523）: 出力と向き、アンプと液晶のリセット
    wr(s_aw, 0x02, 0b00000111);
    wr(s_aw, 0x03, 0b10001111);
    wr(s_aw, 0x04, 0b00011000);
    wr(s_aw, 0x05, 0b00001100);
    wr(s_aw, 0x11, 0b00010000);
    wr(s_aw, 0x12, 0xFF);
    wr(s_aw, 0x13, 0xFF);
    wr(s_aw, 0x02, 0b00000011); wait(10); wr(s_aw, 0x02, 0b00000111); wait(50);
}

// バックライト: 0 で消す。1〜100 は DLDO1 の電圧（0x99 = 20〜28）
static void backlight(int percent) {
    uint8_t v = rd(s_axp, 0x90);
    if (percent <= 0) { wr(s_axp, 0x90, v & ~0x80); return; }
    wr(s_axp, 0x99, (uint8_t)(20 + percent * 8 / 100));
    wr(s_axp, 0x90, v | 0x80);
}

// 胴体の PY32: ピン 0 が「VM EN」（サーボの電源）
static void body_init() {
    for (int i = 0; i < 6; i++) {
        uint8_t ver = rd(s_py32, 0x02);
        if (ver != 0x00 && ver != 0xFF) break;
        wait(200);
    }
    wr(s_py32, 0x03, rd(s_py32, 0x03) | 0x01);   // 出力
    wr(s_py32, 0x09, rd(s_py32, 0x09) | 0x01);   // プルアップ
    wr(s_py32, 0x05, rd(s_py32, 0x05) | 0x01);   // 1 = 電源を入れる
    wait(200);
}

// ---------- 液晶（帯は 2 枚で、交互に使う。送っている間に、もう 1 枚を描く） ----------
static constexpr size_t kBandBytes = kW * kBandRows * 2;
static esp_lcd_panel_io_handle_t s_lcd;
static SemaphoreHandle_t s_free;   // 空いている帯の数（送り終わると増える）
static uint16_t *s_band[2];

static bool on_band_sent(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_free, &woken);
    if (woken) portYIELD_FROM_ISR();   // SPI 版の esp_lcd は戻り値を捨てるので、ここで切り替える
    return false;
}
uint16_t *devices_band() {
    static int next;
    xSemaphoreTake(s_free, portMAX_DELAY);   // 帯は送った順に空くので、交互に使えばいつも空いている方になる
    return s_band[next ^= 1];
}
void devices_send_band(int y, uint16_t *px) {
    if (y == 0) {   // 範囲の指定は 1 画面に 1 回。tx_param は、前の画面を送り終わるまで待つ
        const uint8_t cols[4] = {0, 0, (kW - 1) >> 8, (kW - 1) & 0xFF}, rows[4] = {0, 0, 0, kH - 1};
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(s_lcd, 0x2A, cols, sizeof cols));
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(s_lcd, 0x2B, rows, sizeof rows));
    }
    // 2 本目からは命令なし（-1）で、続きの画素だけを送る
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_color(s_lcd, y == 0 ? 0x2C : -1, px, kBandBytes));
}

static void lcd_init() {
    s_free = xSemaphoreCreateCounting(2, 2);
    for (uint16_t *&b : s_band) b = (uint16_t *)heap_caps_malloc(kBandBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(s_band[0] && s_band[1]);
    spi_bus_config_t bus = {};
    bus.mosi_io_num = 37;
    bus.miso_io_num = -1;
    bus.sclk_io_num = 36;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = kBandBytes;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_spi_config_t io = {};
    io.cs_gpio_num = GPIO_NUM_3;
    io.dc_gpio_num = GPIO_NUM_35;
    io.spi_mode = 2;
    io.pclk_hz = 40 * 1000 * 1000;
    io.trans_queue_depth = 10;
    io.lcd_cmd_bits = 8;
    io.lcd_param_bits = 8;
    io.on_color_trans_done = on_band_sent;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io, &s_lcd));
    esp_lcd_panel_handle_t panel = nullptr;
    esp_lcd_panel_dev_config_t pc = {};
    pc.reset_gpio_num = GPIO_NUM_NC;
    pc.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
    pc.bits_per_pixel = 16;
    ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(s_lcd, &pc, &panel));
    esp_lcd_panel_reset(panel);
    wr(s_aw, 0x03, 0b10000001); wait(20); wr(s_aw, 0x03, 0b10000011); wait(10);   // 液晶のリセットは AW9523 で
    esp_lcd_panel_init(panel);
    esp_lcd_panel_invert_color(panel, true);
    esp_lcd_panel_disp_on_off(panel, true);

}

// ---------- タッチ（FT6336。割り込みはないので、10 ms ごとに読む） ----------
// 画面を描いている間に触れてすぐ離しても見落とさないように、読むのは esp_timer、使うのは主のループ
static QueueHandle_t s_touches;

static void touch_poll(void *) {
    static TouchSample last;   // 最後にキューに入れたもの。いっぱいで入らなければ、次に入れ直す
    uint8_t reg = 0x02, d[5];
    if (i2c_master_transmit_receive(s_touch, &reg, 1, d, sizeof d, 20) != ESP_OK) return;
    TouchSample now = {(d[0] & 0x0F) > 0, (int16_t)((d[1] & 0x0F) << 8 | d[2]), (int16_t)((d[3] & 0x0F) << 8 | d[4]), esp_timer_get_time()};
    if (now.down == last.down && (!now.down || (now.x == last.x && now.y == last.y))) return;
    if (xQueueSend(s_touches, &now, 0) == pdTRUE) last = now;
}

static void touch_init() {
    s_touches = xQueueCreate(16, sizeof(TouchSample));
    esp_timer_create_args_t args = {};
    args.callback = touch_poll;
    args.name = "touch";
    args.skip_unhandled_events = true;
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 10 * 1000));
}

bool devices_touch(TouchSample *out) { return xQueueReceive(s_touches, out, 0) == pdTRUE; }

// ---------- サーボ（Feetech SCS: FF FF id len inst addr data… ~sum。16 ビットは上位から） ----------
static constexpr uart_port_t kServoUart = UART_NUM_1;

static void servo_write(int id, uint8_t addr, const uint8_t *d, int n) {
    uint8_t p[16];
    int len = n + 3;
    p[0] = 0xFF; p[1] = 0xFF; p[2] = (uint8_t)id; p[3] = (uint8_t)len; p[4] = 0x03; p[5] = addr;
    uint8_t sum = (uint8_t)(id + len + 0x03 + addr);
    for (int i = 0; i < n; i++) { p[6 + i] = d[i]; sum += d[i]; }
    p[6 + n] = (uint8_t)~sum;
    uart_write_bytes(kServoUart, p, 7 + n);
}
void devices_servo(int id, int raw, int ms) {
    if (raw < 0) raw = 0;
    if (raw > 1000) raw = 1000;
    uint8_t d[6] = {(uint8_t)(raw >> 8), (uint8_t)raw, (uint8_t)(ms >> 8), (uint8_t)ms, 0, 0};   // 位置・かける時間・速さは任せる
    servo_write(id, 42, d, 6);
}
int devices_servo_zero(int id) {
    int32_t v = id == 1 ? 460 : 620;
    nvs_handle_t h;
    if (nvs_open("servo", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, id == 1 ? "zero_pos_1" : "zero_pos_2", &v);
        nvs_close(h);
    }
    return (int)v;
}
static void servo_init() {
    uart_config_t c = {};
    c.baud_rate = 1000000;
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    uart_driver_install(kServoUart, 256, 256, 0, nullptr, 0);
    uart_param_config(kServoUart, &c);
    uart_set_pin(kServoUart, 6, 7, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    for (int id = 1; id <= 2; id++) {
        uint8_t on = 1;
        servo_write(id, 40, &on, 1);   // トルクを入れる。最初の向きは robot が決める（真ん中の raw は、上下の首では止まるところより下）
    }
}

// ---------- カメラ（GC0308、esp_video の DVP。中身は YUYV（Y Cb Y Cr）） ----------
static int s_cam = -1;
static uint8_t *s_cam_buf;
static size_t s_cam_len;
static bool s_cam_on;
static SemaphoreHandle_t s_cam_lock;
static jpeg_enc_handle_t s_enc;   // 内蔵 RAM を約 6.4 KB 使う。つけている間だけ作業領域から借りて開いておく（s_cam_lock の中で使う）
static int64_t s_cam_returned;   // 前にバッファを返した時刻（写真・配信・動き検知で共通）

static void camera_init() {
    static esp_cam_ctlr_dvp_pin_config_t pins = {};
    pins.data_width = CAM_CTLR_DATA_WIDTH_8;
    const int data[8] = {39, 40, 41, 42, 15, 16, 48, 47};
    for (int i = 0; i < 8; i++) pins.data_io[i] = (gpio_num_t)data[i];
    pins.vsync_io = GPIO_NUM_46;
    pins.de_io = GPIO_NUM_38;
    pins.pclk_io = GPIO_NUM_45;
    pins.xclk_io = GPIO_NUM_NC;   // 20 MHz の発振器が板についている
    static esp_video_init_dvp_config_t dvp = {};
    dvp.sccb_config.init_sccb = false;
    dvp.sccb_config.i2c_handle = s_bus;
    dvp.sccb_config.freq = 100000;
    dvp.reset_pin = GPIO_NUM_NC;
    dvp.pwdn_pin = GPIO_NUM_NC;
    dvp.dvp_pin = pins;
    dvp.xclk_freq = 20000000;
    esp_video_init_config_t vc = {};
    vc.dvp = &dvp;
    if (esp_video_init(&vc) != ESP_OK) { ESP_LOGE(TAG, "camera: esp_video_init failed"); return; }
    int fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (fd < 0) { ESP_LOGE(TAG, "camera: open failed"); return; }
    v4l2_requestbuffers req = {};
    req.count = 1;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    v4l2_buffer b = {};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = 0;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) || ioctl(fd, VIDIOC_QUERYBUF, &b)) { ESP_LOGE(TAG, "camera: buffers"); close(fd); return; }
    s_cam_buf = (uint8_t *)mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
    assert(((uintptr_t)s_cam_buf & 15) == 0);   // JPEG の符号器に直接渡すので、16 バイト境界が要る
    s_cam_len = b.length;
    s_cam = fd;
    s_cam_lock = xSemaphoreCreateMutex();
    ESP_LOGI(TAG, "camera: ready (%u bytes)", (unsigned)s_cam_len);
}

// 1 枚とって fn に渡す（YUYV、320×240）。バッファは 1 枚なので、返す（QBUF）まで次は撮られない。
// 返すまでが 50 ms（センサーの 1 枚分）を超えると、1 枚 100 ms が 150 ms になる。
// 取り出せるのは前に返した直後の 1 枚なので、0.5 秒以上たっていたら古い。捨てて撮り直す（50〜100 ms 待つ）
template <typename F> static bool capture(F fn) {
    if (s_cam < 0) return false;
    xSemaphoreTake(s_cam_lock, portMAX_DELAY);
    if (!s_cam_on) return xSemaphoreGive(s_cam_lock), false;
    v4l2_buffer b = {};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    bool ok = ioctl(s_cam, VIDIOC_DQBUF, &b) == 0;
    if (ok && esp_timer_get_time() - s_cam_returned > 500 * 1000)
        ok = ioctl(s_cam, VIDIOC_QBUF, &b) == 0 && ioctl(s_cam, VIDIOC_DQBUF, &b) == 0;
    if (ok) {
        ok = fn((const uint8_t *)s_cam_buf);
        ioctl(s_cam, VIDIOC_QBUF, &b);
        s_cam_returned = esp_timer_get_time();
    }
    xSemaphoreGive(s_cam_lock);
    return ok;
}

size_t devices_camera_jpeg(uint8_t *out) {
    int len = 0;
    bool ok = capture([&](const uint8_t *px) {
        return jpeg_enc_process(s_enc, px, kW * kH * 2, out, kJpegMax, &len) == JPEG_ERR_OK;
    });
    return ok ? (size_t)len : 0;
}

bool devices_camera_gray(uint8_t *out) {
    return capture([&](const uint8_t *px) {
        const int bw = kW / kGrayW, bh = kH / kGrayH;
        for (int gy = 0; gy < kGrayH; gy++)
            for (int gx = 0; gx < kGrayW; gx++) {
                int sum = 0;
                for (int y = 0; y < bh; y++)
                    for (int x = 0; x < bw; x++) {
                        int i = (gy * bh + y) * kW + gx * bw + x;
                        sum += px[2 * i];   // Y Cb Y Cr の Y
                    }
                out[gy * kGrayW + gx] = (uint8_t)(sum / (bw * bh));
            }
        return true;
    });
}

// ---------- 入口 ----------
const uint8_t *devices_dict(size_t *bytes) {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "skk_dict");
    const void *base;
    static esp_partition_mmap_handle_t handle;
    if (!p || esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &base, &handle) != ESP_OK) return nullptr;
    *bytes = p->size;
    return (const uint8_t *)base;
}

// ---------- スピーカー ----------
static i2s_chan_handle_t s_tx;

static void amp(uint8_t reg, uint16_t v) {   // AW88298 のレジスターは 16 bit（上位が先）
    uint8_t b[3] = {reg, (uint8_t)(v >> 8), (uint8_t)v};
    i2c_master_transmit(s_amp, b, sizeof b, 100);
}

static void speaker_init(int rate) {
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    cc.dma_desc_num = kSpeakerQueue / 512;
    cc.dma_frame_num = 512;
    cc.auto_clear = true;   // 送るものがないあいだは無音
    ESP_ERROR_CHECK(i2s_new_channel(&cc, &s_tx, nullptr));
    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG((uint32_t)rate);
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    sc.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;   // 左右に同じ音
    sc.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    sc.gpio_cfg.bclk = GPIO_NUM_34;
    sc.gpio_cfg.ws = GPIO_NUM_33;
    sc.gpio_cfg.dout = GPIO_NUM_13;
    sc.gpio_cfg.din = I2S_GPIO_UNUSED;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &sc));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    amp(0x61, 0x0673);       // ブーストを使わない
    amp(0x04, 0x4040);       // I2S を受ける、電源を入れる
    amp(0x05, 0x0008);       // ミュートしない
    amp(0x06, 0x14C5);       // BCK は 16 bit × 2、サンプリングレートは 24 kHz の設定（25 kHz で鳴らす）
    amp(0x0C, 0x0064);       // 音量
    ESP_LOGI(TAG, "speaker=%d Hz", rate);
}

// アンプ（AW88298）の PLL は I2S の BCK に合わせる。S3 には APLL がなく、160 MHz を端数で割るレート（22.05 kHz・44.1 kHz）では
// BCK が揺れて PLL がロックしたり外れたりし、音が出ない。160 MHz をちょうど割り切れる 25 kHz（MCLK 6.4 MHz = 160 MHz / 25）で鳴らし、
// ほかのレートの音は線形補間で 25 kHz に直して送る
static constexpr int kOutRate = 25000;

void devices_play(int rate, const int16_t *pcm, size_t n) {
    if (!s_tx) speaker_init(kOutRate);
    EXT_RAM_BSS_ATTR static int16_t buf[1024];   // I2S が DMA の領域に写すので PSRAM でよい
    static int16_t last;
    static uint32_t phase;   // 前のサンプル last から次のサンプルまでの位置（16 bit の小数）
    const uint32_t step = (uint32_t)((uint64_t)rate * 65536 / kOutRate);
    for (size_t i = 0; i < n;) {
        size_t m = 0;
        while (i < n && m < sizeof buf / sizeof *buf) {
            if (phase >= 65536) { phase -= 65536; last = pcm[i++]; continue; }
            buf[m++] = (int16_t)(last + ((int32_t)(pcm[i] - last) * (int32_t)phase >> 16));
            phase += step;
        }
        if (m == 0) break;
        size_t done = 0;
        i2s_channel_write(s_tx, buf, m * sizeof *buf, &done, portMAX_DELAY);
    }
}

void devices_init() {
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_1;
    bc.sda_io_num = GPIO_NUM_12;
    bc.scl_io_num = GPIO_NUM_11;
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;
    bc.flags.enable_internal_pullup = true;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &s_bus));
    s_axp = add(0x34, 400000);
    s_aw = add(0x58, 400000);
    s_touch = add(0x38, 400000);
    touch_init();
    s_py32 = add(0x6F, 100000);
    s_amp = add(0x36, 400000);
    power_init();
    lcd_init();
    camera_init();
    body_init();
    servo_init();
    charlcd_init();
    backlight(80);
}

void devices_display(bool on) {
    ESP_LOGI(TAG, "display=%d", on);
    backlight(on ? 80 : 0);
}

// 映像を流し始める（DVP の制御器・DMA・タスクができる）。流している間に要る内蔵 RAM は、作業領域から借りる
// 作り直しで割り込みが早く入る不具合は、ドライバーのパッチ（patches/esp_cam_sensor.patch）で直した
static bool camera_start() {
    v4l2_buffer b = {};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    jpeg_enc_config_t cfg = DEFAULT_JPEG_ENC_CONFIG();
    cfg.width = kW;
    cfg.height = kH;
    cfg.src_type = JPEG_PIXEL_FORMAT_YCbYCr;
    cfg.subsampling = JPEG_SUBSAMPLE_420;
    cfg.quality = 60;
    arena_lend(true);
    ioctl(s_cam, VIDIOC_QBUF, &b);   // 止めたときに戻ったバッファを入れ直す
    bool ok = ioctl(s_cam, VIDIOC_STREAMON, &type) == 0 && jpeg_enc_open(&cfg, &s_enc) == JPEG_ERR_OK;
    arena_lend(false);
    return ok;
}

// 止める。DVP の制御器とタスクは STREAMOFF で消える。消えたタスクの片付けを少し待ってから、作業領域を返す
static void camera_stop() {
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(s_cam, VIDIOC_STREAMOFF, &type);
    if (s_enc) jpeg_enc_close(s_enc), s_enc = nullptr;
    vTaskDelay(pdMS_TO_TICKS(20));
    arena_return();
}

void devices_camera(bool on) {
    ESP_LOGI(TAG, "camera=%d", on);
    if (s_cam < 0) return;
    xSemaphoreTake(s_cam_lock, portMAX_DELAY);   // 撮っている途中では止めない
    if (on && !s_cam_on) s_cam_on = camera_start();
    if (on && !s_cam_on) ESP_LOGE(TAG, "camera: 始められなかった");
    if (s_cam_on != on) camera_stop(), s_cam_on = false;   // 止めるときと、始められなかったとき
    xSemaphoreGive(s_cam_lock);
}
