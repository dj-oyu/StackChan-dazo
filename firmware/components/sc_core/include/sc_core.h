// StackChan の状態遷移の中心（firmware/spec/stackchan.qnt を C にしたもの）。
//
// - 入出力を持たない。ESP-IDF にも FreeRTOS にも依存しない（PC 上でテストする）
// - 状態は sc_world_t 1 つ。遷移は sc_can()（起こってよいか）と sc_apply()（次の状態）だけ
// - 名前と値は Quint の仕様と 1 対 1 にそろえる。仕様を変えたら、ここも同じに変える
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------- 定数（stackchan.qnt と同じ） ----------
#define SC_MAX_QUEUE 3
#define SC_MAX_INBOX 4
#define SC_MAX_CRON 16
#define SC_MAX_ROUNDS 5
#define SC_MAX_ATTEMPTS 3
#define SC_MAX_HISTORY 24     // 会話の履歴がこれ以上なら、次のターンの始めに全部忘れる
#define SC_MAX_BOOT_FAILURES 4
#define SC_TG_GUIDE_PAGES 7  // Telegram の準備の手順のページ数
#define SC_LOG_BACK_MAX 99   // ログをさかのぼれるページ数
#define SC_BUBBLE_MAX 999    // 吹き出しのページ数
#define SC_STALL_CHECKS 5    // セントリーモード: 何回続けて変わらなければ「止まった」か（比べるのは 1 分ごと）
#define SC_MAX_TOOLS_PER_RESP 2
#define SC_KB_TEXT_MAX 128   // 1 つの欄に打てる字数（kbd.qnt の KB_TEXT_MAX）
#define SC_KB_PRE_MAX 16     // ▽の読みの字数（KB_PRE_MAX）
#define SC_KB_CELLS 16
#define SC_SETTING_ITEMS 6   // 本体で打てる設定の数（SETTING_ITEMS。並びは net.cpp の KEYS と ui.cpp の kItems）
#define SC_KB_CAND_BYTES 256  // 候補 + 送りがな（skk_core の SKK_COMMIT_MAX）

// C の列の容量。履歴は SC_MAX_HISTORY のおかげで必ず入る。実行の記録は、仕様は全部、C は新しい SC_EXECS_CAP 件だけを残す
#define SC_HISTORY_CAP 64
#define SC_EXECS_CAP 64

// ---------- 型 ----------
typedef enum { SC_BOOT, SC_ONBOARDING, SC_AVATAR, SC_SETTINGS, SC_UPDATING, SC_SAFEMODE, SC_POWEROFF } sc_screen_t;
typedef enum { SC_OFORM, SC_OTRYING, SC_OFAILED } sc_onboard_t;
// SC_SENTRY: セントリーモード（スマホから見張る）。SC_VCHAT: 本体だけで聞いて喋る会話（spec/voice.qnt）。SC_TALK は Realtime
typedef enum { SC_IDLE, SC_TALK, SC_ANNOUNCE, SC_SENTRY, SC_VCHAT } sc_mode_t;
typedef enum { SC_PTEXT, SC_PREALTIME } sc_provider_t;   // AI プロバイダー: テキストだけ（呼びかけると VChat）/ Realtime の音声を持つ（Talk）
typedef enum { SC_VIDLE, SC_VLISTENING, SC_VTHINKING, SC_VSPEAKING } sc_vphase_t;
typedef struct { sc_vphase_t phase; int32_t heard, answered, interrupted, bannered, abandoned; } sc_voice_t;   // voice.qnt の Voice
typedef enum { SC_TNONE, SC_TCONNECTING, SC_TLISTENING, SC_TRESPONDING } sc_talk_t;
typedef enum { SC_BOK, SC_BLOW, SC_BCRITICAL } sc_battery_t;
typedef enum { SC_END_DONE, SC_END_TOUCH, SC_END_FAIL } sc_announce_end_t;
typedef enum { SC_KOFF, SC_KSETTING, SC_KASK } sc_kbd_t;  // 本体のキーボード: 閉じている / 設定の項目 / 頼みごと
typedef enum { SC_LOFF, SC_LBRIEF, SC_LALL } sc_log_view_t;   // ホームに重ねて出すログ: 閉じている / 要点 / 全部
typedef enum { SC_BARE, SC_HACKER } sc_outfit_t;              // 3D の顔の服装: 普段の姿 / ハッカーの服

