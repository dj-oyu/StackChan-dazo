// jscan の読む側と書く側（docs/jscan-spec.md の 4 章が約束、7 章が方針）。
// 読む側は 2 段に分ける。
//   1 段目: 32 バイトずつ分類してビットのマスクにし、ビット演算で「文字列の中」「エスケープされた字」を出す（7.1・7.2）。
//           そこから、文法に効く字（括弧・区切り・閉じの "・数や true などの始まり）だけを残す
//   2 段目: 残った字を前から 1 つずつ、小さな状態機械に通す（7.3）
// 読み進め（js_next など）は、値の始まりから 1 段目をやり直して、値の終わりを探す（7.4）
#include "jscan.h"
#include <string.h>
#include "jscan_cls.h"

static const js_val NONE = {0, 0};

static int ctz(uint32_t x) { return __builtin_ctz(x); }
static bool is_ws(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static bool is_sep(uint8_t c) { return c <= 0x20 || c == '"' || c == ',' || c == ':' || c == '[' || c == ']' || c == '{' || c == '}'; }
static bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }
static int hexv(uint8_t c) {
    if (is_digit(c)) return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// ---- 1 段目 ----

typedef struct {
    const uint8_t *next, *base, *lo, *end;   // next: 次に分類する 32 バイトの始まり（16 に揃う）
    uint32_t tok;                            // 今のブロックで、まだ渡していない字
    uint32_t c_str, c_esc, c_ns;             // ブロックをまたぐ繰り上がり: 文字列の中・エスケープ・数などの途中
    bool bad;                                // 文字列の中の制御文字、知らないエスケープ、空白でない制御文字
} scan_t;

static void scan_init(scan_t *s, const char *lo, const char *end) {
    s->lo = (const uint8_t *)lo;
    s->end = (const uint8_t *)end;
    s->next = (const uint8_t *)((uintptr_t)lo & ~(uintptr_t)15);   // 4.7: 16 に切り下げた番地から読む
    s->base = s->next;
    s->tok = s->c_str = s->c_esc = s->c_ns = 0;
    s->bad = false;
}

static uint32_t prefix_xor(uint32_t x) {
    x ^= x << 1;
    x ^= x << 2;
    x ^= x << 4;
    x ^= x << 8;
    x ^= x << 16;
    return x;
}

// \ の後ろが正しいエスケープか（4.3。\u は 16 進が 4 つ）
static bool escape_ok(const uint8_t *q, const uint8_t *end) {
    if (q >= end) return false;
    switch (*q) {
    case '"': case '\\': case '/': case 'b': case 'f': case 'n': case 'r': case 't': return true;
    case 'u':
        if (end - q < 5) return false;
        for (int i = 1; i <= 4; i++)
            if (hexv(q[i]) < 0) return false;
        return true;
    default: return false;
    }
}

static bool scan_block(scan_t *s) {
    const uint8_t *b = s->next;
    if (b >= s->end) return false;
    s->base = b;
    s->next = b + 32;
    jscan_cls_t x, y = {0, 0, 0, 0, 0};
    jscan_cls(b, &x);   // 実機は PIE 版（jscan_cls.h）
    if (b + 16 < s->end) jscan_cls(b + 16, &y);   // 後ろの 16 バイトに本文がなければ読まない（4.7）
    uint32_t valid = s->end - b >= 32 ? ~0u : (1u << (s->end - b)) - 1;
    if (s->lo > b) valid &= ~0u << (s->lo - b);
    uint32_t q = (x.q | y.q << 16) & valid, bs = (x.bs | y.bs << 16) & valid;
    uint32_t op = (x.op | y.op << 16) & valid, sep = (x.sep | y.sep << 16) & valid, ctrl = (x.ctrl | y.ctrl << 16) & valid;

    uint32_t escaped = 0;
    if (bs | s->c_esc) {   // 7.2: \ の並びの奇数番目が、次の字をエスケープする（分岐なしのビット演算）
        const uint32_t ODD = 0xAAAAAAAAu;
        uint32_t pe = bs & ~s->c_esc;
        uint32_t code = (((pe << 1) | ODD) - pe) ^ ODD;
        escaped = code ^ (bs | s->c_esc);
        uint32_t esc = code & bs;   // エスケープを始める \ .
        s->c_esc = esc >> 31;
        for (uint32_t e = esc; e; e &= e - 1)   // 珍しいので、1 つずつ見る
            if (!escape_ok(b + ctz(e) + 1, s->end)) s->bad = true;
    }
    uint32_t qr = q & ~escaped;                  // 本物の "
    uint32_t in = prefix_xor(qr) ^ s->c_str;     // 文字列の中（開きの " を含み、閉じの " を含まない）
    s->c_str = (uint32_t)((int32_t)in >> 31);
    if (ctrl & in) s->bad = true;                // 文字列の中の生の制御文字
    for (uint32_t c = ctrl & ~in; c; c &= c - 1)   // 外の制御文字は、空白の 3 つだけ（7.7 の (c) の、珍しい方の確かめ）
        if (!is_ws(b[ctz(c)])) s->bad = true;
    uint32_t ns = ~sep & ~in & valid;            // 数や true などの字
    uint32_t start = ns & ~((ns << 1) | s->c_ns);
    s->c_ns = ns >> 31;
    s->tok = (op & ~in) | (qr & ~in) | start;    // 括弧と区切り、閉じの "、数などの始まり
    if (jscan_fast && in == ~0u && !(q | bs | ctrl) && s->next < s->end)   // 7.7 の (e): 全部が文字列の中で止まる字もなければ、
        s->next += 16 * jscan_stop_scan(s->next, (uint32_t)((s->end - s->next + 15) >> 4));   // 止まる字のある 16 バイトまで飛ぶ
    return true;
}

static const uint8_t *scan_next(scan_t *s) {
    while (!s->tok)
        if (!scan_block(s)) return NULL;
    int i = ctz(s->tok);
    s->tok &= s->tok - 1;
    return s->base + i;
}

// 数（RFC 8259）か true・false・null の終わり。だめなら NULL
static const uint8_t *scalar_end(const uint8_t *p, const uint8_t *e) {
    static const char *const LIT[] = {"true", "false", "null"};
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(LIT[i]);
        if (*p == (uint8_t)LIT[i][0]) return (size_t)(e - p) >= n && memcmp(p, LIT[i], n) == 0 ? p + n : NULL;
    }
    if (p < e && *p == '-') p++;
    if (p < e && *p == '0') p++;
    else if (p < e && *p >= '1' && *p <= '9') while (++p < e && is_digit(*p)) {}
    else return NULL;
    if (p < e && *p == '.') {
        const uint8_t *d = ++p;
        while (p < e && is_digit(*p)) p++;
        if (p == d) return NULL;
    }
    if (p < e && (*p | 0x20) == 'e') {
        p++;
        if (p < e && (*p == '+' || *p == '-')) p++;
        const uint8_t *d = p;
        while (p < e && is_digit(*p)) p++;
        if (p == d) return NULL;
    }
    return p;
}

