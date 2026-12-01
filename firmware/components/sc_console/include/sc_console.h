// sc_core の状態とイベントを、1 行の文字列でやりとりする（PC の再生と、QEMU・実機の UART で共通）。
// 入力: "init <0|1>" または "<event> <ok> <battery> <how> <msg> <kind> <ran> <llm> <ntools> [tool...]"
//       後ろの引数は省略できる（例: "wake"、"otaDone 1"、"tgArrive 0 BOk EndDone CmdStop"）
// 出力: 状態を JSON 1 行。キーと値の名前は Quint の仕様（stackchan.qnt）と同じ
#pragma once
#include <stdbool.h>
#include "sc_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { SC_LINE_EMPTY, SC_LINE_INIT, SC_LINE_EVENT, SC_LINE_BAD } sc_line_t;

// line は書き換える（区切りを入れる）。SC_LINE_INIT なら *configured、SC_LINE_EVENT なら *e を埋める
sc_line_t sc_console_parse(char *line, sc_event_t *e, bool *configured);
// {"w":{...},"obs":{...}} を標準出力に 1 行で出す
void sc_console_dump(const sc_world_t *w);

#ifdef __cplusplus
}
#endif
