// 辞書引き（agent/main/dict.cpp）と、sc_core の変換をつないだテスト。引数は test_dict.txt から skk_prep.py で作った辞書
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "dict.h"
#include "sc_core.h"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("dict_test:%d: %s\n", __LINE__, #x); s_failed++; } } while (0)

static bool any(const char *, int) { return true; }
static bool no_kawa(const char *s, int n) { return std::string(s, n).find("巛") == std::string::npos; }   // 画面にない字の代わり

static std::string find(const char *stem, const char *rest, int sel, int *n = nullptr, bool (*ok)(const char *, int) = any) {
    DictWord w = dict_find((std::string(stem) + rest).c_str(), (int)strlen(stem), sel, ok);
    if (n) *n = w.n;
    return w.text ? std::string(w.text, w.bytes) : "";
}

static sc_world_t w;
static void post(sc_event_kind_t kind, int32_t arg = 0) {
    sc_event_t e = {};
    e.kind = kind;
    e.arg = arg;
    CHECK(sc_apply(&w, &e) == SC_OK);
    if (!w.kb.conv) return;
    DictWord d = dict_find(w.kb.pre, sc_kb_stem(&w.kb), w.kb.sel, no_kawa);
    sc_kb_offer(&w.kb, d.text, d.bytes, d.n);
}
static void key(int cell, int dir = SC_DC) {
    post(SC_EV_KB_DOWN, cell);
    if (dir != SC_DC) post(SC_EV_KB_MOVE, dir);
    post(SC_EV_KB_UP);
}
static bool cand(const char *s) { return strcmp(w.kb.cand, s) == 0; }

int main(int, char **argv) {
    int n = -1;
    CHECK(find("かんじ", "", 0, &n) == "" && n == 0);   // 辞書を開く前

    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("辞書が開けない\n"); return 1; }
    static uint64_t image[4096];
    size_t len = fread(image, 1, sizeof image, f);
    fclose(f);
    uint8_t *base = (uint8_t *)image;

    // 書いていない Flash（全部 0xFF）、途中で切れたもの、中身が 1 バイト違うもの
    static uint64_t erased[64];
    memset(erased, 0xFF, sizeof erased);
    CHECK(!dict_open((uint8_t *)erased, sizeof erased));
    CHECK(!dict_open(base, len / 2));
    base[len - 1] ^= 1;
    CHECK(!dict_open(base, len));
    CHECK(find("かんじ", "", 0, &n) == "" && n == 0);
    base[len - 1] ^= 1;
    CHECK(dict_open(base, sizeof image));   // 辞書より大きい領域を渡してよい

    CHECK(find("かんじ", "", 0, &n) == "漢字" && n == 4);
    CHECK(find("かんじ", "", 1) == "感じ");                          // 注釈は付かない
    CHECK(find("かんじ", "", 2, &n, no_kawa) == "幹事" && n == 3);   // 画面にない字の候補は飛ばす
    CHECK(find("かんじ", "", 3, &n, no_kawa) == "" && n == 3);
    CHECK(find("おに", "", 0, &n, no_kawa) == "" && n == 0);
    CHECK(find("すたっくちゃん", "", 0) == "スタックチャン");
    CHECK(find("ない", "", 0, &n) == "" && n == 0);

    // 送りがなの最初の字から、引く子音を決める
    CHECK(find("か", "く", 1, &n) == "欠" && n == 2);
    CHECK(find("か", "ぐ", 0) == "嗅");
    // 音便（っ・ん・い）と じ は、元になりうる行を全部引いて、同じ候補を 1 つにまとめる（配られている辞書には音便の見出しがほとんどない）
    CHECK(find("わら", "っ", 0, &n) == "笑" && n == 1);
    CHECK(find("と", "っ", 0, &n) == "撮" && find("と", "っ", 1) == "取" && find("と", "っ", 2) == "捕" && n == 3);
    CHECK(find("よ", "ん", 0, &n) == "読" && find("よ", "ん", 2) == "呼" && find("よ", "ん", 3) == "世" && n == 4);
    CHECK(find("およ", "い", 0) == "泳" && find("か", "い", 0, &n) == "買" && find("か", "い", 1) == "書" && n == 4);
    CHECK(find("かん", "じ", 0, &n) == "感" && n == 1 && find("えい", "じ", 0) == "映" && find("はん", "じ", 0) == "判");
    CHECK(find("と", "つ", 0, &n) == "撮" && n == 1);   // つ は た行だけ
    CHECK(find("おも", "う", 0) == "思" && find("あ", "り", 0) == "有");
    CHECK(find("か", "", 0, &n) == "" && n == 0);       // 送りがなありの見出しは、送りがななしでは引かない
    CHECK(find("か", "ー", 0, &n) == "" && n == 0);     // 子音が決まらない

    // sc_core とつなぐ: かんし゛ → 変換 → 次候補（画面にない候補は出ず、最後は読みのまま）
    sc_init(&w, true, SC_BARE, SC_PTEXT);
    post(SC_EV_BOOT_DONE);
    post(SC_EV_TOUCH);
    post(SC_EV_KBD_ASK);
    key(1); key(13, SC_DU); key(2, SC_DL); key(12); key(7);
    CHECK(cand("漢字") && w.kb.cand_n == 4);
    key(7);
    CHECK(cand("感じ"));
    key(7);
    CHECK(cand("幹事"));
    key(7);
    CHECK(cand("かんじ"));
    key(7);
    CHECK(cand("漢字"));
    key(11);
    CHECK(strcmp(w.kb.text, "漢字") == 0 && cand(""));
    // か（送りがな）く → ゛ で引き直す
    key(1); key(7, SC_DU); key(1, SC_DU);
    CHECK(cand("書く"));
    key(7);
    CHECK(cand("欠く"));
    key(12);
    CHECK(cand("嗅ぐ"));
    key(11);
    CHECK(strcmp(w.kb.text, "漢字嗅ぐ") == 0 && w.kb.text_len == 4);
    // 入りきらない候補は確定せず、変換中のまま残る
    for (int i = 0; i < SC_KB_TEXT_MAX && w.kb.text_len < SC_KB_TEXT_MAX - 1; i++) { key(0); key(11); }
    key(1); key(13, SC_DU); key(2, SC_DL); key(12); key(7); key(11); key(0);
    CHECK(w.kb.text_len == SC_KB_TEXT_MAX - 1 && w.kb.conv && cand("漢字"));
    // 長すぎる候補は使わず、読みのままにする
    static const char big[SC_KB_CAND_BYTES] = {};
    sc_kb_offer(&w.kb, big, sizeof big, 1);
    key(3); key(7);
    CHECK(cand("漢字"));
    sc_kb_t kb = w.kb;
    strcpy(kb.cand, kb.pre);
    sc_kb_offer(&kb, big, sizeof big, 1);
    CHECK(strcmp(kb.cand, "かんじ") == 0 && kb.cand_n == 2);

    printf("dict: %d failed\n", s_failed);
    return s_failed != 0;
}
