// 本体のキーボードの中身（firmware/spec/kbd.qnt と 1 対 1）。関数の名前は仕様の pure def に合わせている。
// 打った字は UTF-8 のバイト列で持ち、長さとカーソルは字の数で数える。指の座標から向きや字数を決めるのは呼ぶ側（画面の部品）。
#include <string.h>
#include "kbd.h"

static const struct { sc_key_kind_t kind; int8_t group; } LAYOUT[SC_KB_CELLS] = {
    {SC_KEY_CHARS, 0}, {SC_KEY_CHARS, 1}, {SC_KEY_CHARS, 2}, {SC_KEY_BS, -1},
    {SC_KEY_CHARS, 3}, {SC_KEY_CHARS, 4}, {SC_KEY_CHARS, 5}, {SC_KEY_SPACE, -1},
    {SC_KEY_CHARS, 6}, {SC_KEY_CHARS, 7}, {SC_KEY_CHARS, 8}, {SC_KEY_ENTER, -1},
    {SC_KEY_MARK, -1}, {SC_KEY_CHARS, 9}, {SC_KEY_CHARS, 10}, {SC_KEY_MODE, -1},
};
static const char *const KANA[11][5] = {
    {"あ", "い", "う", "え", "お"}, {"か", "き", "く", "け", "こ"}, {"さ", "し", "す", "せ", "そ"},
    {"た", "ち", "つ", "て", "と"}, {"な", "に", "ぬ", "ね", "の"}, {"は", "ひ", "ふ", "へ", "ほ"},
    {"ま", "み", "む", "め", "も"}, {"や", "「", "ゆ", "」", "よ"}, {"ら", "り", "る", "れ", "ろ"},
    {"わ", "を", "ん", "ー", "〜"}, {"、", "。", "？", "！", "…"},
};
static const char *const ALPHA[11][5] = {
    {"@", "#", "/", "&", "_"}, {"a", "b", "c", "", ""}, {"d", "e", "f", "", ""},
    {"g", "h", "i", "", ""}, {"j", "k", "l", "", ""}, {"m", "n", "o", "", ""},
    {"p", "q", "r", "s", ""}, {"t", "u", "v", "", ""}, {"w", "x", "y", "z", ""},
    {"-", ":", ";", "=", "+"}, {".", ",", "?", "!", "'"},
};
// 数字のモードの記号（kbd.qnt の DIGIT）。1〜9 は盤の内側への向きが全部うまる。下の段はフリックなし。@ は左下のキー
static const char *const DIGIT[11][5] = {
    {"1", "", "", "!", "?"}, {"2", "#", "", "$", ";"}, {"3", "%", "", "&", "*"},
    {"4", "", "+", "=", "-"}, {"5", "(", "\"", ")", "'"}, {"6", "[", "^", "]", "`"},
    {"7", "", "/", "|", "\\"}, {"8", "<", "~", ">", "_"}, {"9", "{", ":", "}", ","},
    {"0", "", "", "", ""}, {".", "", "", "", ""},
};
// ゛小: 左の字を右の字に変える（kbd.qnt の MARK と同じ）
static const char *const MARK[][2] = {
    {"か", "が"}, {"が", "か"}, {"き", "ぎ"}, {"ぎ", "き"}, {"く", "ぐ"}, {"ぐ", "く"},
    {"け", "げ"}, {"げ", "け"}, {"こ", "ご"}, {"ご", "こ"},
    {"さ", "ざ"}, {"ざ", "さ"}, {"し", "じ"}, {"じ", "し"}, {"す", "ず"}, {"ず", "す"},
    {"せ", "ぜ"}, {"ぜ", "せ"}, {"そ", "ぞ"}, {"ぞ", "そ"},
    {"た", "だ"}, {"だ", "た"}, {"ち", "ぢ"}, {"ぢ", "ち"}, {"つ", "っ"}, {"っ", "づ"}, {"づ", "つ"},
    {"て", "で"}, {"で", "て"}, {"と", "ど"}, {"ど", "と"},
    {"は", "ば"}, {"ば", "ぱ"}, {"ぱ", "は"}, {"ひ", "び"}, {"び", "ぴ"}, {"ぴ", "ひ"},
    {"ふ", "ぶ"}, {"ぶ", "ぷ"}, {"ぷ", "ふ"}, {"へ", "べ"}, {"べ", "ぺ"}, {"ぺ", "へ"},
    {"ほ", "ぼ"}, {"ぼ", "ぽ"}, {"ぽ", "ほ"},
    {"あ", "ぁ"}, {"ぁ", "あ"}, {"い", "ぃ"}, {"ぃ", "い"}, {"う", "ぅ"}, {"ぅ", "う"},
    {"え", "ぇ"}, {"ぇ", "え"}, {"お", "ぉ"}, {"ぉ", "お"},
    {"や", "ゃ"}, {"ゃ", "や"}, {"ゆ", "ゅ"}, {"ゅ", "ゆ"}, {"よ", "ょ"}, {"ょ", "よ"}, {"わ", "ゎ"}, {"ゎ", "わ"},
};
// 英字の大文字と小文字（MARK の英字の部分。1 字ずつの表を作る代わりに並びを使う）
static const char LOWER[] = "abcdefghijklmnopqrstuvwxyz";
static const char *const UPPER[26] = {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                      "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"};
static const char *const LOWS[26] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
                                     "n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z"};