// ---- 2 段目 ----

// V: 値、VA: 値か ]（[ の直後）、KO: キーか }（{ の直後）、K: キー、C: :、NO: , か }、NA: , か ]、END: 根が終わった
enum { V, VA, KO, K, C, NO, NA, END };

js_val js_parse(const char *buf, size_t len) {
    if (!buf || len == 0 || len > (size_t)INT32_MAX) return NONE;
    const uint8_t *e = (const uint8_t *)buf + len, *t;
    scan_t s;
    scan_init(&s, buf, buf + len);
    int st = V, depth = 0;
    uint32_t obj = 0;   // 深さごとに「オブジェクト」
    while ((t = scan_next(&s))) {
        bool done = false;   // 値が 1 つ終わった
        switch (*t) {
        case '{': case '[':
            if ((st != V && st != VA) || depth == JS_MAX_DEPTH) return NONE;
            if (*t == '{') obj |= 1u << depth; else obj &= ~(1u << depth);
            depth++;
            st = *t == '{' ? KO : VA;
            break;
        case '}': if (st != KO && st != NO) return NONE; depth--; done = true; break;
        case ']': if (st != VA && st != NA) return NONE; depth--; done = true; break;
        case ',': if (st == NO) st = K; else if (st == NA) st = V; else return NONE; break;
        case ':': if (st != C) return NONE; st = V; break;
        case '"':   // 閉じの "
            if (st == KO || st == K) st = C;
            else if (st == V || st == VA) done = true;
            else return NONE;
            break;
        default: {
            if (st != V && st != VA) return NONE;
            const uint8_t *q = scalar_end(t, e);
            if (!q || (q < e && !is_sep(*q))) return NONE;
            done = true;
        }
        }
        if (done) st = depth == 0 ? END : (obj >> (depth - 1) & 1) ? NO : NA;
        if (s.bad) return NONE;
    }
    if (s.bad || s.c_str || st != END) return NONE;
    const char *p = buf, *q = buf + len;
    while (is_ws((uint8_t)*p)) p++;
    while (is_ws((uint8_t)q[-1])) q--;
    js_val v = {p, (uint32_t)(q - p)};
    return v;
}

