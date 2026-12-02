// sc_core の状態とイベントを、1 行の文字列でやりとりする（PC の再生と、QEMU・実機の UART で共通）。
// 入力: "init <0|1> [服] [プロバイダー]" または "<event> <ok> <battery> <how> <msg> <kind> <ran> <llm> <ntools> [tool...]"
//       後ろの引数は省略できる（例: "wake"、"otaDone 1"、"tgArrive 0 BOk EndDone CmdStop"）
// 出力: 状態を JSON 1 行。キーと値の名前は Quint の仕様（stackchan.qnt）と同じ
#pragma once
#include <stdbool.h>
#include "sc_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { SC_LINE_EMPTY, SC_LINE_INIT, SC_LINE_EVENT, SC_LINE_BAD } sc_line_t;

// line は書き換える（区切りを入れる）。SC_LINE_INIT なら *configured・*outfit（省くと普段の姿）・*provider（省くとテキストだけ）、
// SC_LINE_EVENT なら *e を埋める
sc_line_t sc_console_parse(char *line, sc_event_t *e, bool *configured, sc_outfit_t *outfit, sc_provider_t *provider);
// {"w":{...},"obs":{...}} を標準出力に 1 行で出す
void sc_console_dump(const sc_world_t *w);
// 仕様（kbd.qnt の dict）と同じ代わりの辞書を引く。PC と QEMU のテストで、イベントのたびに呼ぶ
void sc_console_dict(sc_kb_t *kb);
// 1 つのイベントの結果（状態か、断ったこと）を出す。was は遷移の前の kbd。device は実機のとき true で、
// 設定を打っている間は何も出さない。状態を出したら true
bool sc_console_report(const sc_world_t *w, sc_kbd_t was, bool ok, bool device);

#ifdef __cplusplus
}
#endif