static const char *mark_of(const char *c) {
    for (size_t i = 0; i < sizeof MARK / sizeof MARK[0]; i++)
        if (strcmp(MARK[i][0], c) == 0) return MARK[i][1];
    if (c[0] && !c[1]) {
        const char *p = strchr(LOWER, c[0]);
        if (p) return UPPER[p - LOWER];
        if (c[0] >= 'A' && c[0] <= 'Z') return LOWS[c[0] - 'A'];
    }
    return NULL;
}

// ---------- UTF-8 の小さな道具（字の数え方は仕様と同じ: 1 字 = 1 つのコードポイント） ----------
int32_t sc_kb_utf8_len(char lead) {
    unsigned char c = (unsigned char)lead;
    return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}
static int32_t off(const char *buf, int32_t idx) {   // idx 字目が始まるバイトの位置
    int32_t o = 0;
    while (idx-- > 0) o += sc_kb_utf8_len(buf[o]);
    return o;
}
static int32_t count_chars(const char *s) {
    int32_t n = 0;
    for (int32_t o = 0; s[o]; o += sc_kb_utf8_len(s[o])) n++;
    return n;
}
// buf の idx 字目を c に置き換える（バイト数が変わってもよい）
static void replace_char(char *buf, int32_t *bytes, int32_t idx, const char *c) {
    int32_t o = off(buf, idx), old = sc_kb_utf8_len(buf[o]), n = (int32_t)strlen(c);
    memmove(buf + o + n, buf + o + old, (size_t)(*bytes - o - old + 1));
    memcpy(buf + o, c, (size_t)n);
    *bytes += n - old;
}
static void char_at(const char *buf, int32_t idx, char out[5]) {
    int32_t o = off(buf, idx), l = sc_kb_utf8_len(buf[o]);
    memcpy(out, buf + o, (size_t)l);
    out[l] = 0;
}

void sc_kb_start(sc_kb_t *kb, sc_layer_t m) {
    memset(kb, 0, sizeof *kb);
    kb->mode = m;
}
const char *sc_kb_char_at(sc_layer_t m, int32_t group, sc_dir_t d) {
    return m == SC_MKANA ? KANA[group][d] : m == SC_MALPHA ? ALPHA[group][d] : DIGIT[group][d];
}
bool sc_kb_reading(const sc_kb_t *kb) { return kb->pre_len > 0; }
static bool is_hold_key(int32_t cell) { return LAYOUT[cell].kind == SC_KEY_BS || LAYOUT[cell].kind == SC_KEY_SPACE; }
static const char *space(sc_layer_t m) { return m == SC_MKANA ? "　" : " "; }