// ---- 読み進め（確かめ済みの本文の上で） ----

static const char *skip_ws(const char *p, const char *e) {
    while (p < e && (uint8_t)*p <= 0x20) p++;
    return p;
}

// p から始まる値の終わり。文字列と入れ子は 1 段目で、数などは 1 字ずつ
static const char *skip_value(const char *p, const char *lim) {
    if (*p == '"' || *p == '{' || *p == '[') {
        scan_t s;
        scan_init(&s, p, lim);
        int d = 0;
        const uint8_t *t;
        while ((t = scan_next(&s))) {
            if (*t == '{' || *t == '[') d++;
            else if (*t == '}' || *t == ']') { if (--d == 0) return (const char *)t + 1; }
            else if (*t == '"' && d == 0) return (const char *)t + 1;
        }
        return lim;
    }
    while (p < lim && !is_sep((uint8_t)*p)) p++;
    return p;
}

js_type_t js_type(js_val v) {
    if (!v.p) return JS_NONE;
    switch (*v.p) {
    case '{': return JS_OBJ;
    case '[': return JS_ARR;
    case '"': return JS_STR;
    case 't': return JS_TRUE;
    case 'f': return JS_FALSE;
    case 'n': return JS_NULL;
    default: return JS_NUM;
    }
}

js_iter js_iter_begin(js_val v) {
    js_iter it = {0, 0, false};
    js_type_t t = js_type(v);
    if (t == JS_OBJ || t == JS_ARR) {
        it.p = v.p + 1;
        it.end = v.p + v.n - 1;   // 閉じの括弧
        it.obj = t == JS_OBJ;
    }
    return it;
}

bool js_next(js_iter *it, js_val *key, js_val *val) {
    if (!it->p) return false;
    const char *p = skip_ws(it->p, it->end);
    if (p < it->end && *p == ',') p = skip_ws(p + 1, it->end);
    if (p >= it->end) { it->p = it->end; return false; }
    js_val k = NONE;
    if (it->obj) {
        const char *ke = skip_value(p, it->end);
        k.p = p;
        k.n = (uint32_t)(ke - p);
        p = skip_ws(skip_ws(ke, it->end) + 1, it->end);   // : を越える
    }
    const char *ve = skip_value(p, it->end);
    if (key) *key = k;
    if (val) { val->p = p; val->n = (uint32_t)(ve - p); }
    it->p = ve;
    return true;
}

int js_count(js_val v) {
    js_iter it = js_iter_begin(v);
    int n = 0;
    while (js_next(&it, NULL, NULL)) n++;
    return n;
}

js_val js_at(js_val arr, int i) {
    js_iter it = js_iter_begin(arr);
    js_val v;
    if (i < 0) return NONE;
    while (js_next(&it, NULL, &v))
        if (i-- == 0) return v;
    return NONE;
}

