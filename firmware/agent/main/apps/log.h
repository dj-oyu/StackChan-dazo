// ログ画面に出す行をためる（PC のテスト: test/host/log_test.cpp）。メモリは最初に 1 回もらうだけ。
// 鍵の形をした長い英数字は、ためる前に伏せる。「要点」と「全部」は別にためるので、細かい行が増えても要点は流れない
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

static constexpr int kLogLine = 200, kLogBrief = 100, kLogAll = 200;   // 1 行のバイト数（最後の 0 も入れて）、ためる行数
static constexpr size_t kLogMem = (size_t)kLogLine * (kLogBrief + kLogAll);
#define LOG_NOTE "sc"   // ESP_LOGI のタグにこれを使うと、要点に入る（警告・エラーは、どのタグでも入る）

void log_init(char *mem);   // mem は kLogMem バイト
void log_vprintf(const char *fmt, va_list ap);   // ESP_LOG の 1 行。どのタスクから呼んでもよい
uint32_t log_count(bool all);   // これまでにためた行の数
// i 番目（0 から）の行。先頭の 1 字は段階（E・W・I）。まだないか、古くて消えていれば false
bool log_get(bool all, uint32_t i, char out[kLogLine]);
