// Claude との会話（next/main/brain/chat.cpp）のテスト。通信はせず、送る JSON と、返ってきた JSON の扱いを確かめる
#include "chat.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include "cJSON.h"

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("chat_test.cpp:%d: %s\n", __LINE__, #c); s_bad++; } } while (0)

static const char *motion_name(int i) {
    static const char *NAMES[] = {"nod", "shake"};
    return i < 2 ? NAMES[i] : nullptr;
}
static std::string request(const Chat &c) {
    char *s = chat_request(c, "test-model");
    std::string r = s;
    cJSON_free(s);
    return r;
}
static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }
static int count(const std::string &s, const char *part) {
    int n = 0;
    for (size_t at = 0; (at = s.find(part, at)) != std::string::npos; at += strlen(part)) n++;
    return n;
}

static const char *TOOL = R"({"stop_reason":"tool_use","content":[
  {"type":"thinking","thinking":"","signature":"c2ln+/="},
  {"type":"fallback","from":{"model":"a"},"to":{"model":"b"}},
  {"type":"tool_use","id":"toolu_1","name":"robot_motion","input":{"motion":"shake"}}]})";
static const char *TEXT = R"({"stop_reason":"end_turn","content":[
  {"type":"thinking","thinking":"","signature":"abc"},{"type":"text","text":"こん"},{"type":"text","text":"にちは"}]})";

static std::string tool(const char *name, const char *input) {
    return std::string(R"({"stop_reason":"tool_use","content":[{"type":"tool_use","id":"t","name":")") + name +
           R"(","input":)" + input + "}]}";
}

