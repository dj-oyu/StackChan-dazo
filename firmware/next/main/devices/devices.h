// 板の初期化とドライバー（§15.1 devices/）。ハードへの入口はここだけ。
// 実機（M5Stack CoreS3 + StackChan の胴体）は cores3.cpp、QEMU のテスト用は qemu.cpp（CONFIG_SC_BOARD_QEMU）。
// devices_init() は液晶も用意する。切り替えたことは "dev: <名前>=<値>" のログで知らせる（QEMU のテストが読む）。
#pragma once
#include <stddef.h>
#include <stdint.h>

void devices_init();
void devices_display(bool on);
// 液晶（320×240）に 1 画面を送る。上から kBandRows 行ずつ、次に送る帯を受け取り、全部の画素（RGB565。上位バイトが先）を描いてから送る:
//   for (int y = 0; y < 240; y += kBandRows) { uint16_t *px = devices_band(); …描く…; devices_send_band(y, px); }
// 実機の帯は 2 枚。1 枚を送る間に、もう 1 枚を描ける。devices_band は、どちらかが空くまで待つ
static constexpr int kBandRows = 10;
uint16_t *devices_band();
void devices_send_band(int y, uint16_t *px);
// セントリーモードのカメラ（ブラウザへの配信と、止まったかを見る映像の比べ）。追跡（robot_tracker）とは同時に使わない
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
// タッチ（1 本目の指だけ）。触れた・動いた・離したときの記録を古い順に 1 つ返す。なければ false。t は esp_timer の時刻
struct TouchSample { bool down; int16_t x, y; int64_t t; };
bool devices_touch(TouchSample *out);
