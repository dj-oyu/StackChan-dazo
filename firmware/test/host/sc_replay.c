// replay.py から使う PC 用の実行ファイル。
// 標準入力から 1 行ずつ読み（sc_console の形式）、sc_core で遷移させ、そのたびに状態を JSON 1 行で出す。
// 引数 device をつけると、実機と同じく、設定を打っている間のことは出さない。
// QEMU・実機のファームも、同じ形式の行を UART で受ける（agent/main/main.cpp）。
#include <stdio.h>
#include "sc_console.h"

int main(int argc, char **argv) {
    (void)argv;
    bool device = argc > 1;
    static sc_world_t w;
    char line[512];
    while (fgets(line, sizeof line, stdin)) {
        sc_event_t e;
        bool configured = false, ok = true;
        sc_outfit_t outfit = SC_BARE;
        sc_provider_t provider = SC_PTEXT;
        sc_kbd_t was = w.kbd;
        switch (sc_console_parse(line, &e, &configured, &outfit, &provider)) {
        case SC_LINE_EMPTY: continue;
        case SC_LINE_BAD: fprintf(stderr, "bad line\n"); return 2;
        case SC_LINE_INIT: sc_init(&w, configured, outfit, provider); break;
        case SC_LINE_EVENT: ok = sc_can(&w, &e) && sc_apply(&w, &e) == SC_OK; sc_console_dict(&w.kb); break;
        }
        sc_console_report(&w, was, ok, device);
    }
    return 0;
}