// ---------- キーボードの中身（spec/kbd.qnt と 1 対 1） ----------
typedef enum { SC_DC, SC_DL, SC_DU, SC_DR, SC_DD } sc_dir_t;            // 中央・左・上・右・下（dirIndex の順）
typedef enum { SC_KEY_CHARS, SC_KEY_BS, SC_KEY_SPACE, SC_KEY_ENTER, SC_KEY_MARK, SC_KEY_MODE } sc_key_kind_t;
typedef enum { SC_MKANA, SC_MALPHA, SC_MDIGIT } sc_layer_t;
typedef enum { SC_GROWING, SC_ARMED } sc_hold_phase_t;
typedef enum { SC_PNONE, SC_PKEY, SC_PHOLD } sc_press_kind_t;
typedef struct {
    sc_press_kind_t kind;
    int32_t cell;
    sc_dir_t dir;                  // PKey
    sc_hold_phase_t phase;         // PHold
    int32_t anchor, base;          // PHold
} sc_press_t;
// 打った字は UTF-8 のバイト列で持つ（決めた文字列をそのまま NVS やエージェントに渡せる）。
// 長さ・カーソルは「何字」で数える（仕様の List[str] と同じ）。バイト数は 1 字 4 バイトまでで足りる大きさ
typedef struct {
    sc_layer_t mode;
    char text[SC_KB_TEXT_MAX * 4 + 1]; int32_t text_len, text_bytes, cur;
    char pre[SC_KB_PRE_MAX * 4 + 1]; int32_t pre_len, pre_bytes, okuri; bool conv;
    // 変換中に見えている候補（変換中でなければ空）、その番号（0 から）、候補の数（最後の 1 つは読みのまま）
    char cand[SC_KB_CAND_BYTES]; int32_t sel, cand_n;
    sc_press_t press;
} sc_kb_t;

typedef enum { SC_CH_HEAD, SC_CH_LED, SC_CH_FACE, SC_CH_COUNT } sc_channel_t;
typedef enum { SC_SRC_REMOTE, SC_SRC_TOOL, SC_SRC_STATUS, SC_SRC_TRACKER, SC_SRC_IDLEANIM, SC_SRC_BEAT, SC_SRC_COUNT } sc_req_src_t;
#define SC_NO_OWNER (-1)

typedef enum { SC_FROM_TELEGRAM, SC_FROM_CRON, SC_FROM_VOICE, SC_FROM_DEVICE } sc_source_t;
typedef enum { SC_MSG_CHAT, SC_MSG_STOP, SC_MSG_RESUME } sc_tg_msg_t;
typedef enum { SC_K_MOTION, SC_K_PHOTO, SC_K_SOUND, SC_K_CRONSET, SC_K_MEMORY, SC_K_WEAR_BARE, SC_K_WEAR_HACKER } sc_tool_kind_t;
typedef enum { SC_TOK, SC_TBADARGS, SC_TUNKNOWN, SC_TDENIED, SC_TBUSY, SC_TFAIL, SC_TTIMEOUT } sc_tool_outcome_t;
typedef enum { SC_R_TEXT, SC_R_TOOLS, SC_R_TRUNCATED, SC_R_ERR_RETRYABLE, SC_R_ERR_FATAL, SC_R_ERR_PARSE, SC_R_RATE_LIMITED, SC_R_PAUSED } sc_llm_kind_t;
typedef enum { SC_READY, SC_AWAIT_LLM, SC_BACKOFF, SC_RUN_TOOL, SC_DONE } sc_phase_t;
typedef enum { SC_F_TRUNCATED, SC_F_REJECTED, SC_F_BAD_RESPONSE, SC_F_RATE_LIMITED, SC_F_UNREACHABLE, SC_F_MAX_ROUNDS } sc_fail_reason_t;
typedef enum { SC_NO_RESULT, SC_REPLIED, SC_FAILED } sc_result_kind_t;

