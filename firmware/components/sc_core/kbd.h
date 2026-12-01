// キーボードの中身の、sc_core.c だけが使う関数（kbd.qnt の pure def と同じ名前）。画面の部品は sc_core.h の関数だけを使う
#pragma once
#include "sc_core.h"

void sc_kb_start(sc_kb_t *kb, sc_layer_t m);
const char *sc_kb_char_at(sc_layer_t m, int32_t group, sc_dir_t d);   // "" はその向きに字がない
bool sc_kb_reading(const sc_kb_t *kb);
void sc_kb_down(sc_kb_t *kb, int32_t cell);
bool sc_kb_can_move(const sc_kb_t *kb);
void sc_kb_move(sc_kb_t *kb, sc_dir_t d);
bool sc_kb_can_hold(const sc_kb_t *kb);
void sc_kb_hold(sc_kb_t *kb);
bool sc_kb_can_slide(const sc_kb_t *kb);
void sc_kb_slide(sc_kb_t *kb, int32_t n);
bool sc_kb_is_submit(const sc_kb_t *kb);
void sc_kb_up(sc_kb_t *kb);