int main() {
    // 送るもの: モデル・ツールと動きの名前・フォールバック。受け付けない引数は送らない
    {
        Chat c = {motion_name};
        chat_begin(c, "首を振って \"ね\"", true);
        std::string r = request(c);
        cJSON *j = cJSON_Parse(r.c_str());
        CHECK(j && strcmp(cJSON_GetObjectItem(j, "model")->valuestring, "test-model") == 0);
        cJSON *msgs = cJSON_GetObjectItem(j, "messages");
        CHECK(cJSON_GetArraySize(msgs) == 1);
        CHECK(strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(msgs, 0), "content")->valuestring, "首を振って \"ね\"") == 0);
        CHECK(has(r, "\"name\":\"robot_outfit\"") && has(r, "\"enum\":[\"normal\",\"hacker\"]") && has(r, "\"required\":[\"outfit\"]"));
        CHECK(has(r, "\"enum\":[\"nod\",\"shake\"]") && has(r, "\"disable_parallel_tool_use\":true"));
        CHECK(has(r, "\"fallbacks\":\"default\"") && has(r, "\"effort\":\"low\"") && has(r, "\"type\":\"auto\""));
        CHECK(!has(r, "temperature") && !has(r, "top_p") && !has(r, "budget_tokens"));
        cJSON_Delete(j);

        // ツール: content は、thinking も fallback も含めて、そのまま送り返す。前に送った部分は変わらない
        std::string prefix = r.substr(0, r.rfind(']'));
        CHECK(chat_accept(c, 200, TOOL) == SC_R_TOOLS);
        CHECK(c.calls == 1 && c.call[0].tool == CHAT_MOTION && c.call[0].value == 1);
        chat_result(c, 0, SC_TOK, "動いた");
        r = request(c);
        CHECK(r.compare(0, prefix.size(), prefix) == 0);
        CHECK(has(r, R"({"type":"thinking","thinking":"","signature":"c2ln+/="},{"type":"fallback","from":{"model":"a"},"to":{"model":"b"}})"));
        CHECK(has(r, R"({"role":"user","content":[{"type":"tool_result","tool_use_id":"toolu_1","content":"動いた"}]})"));
        CHECK(chat_accept(c, 200, TEXT) == SC_R_TEXT);
        CHECK(c.text && strcmp(c.text, "こんにちは") == 0);

        // 次のターンは前の続き。失敗したターンは丸ごと消え、前の会話はそのまま残る
        std::string before = request(c);
        chat_begin(c, "もう一度", false);
        CHECK(chat_accept(c, 200, TOOL) == SC_R_TOOLS);
        chat_result(c, 0, SC_TBUSY, "今はできない");
        CHECK(has(request(c), "\"content\":\"今はできない\",\"is_error\":true"));
        chat_rollback(c);
        CHECK(request(c) == before);
        // 忘れるときは、途中を残さず全部忘れる
        chat_begin(c, "はじめまして", true);
        r = request(c);
        CHECK(!has(r, "首を振って") && !has(r, "thinking") && count(r, "\"role\"") == 1);
    }
    // 2 つ頼まれたら、結果は 1 つの user メッセージにまとめる。3 つ以上・なし・id なしは受け取らない
    {
        Chat c = {motion_name};
        chat_begin(c, "x", true);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"tool_use","content":[
            {"type":"tool_use","id":"a","name":"robot_motion","input":{"motion":"nod"}},
            {"type":"tool_use","id":"b","name":"robot_motion","input":{"motion":"shake"}}]})") == SC_R_TOOLS);
        CHECK(c.calls == 2);
        chat_result(c, 0, SC_TOK, "1");
        chat_result(c, 1, SC_TOK, "2");
        std::string r = request(c);
        CHECK(count(r, "\"role\":\"user\"") == 2 && has(r, "\"tool_use_id\":\"a\"") && has(r, "\"tool_use_id\":\"b\""));
        std::string before = request(c);
        std::string call = R"({"type":"tool_use","id":"a","name":"robot_motion","input":{}})";
        CHECK(chat_accept(c, 200, (R"({"stop_reason":"tool_use","content":[)" + call + "," + call + "," + call + "]}").c_str()) == SC_R_ERR_PARSE);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"tool_use","content":[]})") == SC_R_ERR_PARSE);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"tool_use","content":[{"type":"tool_use","name":"robot_motion","input":{}}]})") == SC_R_ERR_PARSE);
        CHECK(request(c) == before);   // 受け取らなかった返事は、会話に残さない
    }
    // ツールの名前と引数の確かめ
    {
        Chat c = {motion_name};
        chat_begin(c, "x", true);
        CHECK(chat_accept(c, 200, tool("self_destruct", "{}").c_str()) == SC_R_TOOLS && c.call[0].tool == CHAT_UNKNOWN);
        const char *BAD[] = {"{}", R"({"motion":"backflip"})", R"({"motion":3})", "[]"};
        for (const char *in : BAD) {
            chat_begin(c, "x", true);
            CHECK(chat_accept(c, 200, tool("robot_motion", in).c_str()) == SC_R_TOOLS && c.call[0].tool == CHAT_MOTION && c.call[0].value < 0);
        }
        // 着替え。番号は仕様の Outfit の順。動きの名前や、ほかの引数では着替えない
        chat_begin(c, "x", true);
        CHECK(chat_accept(c, 200, tool("robot_outfit", R"({"outfit":"hacker"})").c_str()) == SC_R_TOOLS);
        CHECK(c.call[0].tool == CHAT_OUTFIT && c.call[0].value == SC_HACKER);
        chat_begin(c, "x", true);
        CHECK(chat_accept(c, 200, tool("robot_outfit", R"({"outfit":"normal"})").c_str()) == SC_R_TOOLS && c.call[0].value == SC_BARE);
        for (const char *in : {"{}", R"({"outfit":"nod"})", R"({"motion":"hacker"})", R"({"outfit":1})"}) {
            chat_begin(c, "x", true);
            CHECK(chat_accept(c, 200, tool("robot_outfit", in).c_str()) == SC_R_TOOLS && c.call[0].tool == CHAT_OUTFIT && c.call[0].value < 0);
        }
        // 返事は読み上げるので、喋るツールは渡さない
        chat_begin(c, "x", true);
        CHECK(!has(request(c), "robot_speak") && has(request(c), "読み上げ"));
    }
    // stop_reason を見てから中身を使う。断り・打ち切り・空・壊れた JSON では、ツールを動かさず、会話にも残さない
    {
        Chat c = {motion_name};
        chat_begin(c, "x", true);
        std::string before = request(c);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"refusal","content":[]})") == SC_R_ERR_FATAL && c.refused);
        std::string cut = TOOL;
        cut.replace(cut.find("\"tool_use\""), 10, "\"max_tokens\"");
        CHECK(chat_accept(c, 200, cut.c_str()) == SC_R_TRUNCATED && !c.refused);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"model_context_window_exceeded","content":[]})") == SC_R_TRUNCATED);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"end_turn","content":[]})") == SC_R_ERR_PARSE);
        CHECK(chat_accept(c, 200, R"({"stop_reason":"pause_turn","content":[{"type":"text","text":"a"}]})") == SC_R_ERR_PARSE);
        CHECK(chat_accept(c, 200, R"({"content":[{"type":"text","text":"a"}]})") == SC_R_ERR_PARSE);
        CHECK(chat_accept(c, 200, "{\"stop_reason\":") == SC_R_ERR_PARSE);
        CHECK(chat_accept(c, 200, "") == SC_R_ERR_PARSE);
        CHECK(request(c) == before);
    }
    // HTTP の番号: 送り直せるものと、送り直しても直らないもの（利用上限の 429 も）
    {
        Chat c = {motion_name};
        chat_begin(c, "x", true);
        for (int s : {-1, 408, 429, 500, 503, 529}) CHECK(chat_accept(c, s, "") == SC_R_ERR_RETRYABLE);
        for (int s : {400, 401, 402, 403, 404, 413}) CHECK(chat_accept(c, s, "") == SC_R_ERR_FATAL);
        CHECK(chat_accept(c, 429, R"({"error":{"details":{"error_code":"enforced_spend_limit_reached"}}})") == SC_R_ERR_FATAL);
    }
    // 長い返事は、字の途中で切らずに分ける
    {
        const char *s = "あいう";   // 1 字 3 バイト
        CHECK(chat_chunk(s, 100) == 9 && chat_chunk(s, 9) == 9 && chat_chunk(s, 8) == 6 && chat_chunk(s, 7) == 6 && chat_chunk(s, 6) == 6);
        CHECK(chat_chunk("abcdef", 4) == 4 && chat_chunk("", 4) == 0);
        CHECK(chat_chunk("a😀b", 4) == 1 && chat_chunk("a😀b", 5) == 5);
    }
    printf("chat: %s\n", s_bad ? "NG" : "ok");
    return s_bad != 0;
}