typedef struct {
    bool wakenet, tracker, idle_motion, beat, realtime, tts, display;
    bool stt;      // 文字起こし（VChat で聞いている間）
    bool camera;   // セントリーモードの配信と映像の比べ
} sc_res_t;

// 内蔵 RAM の作業領域（アリーナ）の持ち主（仕様の Arena）。同時に持つのは 1 つだけ
typedef enum { SC_ARENA_NONE, SC_ARENA_TTS, SC_ARENA_STT, SC_ARENA_LISTEN, SC_ARENA_CAMERA, SC_ARENA_REALTIME } sc_arena_t;

typedef struct { int32_t id; sc_tool_kind_t kind; } sc_call_t;

typedef enum { SC_E_USER, SC_E_TEXT, SC_E_TOOL_USE, SC_E_TOOL_RESULT } sc_entry_kind_t;
typedef struct {
    sc_entry_kind_t kind;
    sc_call_t call;               // SC_E_TOOL_USE
    int32_t result_id;            // SC_E_TOOL_RESULT
    sc_tool_outcome_t outcome;    // SC_E_TOOL_RESULT
    bool is_error;                // SC_E_TOOL_RESULT
} sc_entry_t;

typedef struct { sc_result_kind_t kind; sc_fail_reason_t reason; } sc_result_t;
typedef enum { SC_CALM, SC_THINKING, SC_REPLYING, SC_SORRY } sc_mood_t;   // エージェントの様子（待機中の顔と首の動きを選ぶ）

typedef struct {
    sc_phase_t phase;
    sc_source_t source;
    int32_t round, attempt;
    sc_call_t pending[SC_MAX_TOOLS_PER_RESP];
    int32_t pending_len;
    sc_entry_t history[SC_HISTORY_CAP];
    int32_t history_len;
    int32_t turn_start;
    int32_t replies;
    sc_result_t result;
    bool paused;
    sc_source_t inbox[SC_MAX_INBOX];
    int32_t inbox_len;
} sc_agent_t;

typedef struct {
    int32_t id;
    sc_tool_kind_t kind;
    sc_tool_outcome_t outcome;
    sc_source_t source;
    sc_mode_t mode;
    sc_screen_t screen;
} sc_exec_t;

typedef struct {
    int32_t fired, spoken, interrupted, bannered, injected, dropped;
    int32_t inbox_dropped, paused_dropped, lost_turns, talk_failed, cancelled_calls;
    int32_t stall_alerts;   // セントリーモードで「止まった」と Telegram に知らせた回数
    int32_t saves;          // 本体で打った設定を保存した回数（保存するのは kbd_item の項目）
} sc_counters_t;

