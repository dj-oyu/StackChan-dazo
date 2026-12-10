// 板の初期化とドライバー（§15.1 devices/）。ハードへの入口はここだけ。
// 実機（M5Stack CoreS3 + StackChan の胴体）は cores3.cpp、QEMU のテスト用は qemu.cpp（CONFIG_SC_BOARD_QEMU）、
// ESP-Mosaico（ESP32-S31、480×480 の AMOLED）は mosaico.cpp（CONFIG_SC_BOARD_MOSAICO）。
// devices_init() は液晶も用意する。切り替えたことは "dev: <名前>=<値>" のログで知らせる（QEMU のテストが読む）。
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "sdkconfig.h"

void devices_init();
void devices_display(bool on);
// 液晶（kPanelW × kPanelH。apps/text.h）に 1 画面を送る。上から kBandRows 行ずつ、次に送る帯を受け取り、全部の画素（RGB565。上位バイトが先）を描いてから送る:
//   for (int y = 0; y < kPanelH; y += kBandRows) { uint16_t *px = devices_band(); …描く…; devices_send_band(y, px); }
// 実機の帯は 2 枚。1 枚を送る間に、もう 1 枚を描ける。devices_band は、どちらかが空くまで待つ
#if CONFIG_SC_BOARD_MOSAICO
static constexpr int kBandRows = 8;   // BSP が QSPI の 1 回の転送を 8 行（480 × 8 × 2 B）までにしている
int devices_console_read(uint8_t *c);   // USB の CDC のコンソールから 1 字読む（最大 20 ms 待つ）。読めたら 1
extern "C" {   // USB から中身をそのまま受け取る（devices/mosaico_usb.c。PC は next/mosaico_usb_send.py）
size_t mosaico_usb_recv(uint8_t *buf, size_t n, int idle_ms);
bool mosaico_usb_command(const char *line);   // flash <番地> <バイト数> <CRC32>・crc <番地> <バイト数>。自分のコマンドなら true
}
#else
static constexpr int kBandRows = 10;
#endif
uint16_t *devices_band();
void devices_send_band(int y, uint16_t *px);
// 内蔵 RAM の作業領域（devices/arena.cpp。実機だけ）。起動の最初に n バイトを連続で取って返す（読み上げが丸ごと使う）。
// arena_lend(true) から false までの間、呼んだタスクが内蔵に取る 1 KB 以上の塊を作業領域から貸す。
// 借りたものを止めたら arena_return で返す（全部返っていなければ false）。arena_free は、だれにも貸していないか
uint8_t *arena_init(size_t n);
void arena_lend(bool on);
bool arena_return();
bool arena_free();
// セントリーモードのカメラ（ブラウザへの配信と、止まったかを見る映像の比べ）。追跡（robot_tracker）とは同時に使わない。
// 実機では、つけている間だけ DMA・タスク・JPEG の符号器を作業領域から借りる（読み上げとは同時に動かない）
void devices_camera(bool on);
// カメラがついているときだけ撮れる
static constexpr size_t kJpegMax = 64 * 1024;
size_t devices_camera_jpeg(uint8_t *out);   // out（kJpegMax バイト）に 1 枚入れて、長さを返す。撮れなければ 0
// 映像の比べ用に、輝度を 40×30 に縮めて out（1200 バイト）に入れる
static constexpr int kGrayW = 40, kGrayH = 30;
bool devices_camera_gray(uint8_t *out);
// 首のサーボ（Feetech SCS、id 1 = 左右、2 = 上下）を、ms かけて raw（0〜1000）まで動かす
void devices_servo(int id, int raw, int ms);
int devices_servo_zero(int id);   // 真ん中の raw（元のファームが NVS "servo" に残した値。なければ既定値）
// Flash の skk_dict 領域（かな漢字変換の辞書）を、読める場所に割り当てて返す。領域がなければ nullptr
const uint8_t *devices_dict(size_t *bytes);
// スピーカー（AW88298。I2S、16 bit モノラル）。rate（Hz）の pcm を n サンプル送る（25 kHz に直して鳴らす）。
// DMA に空きができるまで待つ。DMA には kSpeakerQueue サンプルまでたまる（送ったものが鳴るまでの遅れ）
static constexpr int kSpeakerQueue = 4 * 250;
void devices_play(int rate, const int16_t *pcm, size_t n);
// マイク（ES7210。2 つのマイクの平均、16 kHz・16 bit モノラル。devices/mic.cpp。実機だけ）。スピーカーと I2S0 を全二重で共有し、
// スピーカーの音は AEC で消すので、鳴らしながらでも聞ける。止めたときは true（前は作業領域が返ったかを返した。今は借りない）
bool devices_mic(bool on);
void devices_aec(bool on);   // 鳴らしながら聞くとき（Realtime）のエコーキャンセル。作業領域が空いていれば借りる（devices/mic.cpp）
void devices_echo_probe(int mode);   // エコーの試し（シリアルの echo / echo talk / echo rec。devices/mic.cpp）
int devices_mic_read(int16_t *pcm, int n);   // 最大 n サンプルを読み、読めた数を返す（そろうまで最大 100 ms 待つ）
// 外につなぐ文字の液晶（LCD1602。devices/charlcd.cpp。実機だけ）。utf8 を液晶で出せる字（半角カナと英数字）にして、下の段に流す。
// つないでいなければ何もしない。charlcd_init は devices_init が呼ぶ。devices_marquee_on は、起動時に見つかって流せるか
void charlcd_init();
bool devices_marquee_on();
void devices_marquee(const char *utf8);
// タッチ（1 本目の指だけ）。触れた・動いた・離したときの記録を古い順に 1 つ返す。なければ false。t は esp_timer の時刻
struct TouchSample { bool down; int16_t x, y; int64_t t; };
bool devices_touch(TouchSample *out);