js_val js_get(js_val obj, const char *key) {
    if (js_type(obj) != JS_OBJ) return NONE;
    js_iter it = js_iter_begin(obj);
    js_val k, v;
    while (js_next(&it, &k, &v))
        if (js_str_eq(k, key)) return v;
    return NONE;
}

bool js_is_true(js_val v) { return v.p && *v.p == 't'; }

bool js_int(js_val v, int64_t *out) {
    if (js_type(v) != JS_NUM) return false;
    const char *p = v.p, *e = v.p + v.n;
    bool neg = *p == '-';
    uint64_t a = 0, lim = neg ? (uint64_t)1 << 63 : ((uint64_t)1 << 63) - 1;
    for (p += neg; p < e; p++) {
        if (!is_digit((uint8_t)*p)) return false;   // 小数点か指数
        unsigned d = (unsigned)(*p - '0');
        if (a > (lim - d) / 10) return false;
        a = a * 10 + d;
    }
    *out = neg ? (int64_t)(0 - a) : (int64_t)a;
    return true;
}

// ---- 文字列の中身（4.3） ----

typedef struct {
    char *dst;
    size_t cap, n;
    const char *cmp;   // あれば、写す代わりに比べる
    bool diff;
} out_t;

static void put(out_t *o, uint8_t c) {
    if (o->n < o->cap) o->dst[o->n] = (char)c;
    if (o->cmp && !o->diff && (uint8_t)o->cmp[o->n] != c) o->diff = true;
    o->n++;
}

static void put_u(out_t *o, uint32_t u) {
    if (u < 0x80) { put(o, (uint8_t)u); return; }
    if (u < 0x800) { put(o, (uint8_t)(0xC0 | u >> 6)); put(o, (uint8_t)(0x80 | (u & 63))); return; }
    if (u < 0x10000) { put(o, (uint8_t)(0xE0 | u >> 12)); }
    else { put(o, (uint8_t)(0xF0 | u >> 18)); put(o, (uint8_t)(0x80 | (u >> 12 & 63))); }
    put(o, (uint8_t)(0x80 | (u >> 6 & 63)));
    put(o, (uint8_t)(0x80 | (u & 63)));
}

static uint32_t hex4(const char *p) {
    return (uint32_t)(hexv((uint8_t)p[0]) << 12 | hexv((uint8_t)p[1]) << 8 | hexv((uint8_t)p[2]) << 4 | hexv((uint8_t)p[3]));
}

// 文字列の値 v（" から " まで）を中身に直して o に出す
static void unescape(js_val v, out_t *o) {
    const char *s = v.p + 1, *e = v.p + v.n - 1;
    while (s < e && !(o->cmp && o->diff)) {
        if (*s != '\\') { put(o, (uint8_t)*s++); continue; }
        char d = s[1];
        s += 2;
        switch (d) {
        case 'b': put(o, '\b'); break;
        case 'f': put(o, '\f'); break;
        case 'n': put(o, '\n'); break;
        case 'r': put(o, '\r'); break;
        case 't': put(o, '\t'); break;
        case 'u': {
            uint32_t u = hex4(s);
            s += 4;
            if (u >= 0xD800 && u <= 0xDBFF && e - s >= 6 && s[0] == '\\' && s[1] == 'u') {   // サロゲートの組
                uint32_t lo = hex4(s + 2);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    s += 6;
                }
            }
            if ((u >= 0xD800 && u <= 0xDFFF) || u == 0) u = 0xFFFD;   // 片方だけのサロゲートと \u0000
            put_u(o, u);
            break;
        }
        default: put(o, (uint8_t)d);   // " \ /
        }
    }
}

bool js_str_eq(js_val v, const char *s) {
    if (js_type(v) != JS_STR || !s) return false;
    out_t o = {NULL, 0, 0, s, false};
    unescape(v, &o);
    return !o.diff && s[o.n] == 0;
}