typedef struct {
    sc_screen_t screen; sc_onboard_t onboard; bool asleep, overlay;
    int32_t guide;  // 初期設定の入力待ちの間に出す、Telegram の準備の手順のページ
    sc_kbd_t kbd;   // 本体のキーボードが開いているか、何を打っているか
    sc_kb_t kb;     // キーボードの中身。閉じているときは空
    int32_t kbd_item;   // 打っている設定の項目。閉じたあとも、次に開くまで残る
    bool field; sc_kb_t draft;   // ホームの入力欄が出ているか、頼みごとの下書き（閉じている間だけ持つ。再起動で消える）
    sc_log_view_t log; int32_t log_back;   // ログと、何ページ前を見ているか
    int32_t bubble;   // 返事の吹き出しの、まだ読んでいないページ数（0 なら出さない）
    sc_outfit_t outfit;   // 再起動しても残る（呼ぶ側が保存し、sc_init に渡す）
    sc_provider_t provider;   // 同じく、再起動しても残る
    sc_voice_t voice;     // VChat の中身
    bool configured, healthy; int32_t boot_failures; bool ota_pending, running_new;
    sc_battery_t battery; bool time_synced; int32_t cron_count;
    bool wifi, internet, tailnet, remote;
    sc_mode_t mode; sc_res_t res; sc_talk_t talk;
    sc_call_t voice_call; int32_t voice_call_len;   // 0 または 1
    int32_t queue; bool person;
    int32_t still; bool saw_motion;   // セントリーモード: 続けて変わらなかった回数 / 動きを見たか
    uint32_t req;                                    // bit (ch * SC_SRC_COUNT + src)
    sc_agent_t ag;
    sc_exec_t execs[SC_EXECS_CAP]; int32_t execs_len; int32_t next_id;
    sc_counters_t n;
} sc_world_t;

// ---------- 遷移（Quint の action と 1 対 1） ----------
typedef enum {
    SC_EV_POWER_ON, SC_EV_BOOT_DONE, SC_EV_MARK_HEALTHY, SC_EV_CRASH,
    SC_EV_ONBOARD_SUBMIT, SC_EV_ONBOARD_RESULT, SC_EV_ONBOARD_RETRY, SC_EV_ONBOARD_SKIP,
    SC_EV_GUIDE_NEXT, SC_EV_GUIDE_PREV,
    SC_EV_SAFE_RETRY, SC_EV_FACTORY_RESET, SC_EV_SETTINGS_OPEN, SC_EV_SETTINGS_CLOSE, SC_EV_SETTINGS_REBOOT, SC_EV_OUTFIT_NEXT, SC_EV_PROVIDER_NEXT,
    SC_EV_LOG_OPEN, SC_EV_LOG_SWITCH, SC_EV_LOG_SCROLL, SC_EV_LOG_CLOSE, SC_EV_BUBBLE_SHOW,
    SC_EV_OTA_START, SC_EV_OTA_DONE, SC_EV_BATTERY_TO, SC_EV_SLEEP, SC_EV_TOUCH,
    SC_EV_KBD_SETTING, SC_EV_KBD_ASK, SC_EV_KBD_CANCEL,
    SC_EV_KB_DOWN, SC_EV_KB_MOVE, SC_EV_KB_HOLD, SC_EV_KB_SLIDE, SC_EV_KB_UP,
    SC_EV_WIFI_UP, SC_EV_WIFI_DOWN, SC_EV_INTERNET_UP, SC_EV_INTERNET_DOWN,
    SC_EV_TAILNET_UP, SC_EV_TAILNET_DOWN, SC_EV_REMOTE_CONNECT, SC_EV_REMOTE_DISCONNECT,
    SC_EV_REMOTE_CMD, SC_EV_REMOTE_RELEASE, SC_EV_NTP_SYNC, SC_EV_SENTRY_START, SC_EV_SENTRY_STOP, SC_EV_SENTRY_FRAME,
    SC_EV_WAKE, SC_EV_HEARD, SC_EV_HEARD_NOTHING, SC_EV_CHAT_REPLY, SC_EV_SPEAK_END, SC_EV_TALK_CONNECTED, SC_EV_TALK_CONNECT_FAIL, SC_EV_USER_SPOKE, SC_EV_RESPONSE_DONE,
    SC_EV_BARGE_IN, SC_EV_TALK_END, SC_EV_TALK_DROP, SC_EV_VOICE_CALL, SC_EV_VOICE_TOOL_RUN,
    SC_EV_NOTICE, SC_EV_DRAIN_QUEUE, SC_EV_ANNOUNCE_END, SC_EV_PERSON_FOUND, SC_EV_PERSON_LOST,   // NOTICE: 外から通知が届いた（noticeIn）
    SC_EV_BEAT_ON, SC_EV_BEAT_OFF, SC_EV_TOOL_LEASE_EXPIRE,
    SC_EV_TG_ARRIVE, SC_EV_CRON_FIRE, SC_EV_AGENT_START, SC_EV_LLM, SC_EV_BACKOFF_ELAPSED,
    SC_EV_RUN_TOOL, SC_EV_FINISH,
    SC_EV_COUNT
} sc_event_kind_t;

