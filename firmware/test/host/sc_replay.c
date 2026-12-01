// replay.py から使う PC 用の実行ファイル。
// 標準入力から 1 行ずつ読み（sc_console の形式）、sc_core で遷移させ、そのたびに状態を JSON 1 行で出す。
// QEMU・実機のファームも、同じ形式の行を UART で受ける（next/main/main.cpp）。
#include <stdio.h>
#include "sc_console.h"

int main(void) {
    static sc_world_t w;
    char line[512];
    while (fgets(line, sizeof line, stdin)) {
        sc_event_t e;
        bool configured = false;
        switch (sc_console_parse(line, &e, &configured)) {
        case SC_LINE_EMPTY: continue;
        case SC_LINE_BAD: fprintf(stderr, "bad line\n"); return 2;
        case SC_LINE_INIT: sc_init(&w, configured); break;
        case SC_LINE_EVENT:
            if (!sc_can(&w, &e)) { printf("{\"error\":\"not_enabled\"}\n"); continue; }
            if (sc_apply(&w, &e) == SC_ERR_CAPACITY) { printf("{\"error\":\"capacity\"}\n"); continue; }
            break;
        }
        sc_console_dump(&w);
    }
    return 0;
}
