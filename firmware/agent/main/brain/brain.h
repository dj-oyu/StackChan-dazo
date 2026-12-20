// エージェント: Telegram と本体のキーボードからの頼みごとに、Claude（zclaw の通信）で答える。
// 状態を進めるのは仕様（sc_core）。ここは、今の状態で次に起きることを調べ、イベントにして渡すだけ。
// 通信は別のタスクでし、ほかは主のタスクだけが呼ぶ
#pragma once
#include "draw.h"
#include "sc_core.h"

struct BrainPorts {
    void (*post)(const sc_event_t *e);      // イベントをすぐ反映する（戻ったときには状態が進んでいる）
    const char *(*motion_name)(int i);      // 頼める動きの名前。なければ nullptr
    void (*play)(int i);                    // その動きをする
    DrawResult (*draw)(js_val input, char *why, size_t n);   // 絵を隣の画面に出す（components/draw）
    const char *(*script)();                                 // 出したのがスライドなら、その話す文（同上。印がある）
    DrawShot (*shot)(const char **jpeg, size_t *n);          // 出した絵の、画面の写真（同上）
    void (*screen)(int *w, int *h);                          // つながっている画面の大きさ。なければ 0（同上）
    bool (*music_ready)();                                   // 曲を作って鳴らせる（main/net/music.h）
    int (*music)(const js_val *input, char *why, size_t n);  // 曲を頼む。0 できた・1 だめ・2 待つ（同上）
    void (*show)(const char *text);         // 本体への返事を画面に出す
    bool (*say)(const char *text);          // 読み上げる文を積む（返事を、仕様の queue が 1 つ増えたときだけ渡す）
    bool (*groove_ready)();                 // Producer のループを鳴らせる（main/net/loops.h）。なければ nullptr
    void (*groove)(int mood, int energy, const char *title);   // ループと画面をそれにする（同上）
};

void brain_init(const BrainPorts &ports);
// 主のタスクから呼び続ける。w は今の状態
void brain_tick(const sc_world_t *w);
// 本体のキーボードで打った文（受信キューに入った直後に呼ぶ）
void brain_typed(const char *text, char *photo = nullptr);   // photo は所有権を渡す