typedef struct {
    sc_event_kind_t kind;
    bool ok;                         // onboardResult / otaDone / drainQueue(ttsOk) / chatReply(ttsOk) / sentryFrame(changed)
    sc_battery_t battery;            // batteryTo
    sc_announce_end_t how;           // announceEnd / speakEnd
    sc_tg_msg_t msg;                 // tgArrive
    sc_tool_kind_t kind_arg;         // voiceCall
    sc_tool_outcome_t ran;           // voiceToolRun / runTool
    sc_llm_kind_t llm;               // llm
    int32_t arg;                     // kbDown のマス / kbMove の向き（sc_dir_t）/ kbSlide の字数 / logScroll の向き / bubbleShow のページ数
    sc_tool_kind_t tools[SC_MAX_TOOLS_PER_RESP];  // llm(RTools)
    int32_t tools_len;
} sc_event_t;

typedef enum { SC_OK = 0, SC_ERR_NOT_ENABLED } sc_err_t;

void sc_init(sc_world_t *w, bool configured, sc_outfit_t outfit, sc_provider_t provider);
bool sc_can(const sc_world_t *w, const sc_event_t *e);
// sc_can が false なら何もせず SC_ERR_NOT_ENABLED
sc_err_t sc_apply(sc_world_t *w, const sc_event_t *e);

// ---------- 方針（純粋な関数） ----------
int sc_owner_of(uint32_t req, sc_channel_t ch);   // SC_NO_OWNER または sc_req_src_t
bool sc_voice_ok(sc_tool_kind_t k);
sc_mood_t sc_mood(const sc_agent_t *a);
sc_arena_t sc_arena_owner(sc_res_t r);   // 資源 r のときのアリーナの持ち主（仕様の arenaOwner）

// ---------- かな漢字変換（kbd.qnt の cands） ----------
// イベントのあと変換中なら、呼ぶ側は毎回、辞書の sel 番目の候補 word（送りがなは付けない）と候補の数 n を渡す。
// 読みのままの候補と、送りがなは、ここで足す。渡さなければ（辞書がないときも）、候補は読みのままの 1 つだけ
int32_t sc_kb_stem(const sc_kb_t *kb);            // 辞書を引く読みが、pre の先頭から何バイトか（うしろは送りがな）
void sc_kb_offer(sc_kb_t *kb, const char *word, int32_t bytes, int32_t n);

// ---------- キーボードの画面に見えるもの（kbd.qnt の shown / inner / litCell / litInner / selection） ----------
const char *sc_kb_shown(const sc_kb_t *kb, int32_t cell);   // マスに書く字（"" は空白）
const char *sc_kb_inner(const sc_kb_t *kb, sc_dir_t d);      // 押したキーの中の、向き d の側に書く字
const char *sc_kb_hint(const sc_kb_t *kb, int32_t cell, sc_dir_t d);   // 押す前のキーに小さく出す行き先の字
int32_t sc_kb_lit_cell(const sc_kb_t *kb);                   // 光っているマス（なければ -1）
int32_t sc_kb_lit_inner(const sc_kb_t *kb);                  // 光っている、押したキーの中の向き（なければ -1）
void sc_kb_selection(const sc_kb_t *kb, int32_t *from, int32_t *to);   // ⌫ の長押しで選んだ範囲
int32_t sc_kb_utf8_len(char lead);                           // UTF-8 の 1 字のバイト数（先頭のバイトから）

#ifdef __cplusplus
}
#endif