// ---------- 文字列の小さな道具 ----------
// カーソルの位置に s（n 字）を入れる。字数の上限は呼ぶ側が見る
static void insert_at(sc_kb_t *kb, const char *s, int32_t n) {
    int32_t o = off(kb->text, kb->cur), sb = (int32_t)strlen(s);
    memmove(kb->text + o + sb, kb->text + o, (size_t)(kb->text_bytes - o + 1));
    memcpy(kb->text + o, s, (size_t)sb);
    kb->text_bytes += sb;
    kb->text_len += n;
    kb->cur += n;
}
static void remove_range(sc_kb_t *kb, int32_t a, int32_t b) {
    int32_t oa = off(kb->text, a), ob = off(kb->text, b);
    memmove(kb->text + oa, kb->text + ob, (size_t)(kb->text_bytes - ob + 1));
    kb->text_bytes -= ob - oa;
    kb->text_len -= b - a;
}
static void pre_clear(sc_kb_t *kb) {
    kb->pre_len = kb->pre_bytes = 0;
    kb->pre[0] = 0;
}
static void pre_push(sc_kb_t *kb, const char *c) {
    int32_t n = (int32_t)strlen(c);
    memcpy(kb->pre + kb->pre_bytes, c, (size_t)n + 1);
    kb->pre_bytes += n;
    kb->pre_len++;
}

// ---------- 変換の候補 ----------
int32_t sc_kb_stem(const sc_kb_t *kb) { return kb->okuri > 0 ? off(kb->pre, kb->okuri) : kb->pre_bytes; }
void sc_kb_offer(sc_kb_t *kb, const char *word, int32_t bytes, int32_t n) {
    if (!kb->conv) return;
    const char *rest = kb->pre + sc_kb_stem(kb);
    size_t rest_bytes = strlen(rest) + 1;
    kb->cand_n = n + 1;
    if (kb->sel >= n || (size_t)bytes + rest_bytes > sizeof kb->cand) return;   // 読みのまま
    memcpy(kb->cand, word, (size_t)bytes);
    memcpy(kb->cand + bytes, rest, rest_bytes);
}
// 変換を始める・やめる・候補を替える。次に sc_kb_offer で候補をもらうまでは、読みのまま
static void set_conv(sc_kb_t *kb, bool conv, int32_t sel) {
    kb->conv = conv;
    kb->sel = sel;
    if (!conv) kb->okuri = 0;
    kb->cand_n = 1;
    strcpy(kb->cand, conv ? kb->pre : "");
}

// ---------- 文字を打つ ----------
static void commit(sc_kb_t *kb) {
    const char *add = kb->conv ? kb->cand : kb->pre;
    int32_t n = kb->conv ? count_chars(kb->cand) : kb->pre_len;
    if (kb->text_len + n > SC_KB_TEXT_MAX) return;   // あふれるときは確定しない（読みは残る）
    insert_at(kb, add, n);
    pre_clear(kb);
    set_conv(kb, false, 0);
}

static void type_char(sc_kb_t *kb, const char *c) {
    if (!c[0]) return;
    if (kb->mode != SC_MKANA) {
        if (kb->text_len < SC_KB_TEXT_MAX) insert_at(kb, c, 1);
    } else if (kb->conv) {                   // 変換中に打つと、候補を確定してから次の読み
        if (kb->text_len + count_chars(kb->cand) > SC_KB_TEXT_MAX) return;
        commit(kb);
        pre_push(kb, c);
    } else if (kb->pre_len < SC_KB_PRE_MAX) {
        pre_push(kb, c);
        if (kb->okuri > 0) set_conv(kb, true, 0);   // 送りがなの 1 字目で変換が始まる
    }
}

static void backspace(sc_kb_t *kb) {
    if (kb->conv) set_conv(kb, false, 0);
    else if (kb->pre_len > 0) {
        kb->pre_bytes = off(kb->pre, kb->pre_len - 1);
        kb->pre[kb->pre_bytes] = 0;
        kb->pre_len--;
        kb->okuri = 0;
    } else if (kb->cur > 0) {
        remove_range(kb, kb->cur - 1, kb->cur);
        kb->cur--;
    }
}