int32_t js_str(js_val v, char *dst, size_t cap) {
    if (js_type(v) != JS_STR) return -1;
    if (!dst) cap = 0;
    out_t o = {dst, cap, 0, NULL, false};
    unescape(v, &o);
    if (cap > 0) {
        size_t k = cap - 1;
        if (o.n <= k) k = o.n;
        else   // 字の途中で切らない。UTF-8 の続きのバイトを 3 つまで戻る
            for (int j = 0; j < 3 && k > 0 && ((uint8_t)dst[k] & 0xC0) == 0x80; j++) k--;
        dst[k] = 0;
    }
    return (int32_t)o.n;
}

bool js_str_view(js_val v, const char **s, size_t *n) {
    if (js_type(v) != JS_STR || memchr(v.p + 1, '\\', v.n - 2)) return false;
    *s = v.p + 1;
    *n = v.n - 2;
    return true;
}

// ---- キーの照合（Bitap。7.5） ----
// names を 1 本のビット列に並べる。mask[c] のビット j は「j 番目の字が c」。キーの頭から 1 字ずつ進め、
// names[i] の最後のビットが、キーの最後の字で立っていれば一致。空のキーは end を 0xFF にして、別に扱う

bool js_keys_init(js_keys *k, const char *const *names, int n) {
    if (n < 0 || n > JS_MAX_KEYS) return false;
    memset(k, 0, sizeof *k);
    int bit = 0;
    for (int i = 0; i < n; i++) {
        size_t len = strlen(names[i]);
        if (bit + len > JS_KEYS_BYTES) return false;
        if (len == 0) { k->end[i] = 0xFF; continue; }
        k->start |= (uint64_t)1 << bit;
        for (size_t j = 0; j < len; j++, bit++) {
            uint8_t c = (uint8_t)names[i][j];
            if (c >= 128) return false;   // ASCII のキーだけ（表を 128 にするため）
            k->mask[c] |= (uint64_t)1 << bit;
        }
        k->end[i] = (uint8_t)(bit - 1);
    }
    k->n = (uint8_t)n;
    return true;
}

static uint64_t bitap(const js_keys *k, const uint8_t *s, size_t n) {
    uint64_t st = 0;
    for (size_t j = 0; j < n; j++) {
        uint64_t m = s[j] < 128 ? k->mask[s[j]] : 0;
        st = (j == 0 ? k->start : (st << 1) & ~k->start) & m;   // 頭からだけ始め、隣の名前へは移らない
        if (!st) return 0;
    }
    return st;
}

int js_get_keys(js_val obj, const js_keys *k, js_val *out) {
    for (int i = 0; i < k->n; i++) out[i] = NONE;
    if (js_type(obj) != JS_OBJ || k->n == 0) return 0;
    js_iter it = js_iter_begin(obj);
    js_val key, v;
    int found = 0;
    while (found < k->n && js_next(&it, &key, &v)) {
        const uint8_t *s = (const uint8_t *)key.p + 1;
        size_t n = key.n - 2;
        char tmp[JS_KEYS_BYTES + 1];
        if (memchr(s, '\\', n)) {   // エスケープのあるキーは、中身に直してから
            int32_t m = js_str(key, tmp, sizeof tmp);
            if (m > JS_KEYS_BYTES) continue;
            s = (const uint8_t *)tmp;
            n = (size_t)m;
        }
        uint64_t st = n ? bitap(k, s, n) : 0;
        for (int i = 0; i < k->n; i++) {
            bool hit = k->end[i] == 0xFF ? n == 0 : (st >> k->end[i]) & 1;
            if (hit && !out[i].p) { out[i] = v; found++; }
        }
    }
    return found;
}

// ---- 書く（4.5） ----

void jw_init(jw *w, char *buf, size_t cap) {
    memset(w, 0, sizeof *w);
    w->buf = buf;
    w->cap = cap;
}

static bool fail(jw *w) { w->err = true; return false; }

static void raw(jw *w, const char *s, size_t n) {
    if (w->err) return;
    if (w->buf) {
        if (n > w->cap - w->len) { fail(w); return; }
        memmove(w->buf + w->len, s, n);
    }
    w->len += n;
}

