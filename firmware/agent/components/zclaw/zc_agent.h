// zclaw の agent.c（patches/zclaw.patch で直したループ）と、包み（zclaw.c）の間の口。component の外には見せない
#pragma once
#include "zc_json.h"
#include "zclaw.h"

typedef struct {
    zc_hooks_t hooks;
    Chat *chat[2];      // [0] は本体の会話（声・キーボード・定期実行）、[1] は Telegram の会話（docs/zclaw-boundary.md の 2.5）
    char *reply;        // Claude の返事（生の JSON）。16 バイト揃え（jscan の 4.7）。ターンは同時に 1 つなので、2 つの会話で共用する
    size_t reply_cap;
} zc_agent_t;
extern zc_agent_t zc_agent;         // zclaw.c が持ち、zclaw_start が埋める

void agent_cancel(uint32_t turn);   // agent.c