static void mark(sc_kb_t *kb) {
    char c[5];
    if (kb->conv && kb->okuri == 0) return;
    if (kb->pre_len > 0) {
        char_at(kb->pre, kb->pre_len - 1, c);
        const char *m = mark_of(c);
        if (m) replace_char(kb->pre, &kb->pre_bytes, kb->pre_len - 1, m);
        if (m && kb->conv) set_conv(kb, true, 0);   // 変換中は送りがなだけを変え、最初の候補に戻す
    } else if (kb->cur > 0) {
        char_at(kb->text, kb->cur - 1, c);
        const char *m = mark_of(c);
        if (m) replace_char(kb->text, &kb->text_bytes, kb->cur - 1, m);
    }
}

static void space_key(sc_kb_t *kb, sc_dir_t d) {
    if (d == SC_DU && !kb->conv) kb->okuri = kb->pre_len;
    else if (d == SC_DC && kb->conv) set_conv(kb, true, (kb->sel + 1) % kb->cand_n);
    else if (d == SC_DC) {
        kb->okuri = 0;   // 送りがなを打たずに変換したら、送りがななし
        set_conv(kb, true, 0);
    }
}

// ---------- 指の出来事 ----------
void sc_kb_down(sc_kb_t *kb, int32_t cell) {
    sc_press_t p = {.cell = cell};
    if (is_hold_key(cell) && !sc_kb_reading(kb)) {
        p.kind = SC_PHOLD;
        p.phase = SC_GROWING;
        p.anchor = p.base = kb->cur;
    } else {
        p.kind = SC_PKEY;
        p.dir = SC_DC;
    }
    kb->press = p;
}
bool sc_kb_can_move(const sc_kb_t *kb) {
    return kb->press.kind == SC_PKEY &&
           (LAYOUT[kb->press.cell].kind == SC_KEY_CHARS || LAYOUT[kb->press.cell].kind == SC_KEY_SPACE);
}
void sc_kb_move(sc_kb_t *kb, sc_dir_t d) {
    if (kb->press.kind == SC_PKEY) kb->press.dir = d;
}
bool sc_kb_can_hold(const sc_kb_t *kb) { return kb->press.kind == SC_PHOLD && kb->press.phase == SC_GROWING; }
void sc_kb_hold(sc_kb_t *kb) {
    if (kb->press.kind != SC_PHOLD) return;
    kb->press.phase = SC_ARMED;
    kb->press.anchor = kb->press.base = kb->cur;
}
bool sc_kb_can_slide(const sc_kb_t *kb) { return kb->press.kind == SC_PHOLD && kb->press.phase == SC_ARMED; }
void sc_kb_slide(sc_kb_t *kb, int32_t n) {
    if (kb->press.kind != SC_PHOLD) return;
    int32_t c = kb->press.base + n;
    kb->cur = c < 0 ? 0 : c > kb->text_len ? kb->text_len : c;
}
void sc_kb_selection(const sc_kb_t *kb, int32_t *from, int32_t *to) {
    const sc_press_t *h = &kb->press;
    *from = *to = 0;
    if (h->kind == SC_PHOLD && h->phase == SC_ARMED && LAYOUT[h->cell].kind == SC_KEY_BS) {
        *from = h->anchor < kb->cur ? h->anchor : kb->cur;
        *to = h->anchor < kb->cur ? kb->cur : h->anchor;
    }
}
bool sc_kb_is_submit(const sc_kb_t *kb) {
    return kb->press.kind == SC_PKEY && LAYOUT[kb->press.cell].kind == SC_KEY_ENTER && !sc_kb_reading(kb);
}

