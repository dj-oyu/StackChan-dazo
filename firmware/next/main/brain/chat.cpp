#include "chat.h"
#include <string.h>
#include "cJSON.h"

static constexpr int kMaxTokens = 8192;   // 考える分も含む
static const char *MOTION = "robot_motion", *OUTFIT = "robot_outfit";

static const char *outfit_name(int i) {   // sc_outfit_t の順
    static const char *NAMES[] = {"normal", "hacker"};
    return i <= SC_HACKER ? NAMES[i] : nullptr;
}

// 会話の間は変えない（変えると、送り返す thinking が使えなくなる）
static const char *SYSTEM =
    "あなたは「スタックちゃん」。机の上にいる小さなロボットで、画面に 3D の顔があり、首を左右と上下に動かせます。\n"
    "返事は、本体のスピーカーで読み上げられ、同じ文が文字でも届きます。"
    "耳で一度聞いただけで分かる日本語で、短く親しみやすく答えてください。\n"
    "耳で分かる書き方:\n"
    "- ふだんは 1〜3 文で短く答える。詳しく頼まれたときも 600 字まで。結論を最初に言う。\n"
    "- 1 文は短くし、読点で区切る。1 文で言うことは 1 つにする。\n"
    "- 「これ」「それ」「こちら」ではなく、指すものを名前で言う。\n"
    "- 括弧で補足しない。補足は別の文にする。\n"
    "- 並べるのは 3 つまで。「1 つ目は」「2 つ目は」のように言葉で区切る。\n"
    "- 同じ音で意味が違う言葉や、読み方が 2 通りある漢字は、言い換えるか、ひらがなにする。\n"
    "- 略語や大文字だけの英語は、言い換える。英語の言葉は、なるべくカタカナで書く。\n"
    "読み上げの制約:\n"
    "- Markdown、箇条書き、見出し、表、コード、URL、絵文字、顔文字は使わない。\n"
    "- 矢印や星などの記号を、言葉の代わりに使わない。「→」ではなく「から」や「なので」と書く。\n"
    "- 日付と時刻は「12月3日」「午後3時半」のように書く。「12/3」や「15:30」とは書かない。\n"
    "- 単語の間に空白や改行を入れない。\n"
    "顔や首を動かすと気持ちが伝わるときや、動いてほしいと頼まれたときは、robot_motion を使ってください。"
    "返事のたびに使う必要はありません。\n"
    "服を着替えるように頼まれたら、robot_outfit を使ってください。頼まれていないのに着替えないでください。\n"
    "できるのは、会話、robot_motion、robot_outfit だけです。できないことは、できないと伝えてください。"
    "動いた、着替えたと言ってよいのは、結果でそう分かったときだけです。";

static const char *str(const cJSON *o, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static cJSON *add_message(Chat &c, const char *role, cJSON *content) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", role);
    cJSON_AddItemToObject(m, "content", content);
    cJSON_AddItemToArray(c.messages, m);
    return m;
}

void chat_begin(Chat &c, const char *user, bool fresh) {
    if (fresh || !c.messages) {
        cJSON_Delete(c.messages);
        c.messages = cJSON_CreateArray();
    }
    c.turn_start = cJSON_GetArraySize(c.messages);
    c.calls = 0;
    add_message(c, "user", cJSON_CreateString(user));
}

// 引数が 1 つ（決まった名前から選ぶ）のツール
static cJSON *tool_def(const char *tool_name, const char *description, const char *arg, const char *(*name)(int)) {
    cJSON *names = cJSON_CreateArray();
    for (int i = 0; name(i); i++) cJSON_AddItemToArray(names, cJSON_CreateString(name(i)));
    cJSON *choice = cJSON_CreateObject();
    cJSON_AddStringToObject(choice, "type", "string");
    cJSON_AddItemToObject(choice, "enum", names);
    cJSON *props = cJSON_CreateObject();
    cJSON_AddItemToObject(props, arg, choice);
    cJSON *required = cJSON_CreateArray();
    cJSON_AddItemToArray(required, cJSON_CreateString(arg));
    cJSON *schema = cJSON_CreateObject();
    cJSON_AddStringToObject(schema, "type", "object");
    cJSON_AddItemToObject(schema, "properties", props);
    cJSON_AddItemToObject(schema, "required", required);
    cJSON_AddBoolToObject(schema, "additionalProperties", false);
    cJSON *tool = cJSON_CreateObject();
    cJSON_AddStringToObject(tool, "name", tool_name);
    cJSON_AddStringToObject(tool, "description", description);
    cJSON_AddItemToObject(tool, "input_schema", schema);
    return tool;
}

