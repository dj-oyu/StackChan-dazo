// jscan の PC のテスト（docs/jscan-spec.md の 8 章）。
//   読む側: 素直な再帰の構文解析（Ref）を正として、受け入れ・値の範囲・読み進め・文字列の中身・整数を全部比べる。
//           生成した「きれいな」文書は cJSON とも比べる（Ref 自身の答え合わせ）
//   置き場: 4.7 の範囲のすぐ外に、触ると落ちるページを置く（Windows の zig には ASan がない）。
//           範囲の中で本文の外にあるバイトは、紛らわしい字で埋める
//   書く側: 同じ木を cJSON_PrintUnformatted と jw で書き、バイトまで比べる
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "cJSON.h"
#include "jscan.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { if (g_fail++ < 30) { \
    printf("FAIL line %d: %s | ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 32); }
static uint32_t rn(uint32_t n) { return rnd() % n; }

// ---- 置き場（4.7）: [s_lo, s_lo + kArena) の前後に、触れないページ ----
static constexpr size_t kPage = 4096, kArena = 64 * 1024;
static uint8_t *s_lo;
static void arena_init() {
#ifdef _WIN32
    uint8_t *b = (uint8_t *)VirtualAlloc(nullptr, kArena + 2 * kPage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD old;
    VirtualProtect(b, kPage, PAGE_NOACCESS, &old);
    VirtualProtect(b + kPage + kArena, kPage, PAGE_NOACCESS, &old);
#else
    uint8_t *b = (uint8_t *)mmap(nullptr, kArena + 2 * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(b, kPage, PROT_NONE);
    mprotect(b + kPage + kArena, kPage, PROT_NONE);
#endif
    s_lo = b + kPage;
}
// 本文を、揃った置き場の off（0〜15）の位置に置く。at_end なら、16 に切り上げた終わりが触れないページの直前に来る。
// そうでなければ、置き場の始まりが触れないページの直後に来る
static const char *place(const std::string &doc, unsigned off, bool at_end) {
    size_t r = (off + doc.size() + 15) & ~(size_t)15;
    if (r == 0) r = 16;
    uint8_t *start = at_end ? s_lo + kArena - r : s_lo;
    static const char NOISE[] = "\"\\{}[],: \x01\x1f\x7f\xff";
    for (size_t i = 0; i < r; i++) start[i] = (uint8_t)NOISE[rn(sizeof NOISE - 1)];
    memcpy(start + off, doc.data(), doc.size());
    return (const char *)start + off;
}

// ---- 正とする構文解析（RFC 8259 と、深さの上限） ----
struct Node { js_type_t t; const char *p; uint32_t n; std::vector<int> kids, keys; };
struct Ref {
    const char *s, *e;
    std::vector<Node> nd;
    void ws() { while (s < e && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) s++; }
    bool lit(const char *w) {
        size_t n = strlen(w);
        if ((size_t)(e - s) < n || memcmp(s, w, n) != 0) return false;
        s += n;
        return true;
    }
    bool str() {
        for (s++; s < e;) {
            uint8_t c = (uint8_t)*s;
            if (c == '"') { s++; return true; }
            if (c < 0x20) return false;
            if (c != '\\') { s++; continue; }
            if (e - s < 2) return false;
            if (s[1] == 'u') {
                if (e - s < 6) return false;
                for (int i = 2; i < 6; i++) if (!isxdigit((uint8_t)s[i])) return false;
                s += 6;
            } else if (s[1] && strchr("\"\\/bfnrt", s[1])) s += 2;
            else return false;
        }
        return false;
    }
    bool digits() { const char *b = s; while (s < e && *s >= '0' && *s <= '9') s++; return s > b; }
    bool num() {
        if (s < e && *s == '-') s++;
        if (s < e && *s == '0') s++;
        else if (s < e && *s >= '1' && *s <= '9') digits();
        else return false;
        if (s < e && *s == '.') { s++; if (!digits()) return false; }
        if (s < e && (*s == 'e' || *s == 'E')) { s++; if (s < e && (*s == '+' || *s == '-')) s++; if (!digits()) return false; }
        return true;
    }
    int value(int d) {   // d は外側の入れ子の数
        if (s >= e) return -1;
        Node x{JS_NONE, s, 0, {}, {}};
        char c = *s;
        bool ok = true;
        if (c == '{' || c == '[') {
            if (d >= JS_MAX_DEPTH) return -1;
            x.t = c == '{' ? JS_OBJ : JS_ARR;
            char close = c == '{' ? '}' : ']';
            s++; ws();
            if (s < e && *s == close) s++;
            else for (;;) {
                if (x.t == JS_OBJ) {
                    if (s >= e || *s != '"') return -1;
                    int k = value(d + 1);
                    if (k < 0) return -1;
                    x.keys.push_back(k); ws();
                    if (s >= e || *s != ':') return -1;
                    s++; ws();
                }
                int v = value(d + 1);
                if (v < 0) return -1;
                x.kids.push_back(v); ws();
                if (s < e && *s == ',') { s++; ws(); continue; }
                if (s < e && *s == close) { s++; break; }
                return -1;
            }
        } else if (c == '"') { x.t = JS_STR; ok = str(); }
        else if (c == '-' || (c >= '0' && c <= '9')) { x.t = JS_NUM; ok = num(); }
        else if (c == 't') { x.t = JS_TRUE; ok = lit("true"); }
        else if (c == 'f') { x.t = JS_FALSE; ok = lit("false"); }
        else if (c == 'n') { x.t = JS_NULL; ok = lit("null"); }
        else return -1;
        if (!ok) return -1;
        x.n = (uint32_t)(s - x.p);
        nd.push_back(x);
        return (int)nd.size() - 1;
    }
    int parse() { ws(); int r = value(0); ws(); return r >= 0 && s == e ? r : -1; }
};

// 4.3 の決まりで、文字列（" から " まで）を中身に直す
static uint32_t hex4(const char *p) { char b[5] = {p[0], p[1], p[2], p[3], 0}; return (uint32_t)strtoul(b, nullptr, 16); }
static void put_utf8(std::string &o, uint32_t u) {
    if (u < 0x80) o += (char)u;
    else if (u < 0x800) { o += (char)(0xC0 | u >> 6); o += (char)(0x80 | (u & 63)); }
    else if (u < 0x10000) { o += (char)(0xE0 | u >> 12); o += (char)(0x80 | (u >> 6 & 63)); o += (char)(0x80 | (u & 63)); }
    else { o += (char)(0xF0 | u >> 18); o += (char)(0x80 | (u >> 12 & 63)); o += (char)(0x80 | (u >> 6 & 63)); o += (char)(0x80 | (u & 63)); }
}
static std::string decode(const char *p, uint32_t n) {
    std::string o;
    const char *s = p + 1, *e = p + n - 1;
    while (s < e) {
        if (*s != '\\') { o += *s++; continue; }
        char d = s[1];
        s += 2;
        switch (d) {
        case 'b': o += '\b'; break;
        case 'f': o += '\f'; break;
        case 'n': o += '\n'; break;
        case 'r': o += '\r'; break;
        case 't': o += '\t'; break;
        case 'u': {
            uint32_t u = hex4(s);
            s += 4;
            if (u >= 0xD800 && u <= 0xDBFF && e - s >= 6 && s[0] == '\\' && s[1] == 'u') {
                uint32_t lo = hex4(s + 2);
                if (lo >= 0xDC00 && lo <= 0xDFFF) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); s += 6; }
            }
            if ((u >= 0xD800 && u <= 0xDFFF) || u == 0) u = 0xFFFD;
            put_utf8(o, u);
            break;
        }
        default: o += d;   // " \ /
        }
    }
    return o;
}
// cap バイトの dst に写したときに残る中身（4.3: 字の途中では切らない。戻るのは 3 バイトまで）
static std::string cut(const std::string &f, size_t cap) {
    if (cap == 0) return "";
    size_t k = cap - 1;
    if (k >= f.size()) return f;
    for (int j = 0; j < 3 && k > 0 && ((uint8_t)f[k] & 0xC0) == 0x80; j++) k--;
    return f.substr(0, k);
}
static bool ref_int(const Node &x, int64_t *out) {
    const char *s = x.p, *e = x.p + x.n;
    for (const char *q = s; q < e; q++) if (*q == '.' || *q == 'e' || *q == 'E') return false;
    bool neg = *s == '-';
    unsigned __int128 a = 0;
    for (s += neg; s < e; s++) { a = a * 10 + (unsigned)(*s - '0'); if (a > ((unsigned __int128)1 << 63)) return false; }
    if (!neg && a == ((unsigned __int128)1 << 63)) return false;
    *out = neg ? (int64_t)(0 - (uint64_t)a) : (int64_t)a;
    return true;
}

static bool same(js_val v, const Node &x) { return v.p == x.p && v.n == x.n; }

// js_val を、正とする木の i 番目と比べる（子も）
static void cmp(js_val v, const Ref &r, int i) {
    const Node &x = r.nd[i];
    CHECK(same(v, x), "range %d+%u want %d+%u", v.p ? (int)(v.p - r.nd.back().p) : -1, v.n, (int)(x.p - r.nd.back().p), x.n);
    if (!same(v, x)) return;
    CHECK(js_type(v) == x.t, "type %d want %d", js_type(v), x.t);
    CHECK(js_is_true(v) == (x.t == JS_TRUE), "is_true %.*s", (int)x.n, x.p);
    int64_t a = 0, b = 0;
    bool want = x.t == JS_NUM && ref_int(x, &b), got = js_int(v, &a);
    CHECK(got == want && (!want || a == b), "int %.*s got %d %lld", (int)x.n, x.p, got, (long long)a);

    static char dst[4096 + 16];
    const char *sv = nullptr;
    size_t sn = 0;
    if (x.t == JS_STR) {
        std::string f = decode(x.p, x.n);
        CHECK(js_str(v, nullptr, 0) == (int32_t)f.size(), "str len %.*s", (int)x.n, x.p);
        if (f.size() < 4096) {
            CHECK(js_str(v, dst, sizeof dst) == (int32_t)f.size() && memcmp(dst, f.data(), f.size()) == 0 && dst[f.size()] == 0,
                  "str %.*s", (int)x.n, x.p);
            for (int t = 0; t < 6; t++) {   // 切るとき: 字の境目で切り、cap より後ろには書かない
                size_t cap = t < 3 ? (size_t)t : rn((uint32_t)f.size() + 2);
                memset(dst, 0xCC, sizeof dst);
                std::string want_cut = cut(f, cap);
                int32_t n = js_str(v, dst, cap);
                bool ok = n == (int32_t)f.size() && (cap == 0 || (memcmp(dst, want_cut.data(), want_cut.size()) == 0 && dst[want_cut.size()] == 0));
                for (size_t j = cap; j < cap + 16; j++) ok = ok && (uint8_t)dst[j] == 0xCC;
                CHECK(ok, "cut cap=%u %.*s", (unsigned)cap, (int)x.n, x.p);
            }
        }
        CHECK(js_str_eq(v, f.c_str()), "str_eq %.*s", (int)x.n, x.p);
        CHECK(!js_str_eq(v, (f + "x").c_str()), "str_eq longer %.*s", (int)x.n, x.p);
        if (!f.empty()) CHECK(!js_str_eq(v, f.substr(0, f.size() - 1).c_str()), "str_eq shorter %.*s", (int)x.n, x.p);
        bool esc = memchr(x.p, '\\', x.n) != nullptr;
        bool vok = js_str_view(v, &sv, &sn);
        CHECK(vok == !esc && (!vok || (sv == x.p + 1 && sn == x.n - 2)), "view %.*s", (int)x.n, x.p);
    } else {
        CHECK(js_str(v, dst, 8) == -1 && !js_str_view(v, &sv, &sn) && !js_str_eq(v, ""), "not str %.*s", 20, x.p);
    }

    int cnt = (x.t == JS_ARR || x.t == JS_OBJ) ? (int)x.kids.size() : 0;
    CHECK(js_count(v) == cnt, "count %d want %d", js_count(v), cnt);
    js_iter it = js_iter_begin(v);
    js_val k, val;
    for (int j = 0; j < cnt; j++) {
        bool ok = js_next(&it, &k, &val);
        CHECK(ok, "next %d/%d", j, cnt);
        if (!ok) break;
        CHECK(x.t == JS_OBJ ? same(k, r.nd[x.keys[j]]) : k.p == nullptr, "next key %d", j);
        CHECK(same(val, r.nd[x.kids[j]]), "next val %d", j);
    }
    CHECK(!js_next(&it, &k, &val) && !js_next(&it, nullptr, &val), "next past end %d", cnt);
    for (int j = 0; j < cnt && j < 40; j++) CHECK(same(js_at(v, j), r.nd[x.kids[j]]), "at %d", j);
    CHECK(js_at(v, cnt).p == nullptr && js_at(v, -1).p == nullptr, "at out %d", cnt);

    if (x.t == JS_OBJ) {   // js_get は前のものを返す。js_get_keys は js_get と同じ答え
        std::vector<std::string> names;
        for (int j = 0; j < cnt; j++) {
            std::string kj = decode(r.nd[x.keys[j]].p, r.nd[x.keys[j]].n);
            int first = j;
            for (int f = 0; f < j; f++) if (decode(r.nd[x.keys[f]].p, r.nd[x.keys[f]].n) == kj) { first = f; break; }
            CHECK(same(js_get(v, kj.c_str()), r.nd[x.kids[first]]), "get %s", kj.c_str());
            names.push_back(kj);
        }
        CHECK(js_get(v, "\x01missing").p == nullptr, "get missing %d", cnt);
        static const char *EXTRA[] = {"a", "ab", "abc", "b", "xab", "type", "t\"y", "", "id", "Key", "missing"};
        std::vector<std::string> pick;
        size_t bytes = 0;
        int want_n = (int)rn(JS_MAX_KEYS + 1);
        for (int t = 0; t < 40 && (int)pick.size() < want_n; t++) {
            std::string s = (!names.empty() && rn(2)) ? names[rn((uint32_t)names.size())] : EXTRA[rn(11)];
            bool ascii = true;   // 名前は ASCII だけ（4.1）
            for (char c : s) ascii = ascii && (uint8_t)c < 128;
            if (!ascii || bytes + s.size() > JS_KEYS_BYTES) continue;
            bytes += s.size();
            pick.push_back(s);
        }
        std::vector<const char *> ptr;
        for (auto &s : pick) ptr.push_back(s.c_str());
        js_keys ks;
        CHECK(js_keys_init(&ks, ptr.data(), (int)ptr.size()), "keys_init %d %u", (int)ptr.size(), (unsigned)bytes);
        js_val out[JS_MAX_KEYS];
        int found = js_get_keys(v, &ks, out), want_found = 0;
        for (size_t j = 0; j < pick.size(); j++) {
            js_val g = js_get(v, ptr[j]);
            want_found += g.p != nullptr;
            CHECK(out[j].p == g.p && out[j].n == g.n, "get_keys %s", ptr[j]);
        }
        CHECK(found == want_found, "get_keys found %d want %d", found, want_found);
    } else {
        CHECK(js_get(v, "a").p == nullptr, "get on %d", x.t);
    }
    for (int j = 0; j < cnt; j++) {   // 子は、正とする範囲から作って比べる（上で、範囲が同じことは確かめた）
        if (x.t == JS_OBJ) cmp(js_val{r.nd[x.keys[j]].p, r.nd[x.keys[j]].n}, r, x.keys[j]);
        cmp(js_val{r.nd[x.kids[j]].p, r.nd[x.kids[j]].n}, r, x.kids[j]);
    }
}

// cJSON と比べる（正とする構文解析と、4.3 の中身の答え合わせ）
static void cmp_cjson(const cJSON *c, const Ref &r, int i) {
    const Node &x = r.nd[i];
    switch (x.t) {
    case JS_NULL: CHECK(cJSON_IsNull(c), "cjson null"); break;
    case JS_TRUE: CHECK(cJSON_IsTrue(c), "cjson true"); break;
    case JS_FALSE: CHECK(cJSON_IsFalse(c), "cjson false"); break;
    case JS_NUM: CHECK(cJSON_IsNumber(c) && strtod(std::string(x.p, x.n).c_str(), nullptr) == c->valuedouble, "cjson num %.*s", (int)x.n, x.p); break;
    case JS_STR: CHECK(cJSON_IsString(c) && decode(x.p, x.n) == c->valuestring, "cjson str %.*s", (int)x.n, x.p); break;
    default: {
        CHECK(x.t == JS_OBJ ? cJSON_IsObject(c) : cJSON_IsArray(c), "cjson container");
        const cJSON *ch = c->child;
        for (size_t j = 0; j < x.kids.size(); j++, ch = ch->next) {
            if (!ch) { CHECK(false, "cjson short"); return; }
            if (x.t == JS_OBJ) CHECK(decode(r.nd[x.keys[j]].p, r.nd[x.keys[j]].n) == ch->string, "cjson key");
            cmp_cjson(ch, r, x.kids[j]);
        }
        CHECK(ch == nullptr, "cjson long");
    }
    }
}

static void check_at(const std::string &doc, bool clean, unsigned off, bool at_end) {
    if (doc.size() + 16 > kArena) return;
    const char *b = place(doc, off, at_end);
    Ref r{b, b + doc.size(), {}};
    int root = r.parse();
    js_val v = js_parse(b, doc.size());
    CHECK((root >= 0) == (v.p != nullptr), "accept %d want %d: %.100s", v.p != nullptr, root >= 0, doc.c_str());
    if (root >= 0 && v.p) cmp(v, r, root);
    if (clean && root >= 0 && !at_end) {
        cJSON *c = cJSON_ParseWithLength(b, doc.size());
        CHECK(c != nullptr, "cjson refused %.100s", doc.c_str());
        if (c) { cmp_cjson(c, r, root); cJSON_Delete(c); }
    }
}
static void check_doc(const std::string &doc, bool clean) {
    check_at(doc, clean, rn(16), false);
    check_at(doc, false, rn(16), true);
}

// ---- でたらめな JSON ----
struct Gen {
    std::string s;
    bool clean = true;   // \u0000 と片方だけのサロゲートは cJSON と答えが違う（4.3）
    void ws() {
        uint32_t r = rn(10);
        int n = r < 6 ? 0 : r == 9 ? 1 + (int)rn(40) : 1 + (int)rn(3);
        while (n-- > 0) s += " \t\n\r"[rn(4)];
    }
    void u(uint32_t v) { char b[8]; snprintf(b, sizeof b, rn(2) ? "\\u%04x" : "\\u%04X", (unsigned)v); s += b; }
    void chars(int n) {
        static const char *E[] = {"\\\"", "\\\\", "\\/", "\\b", "\\f", "\\n", "\\r", "\\t"};
        static const char *U8[] = {"\xc3\xa9", "\xe3\x81\x82", "\xf0\x9f\x98\x80"};
        while (n-- > 0) switch (rn(16)) {
            case 0: s += E[rn(8)]; break;
            case 1: { int k = 1 + (int)rn(9); while (k--) s += "\\\\"; if (rn(2)) s += "\\\""; break; }   // \ の長い並び
            case 2: s += U8[rn(3)]; break;
            case 3: u(rn(2) ? 1 + rn(0xD7FF) : 0xE000 + rn(0x2000)); break;
            case 4: u(0xD800 + rn(0x400)); u(0xDC00 + rn(0x400)); break;
            case 5: if (rn(6) == 0) { clean = false; u(rn(2) ? 0 : 0xD800 + rn(0x800)); } else s += 'q'; break;
            case 6: s += (char)(0x80 + rn(0x80)); break;   // 確かめない生のバイト
            case 7: for (int k = 8 + (int)rn(40); k-- > 0;) s += rn(4) ? "\xe3\x81\x82" : "a"; break;   // 止まる字のない長い並び（7.7 の (e)）
            default: { char c; do c = (char)(0x20 + rn(0x5f)); while (c == '"' || c == '\\'); s += c; }
        }
    }
    void str() { s += '"'; uint32_t r = rn(10); chars((int)(r < 6 ? rn(8) : r < 9 ? rn(40) : rn(300))); s += '"'; }
    void key() {
        static const char *K[] = {"a", "ab", "abc", "b", "bab", "xab", "type", "\\u0074ype", "t\\\"y", "", "id", "ID", "Key", "text",
                                  "a_very_long_key_name_that_crosses_16_bytes"};
        if (rn(3)) { s += '"'; s += K[rn(15)]; s += '"'; } else str();
    }
    void digits(int k) { while (k-- > 0) s += (char)('0' + rn(10)); }
    void num() {
        if (rn(2)) s += '-';
        if (rn(4) == 0) s += '0'; else { s += (char)('1' + rn(9)); digits((int)rn(21)); }
        if (rn(4) == 0) { s += '.'; digits(1 + (int)rn(6)); }
        if (rn(5) == 0) { s += "eE"[rn(2)]; if (rn(2)) s += "+-"[rn(2)]; digits(1 + (int)rn(3)); }
    }
    void val(int d) {
        switch (rn(d < 6 ? 10 : 6)) {
        case 0: s += "null"; break;
        case 1: s += "true"; break;
        case 2: s += "false"; break;
        case 3: num(); break;
        case 4: case 5: str(); break;
        case 6: case 7: {
            s += '['; ws();
            for (int i = 0, n = (int)rn(6); i < n; i++) { if (i) { ws(); s += ','; ws(); } val(d + 1); }
            ws(); s += ']';
            break;
        }
        default: {
            s += '{'; ws();
            for (int i = 0, n = (int)rn(6); i < n; i++) { if (i) { ws(); s += ','; ws(); } key(); ws(); s += ':'; ws(); val(d + 1); }
            ws(); s += '}';
        }
        }
    }
};
static std::string mutate(std::string d) {
    static const char M[] = "\"\\{}[],:0-.eE \x01ntfu\x7f";
    for (int k = 1 + (int)rn(3); k > 0 && !d.empty(); k--) {
        size_t i = rn((uint32_t)d.size());
        switch (rn(4)) {
        case 0: d[i] = M[rn(sizeof M - 1)]; break;
        case 1: d.insert(d.begin() + (long)i, M[rn(sizeof M - 1)]); break;
        case 2: d.erase(i, 1); break;
        default: d.resize(i);
        }
    }
    return d;
}

static void reader_hand() {
    static const struct { const char *doc; bool ok; } H[] = {
        {"", false}, {"  ", false}, {"0", true}, {"-0", true}, {"01", false}, {"-", false}, {"1.", false}, {".5", false},
        {"1e", false}, {"1e+", false}, {"1E+5", true}, {"+1", false}, {"NaN", false}, {"Infinity", false}, {"true", true},
        {" true ", true}, {"tru", false}, {"truex", false}, {"nul", false}, {"null", true}, {"[1,]", false}, {"[,1]", false},
        {"[1 2]", false}, {"{\"a\":1,}", false}, {"{\"a\" 1}", false}, {"{a:1}", false}, {"{\"a\":}", false}, {"[]]", false},
        {"{}{}", false}, {"[", false}, {"\"", false}, {"\"\\\"", false}, {"\"\\x\"", false}, {"\"\\u12\"", false},
        {"\"\\u12G4\"", false}, {"\"a\x01\"", false}, {"\"\x7f\"", true}, {"\"\\ud800\"", true}, {"\"\\u0000\"", true},
        {"\"\\uDBFF\\uDFFF\"", true}, {"[\"\\\\\"]", true}, {"{\"\\\\\":\"\\\"}\"}", true}, {"1 2", false}, {"[\t\n\r ]", true},
        {"\x0b" "1", false}, {"\"\xff\xfe\"", true}, {"{\"a\":[{\"b\":[]}]}", true}, {"[1,{\"a\":\"}\"},\"]\"]", true},
        {"{\"a\":1}x", false}, {"[\"a\"\"b\"]", false}, {"[1e5,-0.0e-0,123456789012345678901234567890]", true},
    };
    for (auto &h : H) {
        Ref r{h.doc, h.doc + strlen(h.doc), {}};
        CHECK((r.parse() >= 0) == h.ok, "ref %s", h.doc);   // 正とする側の答え合わせ
        for (unsigned off = 0; off < 16; off++) { check_at(h.doc, false, off, false); check_at(h.doc, false, off, true); }
    }
    for (int d = 31; d <= 34; d++) {   // 深さ 32 までは通し、33 からは断る
        std::string a = std::string(d, '[') + std::string(d, ']');
        std::string o;
        for (int i = 0; i < d; i++) o += "{\"k\":";
        o += "1" + std::string(d, '}');
        CHECK((js_parse(place(a, 3, true), a.size()).p != nullptr) == (d <= JS_MAX_DEPTH), "depth arr %d", d);
        CHECK((js_parse(place(o, 5, false), o.size()).p != nullptr) == (d <= JS_MAX_DEPTH), "depth obj %d", d);
    }
    // 4.3 の決まりそのもの（正とする decode の答え合わせ）
    struct { const char *in, *out; } D[] = {
        {"\"\\u0000\"", "\xef\xbf\xbd"}, {"\"\\ud800x\"", "\xef\xbf\xbdx"}, {"\"\\ud800\\u0041\"", "\xef\xbf\xbd" "A"},
        {"\"\\udc00\\ud800\"", "\xef\xbf\xbd\xef\xbf\xbd"}, {"\"\\uDBFF\\uDFFF\"", "\xf4\x8f\xbf\xbf"}, {"\"\\u00e9\\/\"", "\xc3\xa9/"},
    };
    for (auto &d : D) {
        CHECK(decode(d.in, (uint32_t)strlen(d.in)) == d.out, "decode %s", d.in);
        char b[32];
        js_val v = js_parse(place(d.in, 7, true), strlen(d.in));
        CHECK(js_str(v, b, sizeof b) == (int32_t)strlen(d.out) && strcmp(b, d.out) == 0, "js_str %s", d.in);
    }
    js_val none = {nullptr, 0};   // 「ない」はどこに渡してもよい
    js_iter it = js_iter_begin(none);
    int64_t i64;
    CHECK(js_type(none) == JS_NONE && js_get(none, "a").p == nullptr && js_count(none) == 0 && js_at(none, 0).p == nullptr &&
              js_str(none, nullptr, 0) == -1 && !js_int(none, &i64) && !js_next(&it, nullptr, &none) && !js_is_true(none), "none");
    // js_keys の上限
    const char *n17[17] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p", "q"};
    const char *b64[4] = {"0123456789abcdef", "0123456789abcdef", "0123456789abcdef", "0123456789abcdef"};
    const char *b65[2] = {"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", "x"};
    js_keys ks;
    CHECK(js_keys_init(&ks, n17, 16) && !js_keys_init(&ks, n17, 17), "keys count");
    CHECK(js_keys_init(&ks, b64, 4) && !js_keys_init(&ks, b65, 2) && js_keys_init(&ks, b65, 1), "keys bytes");
    const char *hi[1] = {"Ã©"};
    CHECK(!js_keys_init(&ks, hi, 1), "keys non-ascii");
    CHECK(js_keys_init(&ks, n17, 0) && js_get_keys(js_parse(place("{\"a\":1}", 0, true), 7), &ks, nullptr) == 0, "keys none");
}

// ---- 書く側: 同じ木を cJSON と jw で書く ----
static std::string wstr() {
    std::string s;
    for (int n = (int)rn(20); n > 0; n--) { uint32_t r = rn(8); s += (char)(r == 0 ? 1 + rn(31) : r == 1 ? "\"\\/\x7f"[rn(4)] : r == 2 ? 0x80 + rn(0x80) : 0x20 + rn(0x5f)); }
    return s;
}
static cJSON *wgen(jw *w, int d) {
    switch (rn(d < 5 ? 6 : 3)) {
    case 0: { bool b = rn(2); jw_bool(w, b); return cJSON_CreateBool(b); }
    case 1: {
        int64_t v = rn(3) ? (int64_t)((((uint64_t)rnd() << 32) | rnd()) % 1999999999999999ull) - 999999999999999ll : (int64_t)rn(200) - 100;
        jw_int(w, v);
        return cJSON_CreateNumber((double)v);
    }
    case 2: { std::string s = wstr(); if (rn(2)) jw_str(w, s.c_str()); else jw_strn(w, s.data(), s.size()); return cJSON_CreateString(s.c_str()); }
    case 3: case 4: {
        cJSON *a = cJSON_CreateArray();
        jw_arr(w);
        for (int n = (int)rn(5); n > 0; n--) cJSON_AddItemToArray(a, wgen(w, d + 1));
        jw_arr_end(w);
        return a;
    }
    default: {
        cJSON *o = cJSON_CreateObject();
        jw_obj(w);
        for (int n = (int)rn(5); n > 0; n--) { std::string k = wstr(); jw_key(w, k.c_str()); cJSON_AddItemToObject(o, k.c_str(), wgen(w, d + 1)); }
        jw_obj_end(w);
        return o;
    }
    }
}

static void writer() {
    static char buf[1 << 16];
    for (int t = 0; t < 3000; t++) {
        uint64_t seed = s_rng;
        jw w{};
        jw_init(&w, nullptr, 0);   // 長さだけ数える
        cJSON_Delete(wgen(&w, 0));
        int32_t counted = jw_end(&w);
        s_rng = seed;
        jw_init(&w, buf, sizeof buf);
        cJSON *c = wgen(&w, 0);
        int32_t n = jw_end(&w);
        char *want = cJSON_PrintUnformatted(c);
        CHECK(n == (int32_t)strlen(want) && strcmp(buf, want) == 0 && counted == n, "write %d/%d\n got %.200s\nwant %.200s", n, counted, buf, want);
        s_rng = seed;   // 1 バイト足りない: 失敗の旗を立て、置き場の外に書かない
        memset(buf, 0x5A, sizeof buf);
        jw_init(&w, buf, strlen(want));
        cJSON_Delete(wgen(&w, 0));
        CHECK(jw_end(&w) == -1 && w.err && (uint8_t)buf[strlen(want)] == 0x5A, "short %u", (unsigned)strlen(want));
        cJSON_free(want);
        cJSON_Delete(c);
    }
    jw w{};
    char b[96];
    auto fresh = [&]() { memset(b, 0, sizeof b); jw_init(&w, b, sizeof b); };
    fresh(); jw_str(&w, "\"\\/\b\f\n\r\t\x01\x1f\x7f");
    CHECK(jw_end(&w) > 0 && strcmp(b, "\"\\\"\\\\/\\b\\f\\n\\r\\t\\u0001\\u001f\x7f\"") == 0, "escapes %s", b);
    fresh(); jw_strn(&w, "a\0b", 3);
    CHECK(jw_end(&w) > 0 && strcmp(b, "\"a\\u0000b\"") == 0, "nul %s", b);
    fresh(); jw_arr(&w); jw_int(&w, INT64_MIN); jw_int(&w, INT64_MAX); jw_int(&w, 0); jw_arr_end(&w);
    CHECK(jw_end(&w) > 0 && strcmp(b, "[-9223372036854775808,9223372036854775807,0]") == 0, "int64 %s", b);
    fresh(); jw_arr(&w); jw_int(&w, 1); jw saved = w; jw_int(&w, 2); w = saved; jw_int(&w, 3); jw_arr_end(&w);
    CHECK(jw_end(&w) == 5 && strcmp(b, "[1,3]") == 0, "restore %s", b);
    fresh(); memcpy(b + 60, "{\"x\":[1,2]}", 11); jw_arr(&w); jw_raw(&w, b + 60, 11); jw_arr_end(&w);
    CHECK(jw_end(&w) == 13 && strcmp(b, "[{\"x\":[1,2]}]") == 0, "raw %s", b);
    fresh(); jw_obj(&w); jw_key(&w, "k"); jw_raw(&w, b + 1, 3);   // 同じ置き場の、書く位置より前（キーの "k"）
    jw_obj_end(&w);
    CHECK(jw_end(&w) == 9 && strcmp(b, "{\"k\":\"k\"}") == 0, "raw back %s", b);
    // 形の誤り
    fresh(); jw_obj(&w); jw_int(&w, 1); CHECK(w.err && jw_end(&w) == -1, "value without key");
    fresh(); jw_arr(&w); jw_key(&w, "a"); CHECK(w.err, "key in array");
    fresh(); jw_obj(&w); jw_arr_end(&w); CHECK(w.err, "close mismatch");
    fresh(); jw_obj(&w); jw_key(&w, "a"); jw_key(&w, "b"); CHECK(w.err, "key twice");
    fresh(); jw_obj(&w); jw_key(&w, "a"); jw_obj_end(&w); CHECK(w.err, "key without value");
    fresh(); jw_int(&w, 1); jw_int(&w, 2); CHECK(w.err, "two roots");
    fresh(); jw_arr(&w); CHECK(!w.err && jw_end(&w) == -1, "unclosed");
    fresh(); jw_arr_end(&w); CHECK(w.err, "close at root");
    fresh(); CHECK(jw_end(&w) == -1, "empty");
    jw_init(&w, nullptr, 0);
    for (int i = 0; i < JS_MAX_DEPTH; i++) jw_arr(&w);
    CHECK(!w.err, "depth 32");
    jw_arr(&w);
    CHECK(w.err, "depth 33");
    char small[8 + 8];
    memset(small, 0x5A, sizeof small);
    jw_init(&w, small, 8); jw_str(&w, "abcdefgh");
    size_t at = w.len;
    jw_int(&w, 1);
    CHECK(w.err && w.len == at && (uint8_t)small[8] == 0x5A, "after error nothing more");
}

#ifdef _WIN32
static LONG WINAPI on_crash(EXCEPTION_POINTERS *e) {
    printf("crash: code %lx address %p（4.7 の範囲の外を読んだか）\n", e->ExceptionRecord->ExceptionCode,
           (void *)e->ExceptionRecord->ExceptionInformation[1]);
    fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

int main() {
#ifdef _WIN32
    SetUnhandledExceptionFilter(on_crash);
#endif
    arena_init();
    reader_hand();
    for (int i = 0; i < 20000; i++) {
        Gen g;
        g.ws(); g.val(0); g.ws();
        check_doc(g.s, g.clean);
        if (i < 300) for (unsigned off = 1; off < 16; off++) check_at(g.s, false, off, off & 1);   // 全部の位置
        if (g.s.size() < 400) for (int k = 0; k < 4; k++) check_doc(mutate(g.s), false);
    }
    writer();
    printf("jscan: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