void sc_kb_up(sc_kb_t *kb) {
    sc_press_t p = kb->press;
    int32_t from, to;
    sc_kb_selection(kb, &from, &to);
    kb->press = (sc_press_t){0};
    if (p.kind == SC_PHOLD) {
        if (p.phase == SC_GROWING) {
            if (LAYOUT[p.cell].kind == SC_KEY_BS) backspace(kb);
            else if (kb->text_len < SC_KB_TEXT_MAX) insert_at(kb, space(kb->mode), 1);
        } else if (LAYOUT[p.cell].kind == SC_KEY_BS) {
            remove_range(kb, from, to);
            kb->cur = from;
        }
    } else if (p.kind == SC_PKEY) {
        switch (LAYOUT[p.cell].kind) {
        case SC_KEY_CHARS: type_char(kb, sc_kb_char_at(kb->mode, LAYOUT[p.cell].group, p.dir)); break;
        case SC_KEY_BS: backspace(kb); break;
        case SC_KEY_SPACE: space_key(kb, p.dir); break;
        case SC_KEY_ENTER: if (sc_kb_reading(kb)) commit(kb); break;
        case SC_KEY_MARK: if (kb->mode == SC_MDIGIT) type_char(kb, "@"); else mark(kb); break;
        case SC_KEY_MODE: if (!sc_kb_reading(kb)) kb->mode = (sc_layer_t)((kb->mode + 1) % 3); break;
        }
    }
}

// ---------- 画面に見えるもの ----------
static const char *label(const sc_kb_t *kb, int32_t cell) {
    int32_t g = LAYOUT[cell].group;
    switch (LAYOUT[cell].kind) {
    case SC_KEY_CHARS: return sc_kb_char_at(kb->mode, g, SC_DC);   // 中央の字。英字・数字では行き先を sc_kb_hint で添える
    case SC_KEY_BS: return "⌫";
    case SC_KEY_SPACE: return kb->conv ? "次候補" : sc_kb_reading(kb) ? "変換" : "空白";
    case SC_KEY_ENTER: return "確定";
    case SC_KEY_MARK: return kb->mode == SC_MKANA ? "゛小" : kb->mode == SC_MALPHA ? "a/A" : "@";   // 数字では @
    case SC_KEY_MODE: return kb->mode == SC_MKANA ? "あ" : kb->mode == SC_MALPHA ? "A" : "1";
    }
    return "";
}
static int32_t neighbor(int32_t cell, sc_dir_t d) {
    int32_t x = cell % 4, y = cell / 4;
    switch (d) {
    case SC_DC: return cell;
    case SC_DL: return x == 0 ? -1 : cell - 1;
    case SC_DU: return y == 0 ? -1 : cell - 4;
    case SC_DR: return x == 3 ? -1 : cell + 1;
    case SC_DD: return y == 3 ? -1 : cell + 4;
    }
    return -1;
}
static bool nav_on(const sc_kb_t *kb) { return kb->press.kind == SC_PKEY && LAYOUT[kb->press.cell].kind == SC_KEY_CHARS; }

const char *sc_kb_shown(const sc_kb_t *kb, int32_t cell) {
    if (!nav_on(kb)) return label(kb, cell);
    for (int d = SC_DC; d <= SC_DD; d++)
        if (neighbor(kb->press.cell, (sc_dir_t)d) == cell)
            return sc_kb_char_at(kb->mode, LAYOUT[kb->press.cell].group, (sc_dir_t)d);
    return "";
}
const char *sc_kb_inner(const sc_kb_t *kb, sc_dir_t d) {
    if (nav_on(kb) && d != SC_DC && neighbor(kb->press.cell, d) == -1)
        return sc_kb_char_at(kb->mode, LAYOUT[kb->press.cell].group, d);
    return "";
}
// 英字・数字のモードで、押す前のキーに小さく出す行き先の字（かなと、ナビが開いている間は出さない）
const char *sc_kb_hint(const sc_kb_t *kb, int32_t cell, sc_dir_t d) {
    if (nav_on(kb) || kb->mode == SC_MKANA || d == SC_DC || LAYOUT[cell].kind != SC_KEY_CHARS) return "";
    return sc_kb_char_at(kb->mode, LAYOUT[cell].group, d);
}
int32_t sc_kb_lit_cell(const sc_kb_t *kb) { return nav_on(kb) ? neighbor(kb->press.cell, kb->press.dir) : -1; }
int32_t sc_kb_lit_inner(const sc_kb_t *kb) {
    return nav_on(kb) && neighbor(kb->press.cell, kb->press.dir) == -1 ? (int32_t)kb->press.dir : -1;
}