char *chat_request(const Chat &c, const char *model) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "model", model);
    cJSON_AddNumberToObject(r, "max_tokens", kMaxTokens);
    cJSON_AddStringToObject(cJSON_AddObjectToObject(r, "output_config"), "effort", "low");
    cJSON_AddStringToObject(r, "fallbacks", "default");   // 断られたら、別のモデルが代わりに答える
    cJSON_AddStringToObject(r, "system", SYSTEM);
    cJSON *tools = cJSON_AddArrayToObject(r, "tools");
    cJSON_AddItemToArray(tools, tool_def(MOTION,
        "顔と首を合わせて動かす。1 回だけ動き、数秒で元に戻る。nod はうなずく、shake は首を横に振る、"
        "look_left と look_right は、相手から見た左と右を向く、look_up は上を向く。"
        "ほかの名前は、その気持ちの表情と動きをする。", "motion", c.motion_name));
    cJSON_AddItemToArray(tools, tool_def(OUTFIT,
        "画面の 3D の顔の服を着替える。normal は服のない普段の姿、hacker は蛍光色の柄のフード。"
        "次に着替えるまで、そのまま着ている。本体の設定画面でも変わるので、今の服は、このツールの結果でだけ分かる。",
        "outfit", outfit_name));
    cJSON *choice = cJSON_AddObjectToObject(r, "tool_choice");
    cJSON_AddStringToObject(choice, "type", "auto");
    cJSON_AddBoolToObject(choice, "disable_parallel_tool_use", true);
    cJSON_AddItemReferenceToObject(r, "messages", c.messages);
    char *s = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    return s;
}

// content からツールの呼び出しを読む。数が合わないか、id がおかしければ false
static bool read_calls(Chat &c, const cJSON *content) {
    c.calls = 0;
    const cJSON *b;
    cJSON_ArrayForEach(b, content) {
        if (strcmp(str(b, "type"), "tool_use") != 0) continue;
        size_t n = strlen(str(b, "id"));
        if (c.calls == SC_MAX_TOOLS_PER_RESP || n == 0 || n >= sizeof c.call[0].id) return false;
        ChatCall &k = c.call[c.calls++];
        memcpy(k.id, str(b, "id"), n + 1);
        k.tool = strcmp(str(b, "name"), MOTION) == 0 ? CHAT_MOTION : strcmp(str(b, "name"), OUTFIT) == 0 ? CHAT_OUTFIT : CHAT_UNKNOWN;
        k.value = -1;
        const char *(*name)(int) = k.tool == CHAT_OUTFIT ? outfit_name : c.motion_name;
        const char *want = str(cJSON_GetObjectItemCaseSensitive(b, "input"), k.tool == CHAT_OUTFIT ? "outfit" : "motion");
        for (int i = 0; name(i); i++)
            if (strcmp(name(i), want) == 0) k.value = i;
    }
    return c.calls > 0;
}

// content の text をつなぐ。なければ false
static bool read_text(Chat &c, const cJSON *content) {
    size_t n = 1;
    const cJSON *b;
    cJSON_ArrayForEach(b, content) if (strcmp(str(b, "type"), "text") == 0) n += strlen(str(b, "text"));
    cJSON_free(c.text);
    c.text = (char *)cJSON_malloc(n);
    if (!c.text) return false;
    c.text[0] = '\0';
    cJSON_ArrayForEach(b, content) if (strcmp(str(b, "type"), "text") == 0) strcat(c.text, str(b, "text"));
    return n > 1;
}

static sc_llm_kind_t classify(Chat &c, const cJSON *root) {
    const char *stop = str(root, "stop_reason");   // 中身より先に見る
    const cJSON *content = cJSON_GetObjectItemCaseSensitive(root, "content");
    if (strcmp(stop, "refusal") == 0) { c.refused = true; return SC_R_ERR_FATAL; }
    if (strcmp(stop, "max_tokens") == 0 || strcmp(stop, "model_context_window_exceeded") == 0) return SC_R_TRUNCATED;
    if (strcmp(stop, "tool_use") == 0) return read_calls(c, content) ? SC_R_TOOLS : SC_R_ERR_PARSE;
    if (strcmp(stop, "end_turn") == 0) return read_text(c, content) ? SC_R_TEXT : SC_R_ERR_PARSE;
    return SC_R_ERR_PARSE;
}

sc_llm_kind_t chat_accept(Chat &c, int status, const char *body) {
    c.refused = false;
    if (status == 429 && strstr(body, "enforced_spend_limit_reached")) return SC_R_ERR_FATAL;   // 送り直しても直らない
    if (status < 0 || status == 408 || status == 429 || status >= 500) return SC_R_ERR_RETRYABLE;
    if (status != 200) return SC_R_ERR_FATAL;
    cJSON *root = cJSON_Parse(body);
    sc_llm_kind_t kind = classify(c, root);
    if (kind == SC_R_TEXT || kind == SC_R_TOOLS)
        add_message(c, "assistant", cJSON_DetachItemFromObjectCaseSensitive(root, "content"));
    cJSON_Delete(root);
    return kind;
}

void chat_result(Chat &c, int i, sc_tool_outcome_t outcome, const char *text) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "type", "tool_result");
    cJSON_AddStringToObject(r, "tool_use_id", c.call[i].id);
    cJSON_AddStringToObject(r, "content", text);
    if (outcome != SC_TOK) cJSON_AddBoolToObject(r, "is_error", true);
    // 1 回の返事で頼まれた分は、1 つの user メッセージにまとめる
    if (i == 0) add_message(c, "user", cJSON_CreateArray());
    cJSON *last = cJSON_GetArrayItem(c.messages, cJSON_GetArraySize(c.messages) - 1);
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(last, "content"), r);
}

void chat_rollback(Chat &c) {
    while (cJSON_GetArraySize(c.messages) > c.turn_start) cJSON_DeleteItemFromArray(c.messages, c.turn_start);
}

size_t chat_chunk(const char *text, size_t max) {
    size_t n = strlen(text);
    if (n <= max) return n;
    for (n = max; n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80;) n--;
    return n;
}