// 値を書く前: 区切りの , と、形の確かめ
static bool value(jw *w) {
    if (w->err) return false;
    if (w->depth == 0) return w->len == 0 || fail(w);   // 根は 1 つだけ
    uint32_t b = 1u << (w->depth - 1);
    if (w->obj & b) {
        if (!w->key) return fail(w);
        w->key = false;
        return true;
    }
    if (w->has & b) raw(w, ",", 1);
    w->has |= b;
    return !w->err;
}

static void nest(jw *w, char c, bool obj) {
    if (!value(w)) return;
    if (w->depth == JS_MAX_DEPTH) { fail(w); return; }
    raw(w, &c, 1);
    uint32_t b = 1u << w->depth++;
    w->has &= ~b;
    if (obj) w->obj |= b; else w->obj &= ~b;
}

static void unnest(jw *w, char c, bool obj) {
    if (w->err) return;
    if (w->depth == 0 || w->key || (bool)((w->obj >> (w->depth - 1)) & 1) != obj) { fail(w); return; }
    raw(w, &c, 1);
    w->depth--;
}

void jw_obj(jw *w) { nest(w, '{', true); }
void jw_obj_end(jw *w) { unnest(w, '}', true); }
void jw_arr(jw *w) { nest(w, '[', false); }
void jw_arr_end(jw *w) { unnest(w, ']', false); }

static void str(jw *w, const char *s, size_t n) {
    static const char HEX[] = "0123456789abcdef";
    raw(w, "\"", 1);
    size_t run = 0;   // エスケープの要らない字は、まとめて写す
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c >= 0x20 && c != '"' && c != '\\') { run++; continue; }
        raw(w, s + i - run, run);
        run = 0;
        char e[6] = {'\\', (char)c, 0, 0, 0, 0};
        size_t m = 2;
        switch (c) {
        case '"': case '\\': break;
        case '\b': e[1] = 'b'; break;
        case '\f': e[1] = 'f'; break;
        case '\n': e[1] = 'n'; break;
        case '\r': e[1] = 'r'; break;
        case '\t': e[1] = 't'; break;
        default: e[1] = 'u'; e[2] = '0'; e[3] = '0'; e[4] = HEX[c >> 4]; e[5] = HEX[c & 15]; m = 6;
        }
        raw(w, e, m);
    }
    raw(w, s + n - run, run);
    raw(w, "\"", 1);
}

void jw_key(jw *w, const char *k) {
    if (w->err) return;
    if (w->depth == 0 || !(w->obj >> (w->depth - 1) & 1) || w->key) { fail(w); return; }
    uint32_t b = 1u << (w->depth - 1);
    if (w->has & b) raw(w, ",", 1);
    w->has |= b;
    str(w, k, strlen(k));
    raw(w, ":", 1);
    w->key = true;
}

void jw_str(jw *w, const char *s) { if (value(w)) str(w, s, strlen(s)); }
void jw_strn(jw *w, const char *s, size_t n) { if (value(w)) str(w, s, n); }
void jw_bool(jw *w, bool b) { if (value(w)) raw(w, b ? "true" : "false", b ? 4 : 5); }

void jw_int(jw *w, int64_t v) {
    if (!value(w)) return;
    char b[21];
    int i = sizeof b;
    uint64_t a = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
    do { b[--i] = (char)('0' + a % 10); a /= 10; } while (a);
    if (v < 0) b[--i] = '-';
    raw(w, b + i, sizeof b - (size_t)i);
}

void jw_raw(jw *w, const char *json, size_t n) { if (value(w)) raw(w, json, n); }

int32_t jw_end(jw *w) {
    if (w->err || w->depth != 0 || w->len == 0 || w->len > INT32_MAX) return -1;
    if (w->buf) {
        if (w->len >= w->cap) { fail(w); return -1; }
        w->buf[w->len] = 0;
    }
    return (int32_t)w->len;
}
