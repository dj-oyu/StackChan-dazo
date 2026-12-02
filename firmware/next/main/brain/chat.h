// Claude との会話（Messages API）。送る JSON を作り、返ってきた JSON を仕様の LlmResp に分ける。
// 通信はしない。ESP-IDF に依存しない（PC のテスト test/host/chat_test.cpp）。
//   返事の content は、thinking なども含めてそのまま送り返す決まりなので、解いた JSON を丸ごと持つ。
//   消すときは、最後のターンを丸ごと（失敗したとき）か、全部（仕様の MAX_HISTORY）。途中だけは消さない
#pragma once
#include <stddef.h>
#include "sc_core.h"

struct cJSON;

enum ChatTool { CHAT_UNKNOWN, CHAT_MOTION, CHAT_OUTFIT };   // 知らない名前 / robot_motion / robot_outfit
struct ChatCall {
    char id[64];
    ChatTool tool;
    int value;     // 動きの番号か、服（sc_outfit_t）。引数がおかしければ -1
};
struct Chat {
    const char *(*motion_name)(int);       // 動きの名前を 0 から順に返し、なくなったら nullptr（始める前に入れる）
    cJSON *messages = nullptr;
    int turn_start = 0;                        // 今のターンが始まるところ
    ChatCall call[SC_MAX_TOOLS_PER_RESP] = {};
    int calls = 0;
    char *text = nullptr;                    // 最後の返事の文
    bool refused = false;                  // 安全上の理由で断られた
};

// ターンを始める。fresh なら、前の会話を全部忘れる
void chat_begin(Chat &c, const char *user, bool fresh);
// 送る JSON（cJSON_free で消す）
char *chat_request(const Chat &c, const char *model);
// 返ってきたものを分ける（status は HTTP の番号。返事がなければ負）。RText と RTools のときだけ会話に足す
sc_llm_kind_t chat_accept(Chat &c, int status, const char *body);
// i 番目のツールの結果を足す（順番に呼ぶ）
void chat_result(Chat &c, int i, sc_tool_outcome_t outcome, const char *text);
// 今のターンを丸ごと消す
void chat_rollback(Chat &c);
// max バイトまでで、字の途中にならない長さ
size_t chat_chunk(const char *text, size_t max);
