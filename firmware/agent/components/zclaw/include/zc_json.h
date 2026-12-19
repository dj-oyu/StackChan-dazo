// Claude との会話（Messages API）。zclaw の json_util.c の代わり（docs/zclaw-boundary.md の 4 章）。送る JSON を作り、返ってきた JSON を仕様の LlmResp に分ける。
// 通信はしない。ESP-IDF に依存しない C（PC のテスト test/host/chat_test.cpp）。
//   置き場は 1 つで、前から「頭（model・system・tools…"messages":[）・履歴・尻（]}）」を並べる（docs/jscan-spec.md の 10.1）。
//   頼むたびに組み立て直さず、置き場の先頭から尻までを、そのまま送る。
//   返事の content は、thinking なども含めてそのまま送り返す決まりなので、文字のまま履歴の末尾へ写す。
//   消すときは、最後のターンを丸ごと（失敗したとき）か、全部（仕様の MAX_HISTORY か、履歴が置き場の半分を超えたとき）。途中だけは消さない。
//   どちらも、書いた位置（jw）を戻すだけで、バイトは動かさない
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "jscan.h"
#include "sc_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { CHAT_UNKNOWN, CHAT_MOTION, CHAT_OUTFIT, CHAT_DRAW, CHAT_MUSIC, CHAT_PRODUCE } ChatTool;   // 知らない名前 / robot_motion / robot_outfit / robot_draw・robot_slides・robot_doc（引数で分かる） / robot_music
typedef struct {
    char id[64];
    ChatTool tool;
    int value;     // 動きの番号か、服（sc_outfit_t）。引数がおかしければ -1
} ChatCall;
typedef struct {   // chat_init が全部を埋める
    const char *(*motion_name)(int);   // 動きの名前を 0 から順に返し、なくなったら NULL
    const char *model;
    jw w;                 // 履歴の終わりまで書いた位置
    jw head;              // 頭の終わり（会話を忘れるとき戻る）
    jw turn;              // 今のターンの始まり（失敗したとき戻る）
    bool producer, producer_head;
    bool started;         // 頭を書いた
    int screen[3], next_screen[3];   // 絵を出す画面の横と縦（なければ 0）と、曲を鳴らせるか。頭に書いたものと、今のもの
    ChatCall call[SC_MAX_TOOLS_PER_RESP];
    int calls;
    char *text;           // 最後の返事の文。収まらなければ、字の境目で切る
    size_t text_cap;
    bool refused;         // 安全上の理由で断られた
    char container[64];   // 途中で止まった（RPaused）ターンの、サーバー側のコンテナの番号。続きを頼むときに返す
    // zclaw の agent.c が使うとき（段 3）だけ入れる。道具の表（名前・説明・スキーマの JSON）を 0 から順に返し、なくなったら false。
    // 入れると、頭には表の道具を書き、呼び出しは数だけ数えて（上限なし）、名前と引数は chat_call で返事の本文から引く
    bool (*tool_at)(int i, const char **name, const char **description, const char **schema);
    js_val content;       // 最後に会話へ足した返事の content。返事の本文の中を指す（次の返事を受けるまで読める）
} Chat;

// 置き場（buf, cap）と、返事の文の置き場（text, text_cap）は呼ぶ側が持つ。
// buf は 16 バイトに揃え、cap は 16 の倍数にする（jscan の 4.7）
void chat_init(Chat *c, const char *(*motion_name)(int), const char *model, char *buf, size_t cap, char *text, size_t text_cap);
// 絵を出す画面の大きさ（なければ 0）。chat_begin の前に呼ぶ。つながっている画面があるときだけ、頭に画面の話と、絵の道具を書く。music なら、曲の道具も
void chat_screen(Chat *c, int w, int h, bool music);
// ターンを始める。fresh か、履歴が（頭を除いた）置き場の半分を超えたか、頭に書いていない画面がつながっていたら、前の会話を全部忘れる
void chat_begin(Chat *c, const char *user, bool fresh);
// 送る JSON（NUL で終わる）。置き場の先頭を指す。次に書き足すまで使える。置き場が足りなければ nullptr
const char *chat_request(Chat *c);
const char *chat_photo_request(Chat *c, const char *user, const char *jpeg, char *buf, size_t cap);
// 返ってきたもの body[0..len) を分ける（status は HTTP の番号。返事がなければ負）。
// body も 4.7 の置き場の中に置く。RText・RTools・RPaused のときだけ会話に足す。足せなければ（置き場が足りない）RErrParse
sc_llm_kind_t chat_accept(Chat *c, int status, const char *body, size_t len);
// 読めなかった返事の形を out に書く: stop_reason と、content のブロックの種類。中身は書かない（ログに残すため）
void chat_shape(const char *body, size_t len, char *out, size_t cap);
// i 番目のツールの結果を足す（0 から順に、全部呼ぶ）
void chat_result(Chat *c, int i, sc_tool_outcome_t outcome, const char *text);
// 同じ。jpeg（base64 の文字を n 字。なければ NULL）も一緒に見せる
void chat_result_jpeg(Chat *c, int i, sc_tool_outcome_t outcome, const char *text, const char *jpeg, size_t n);
// i 番目のツールの呼び出しの名前（JSON の文字列）と引数（JSON のオブジェクト）。なければ false
bool chat_call(const Chat *c, int i, js_val *name, js_val *input);
// 最後の返事のうち、考えている間に見せるもの: 地の文（search は false）と、Web の道具が調べる言葉や URL（true）。順に fn に渡す
void chat_notes(const Chat *c, void (*fn)(void *ctx, bool search, js_val text), void *ctx);
// 今のターンを丸ごと消す
void chat_rollback(Chat *c);
// max バイトまでで、字の途中にならない長さ
size_t chat_chunk(const char *text, size_t max);

#ifdef __cplusplus
}
#endif
