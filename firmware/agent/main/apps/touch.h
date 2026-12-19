// 画面のどこに何があるかと、指の動きから仕様のイベントを決める処理（PC のテスト: test/host/touch_test.cpp）
#pragma once
#include <stdint.h>
#include "sc_core.h"

static constexpr int kKeyTop = 64, kKeyW = 80, kKeyH = 44;            // キーボード。上の段は打った字、その右端は ▽（閉じる）
static constexpr int kCloseX = 260;
static constexpr int kFieldTop = 196;                                 // ホームの入力欄（顔の下）
static constexpr int kMarkX = 256, kMarkH = 48;                       // ホームの右上の、ログのマーク（長押し）
static constexpr int kLogTop = 44;                                    // ログの上の段。幅 kKeyW の「戻る」「要点／全部」▲ ▼
static constexpr int kItemW = 160, kItemH = 62, kItemBottom = 186;    // 設定画面。2 列 × 3 段の項目
static constexpr int kButtonX[] = {0, 44, 124, 204, 260, 320};        // 設定画面の下の段（CoreS3 では字が 20 px。ハッカー・クラウドが入る幅）。「戻る」「服装」「音声」「カメラ」「再起動」の左端

// 指の読み取り 1 回分（t は μs）から、起こすイベントを決める。なければ false。
// キーボードは 1 分、入力欄は 5 秒さわらないと閉じる。長押しとこの時間が分かるように、指が動かなくても呼び続ける。
// 離したときの x, y は使わない（最後に触れていた所で決める）
// 隣の画面が触られて、スライドを話し直す。できるなら true で、e は先に起こすイベント（喋っているか、声の会話で聞いていれば、やめる。何もしていなければ SC_EV_NOTICE で、起こさなくてよい）。
// 考えている間、Realtime、見張り、設定の画面、文字の入力中は、話し直さない
bool replay_tap(const sc_world_t *w, sc_event_t *e);
void touch_activity(const sc_world_t *w, int64_t t);
bool touch_event(const sc_world_t *w, bool down, int x, int y, int64_t t, sc_event_t *e);
