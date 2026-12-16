#include "source.h"
#include <stdio.h>
#include <string.h>

constexpr size_t kName = 64;

static js_val page_named(js_val pages, const char *name, js_val before) {   // before より前のページだけを見る（「ない」なら全部）
    js_iter it = js_iter_begin(pages);
    for (js_val v; *name && js_next(&it, nullptr, &v) && v.p != before.p;)
        if (js_str_eq(js_get(v, "name"), name)) return v;
    return {nullptr, 0};
}

static void copy(jw *w, js_val from, js_val but) {   // from の項目のうち、but にないものを写す
    js_iter it = js_iter_begin(from);
    for (js_val k, v; js_next(&it, &k, &v);) {
        char key[kName];
        js_str(k, key, sizeof key);
        if (js_type(js_get(but, key)) != JS_NONE) continue;
        jw_key(w, key);
        jw_raw(w, v.p, v.n);
    }
}

bool page_ready(js_val page) { return js_type(js_get(page, "svg")) == JS_STR; }

int deck_waiting(js_val all, char *out, size_t cap) {
    int n = 0;
    size_t o = 0;
    out[0] = '\0';
    js_iter it = js_iter_begin(js_get(all, "pages"));
    for (js_val v; js_next(&it, nullptr, &v);) {
        if (page_ready(v)) continue;
        char name[kName] = "";
        js_str(js_get(v, "name"), name, sizeof name);
        if (o + strlen(name) + 4 < cap) o += (size_t)snprintf(out + o, cap - o, "%s%s", n ? "、" : "", name);
        n++;
    }
    return n;
}

int32_t deck_merge(js_val old, js_val input, char *out, size_t cap, char *why, size_t n) {
    const js_val had = js_get(old, "pages"), pages = js_get(input, "pages"), palette = js_get(input, "palette"), none = {nullptr, 0};
    jw w;
    jw_init(&w, out, cap);
    jw_obj(&w);
    if (js_type(palette) != JS_NONE) jw_key(&w, "palette"), jw_raw(&w, palette.p, palette.n);
    jw_key(&w, "pages");
    jw_arr(&w);
    js_iter it = js_iter_begin(pages);
    for (js_val v; js_next(&it, nullptr, &v);) {
        if (js_type(v) != JS_OBJ) return snprintf(why, n, "pages の中身がページの形になっていない。"), -1;
        char name[kName] = "";
        js_str(js_get(v, "name"), name, sizeof name);
        if (js_type(page_named(pages, name, v)) != JS_NONE) return snprintf(why, n, "「%s」というページが 2 回出てくる。", name), -1;
        const js_val was = page_named(had, name, none);
        jw_obj(&w);
        copy(&w, v, none);
        if (js_type(was) != JS_NONE) copy(&w, was, v);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    const int32_t len = jw_end(&w);
    if (len < 0) snprintf(why, n, "全部のページを合わせると長すぎる。ページを減らすか、絵を簡単にする。");
    return len;
}

// <a> の中の文字（タグを除き、空白を 1 つにまとめる）。返事として Claude に渡す
static void inner_text(const char *s, const char *end, char *out, size_t cap) {
    size_t o = 0;
    bool tag = false, space = false;
    for (; s < end && o + 2 < cap; s++) {
        if (*s == '<' || *s == '>') { tag = *s == '<'; space = o > 0; continue; }
        if (tag) continue;
        if (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r') { space = o > 0; continue; }
        if (space) out[o++] = ' ', space = false;
        static const struct { const char *e; char c; } kEnt[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}};
        char c = *s;
        for (const auto &e : kEnt)
            if (!strncmp(s, e.e, strlen(e.e))) { c = e.c, s += strlen(e.e) - 1; break; }
        out[o++] = c;
    }
    out[o] = '\0';
}

// <a href="#name"> を並び順に読む（<use href> などは見ない）。next も合わせて、ページの番号に直す。押せる所のあるページは待つので next を書かない。
// 押されるのを待たずに回り続ける輪は作らない。text は svg を展開する場所（cap バイト）
bool deck_links(js_val all, Slides *plan, SlideAnswers *answer, char *text, size_t cap, char *why, size_t n) {
    constexpr int kMax = kSlideMax;   // それより多いときは deck_read が断る
    char name[kMax][kName];
    js_val page[kMax];
    int count = 0;
    js_iter it = js_iter_begin(js_get(all, "pages"));
    for (js_val v; js_next(&it, nullptr, &v) && count <= kMax;)
        if (page_ready(v) && count < kMax) js_str(js_get(v, "name"), name[count], kName), page[count++] = v;
        else if (page_ready(v)) return true;
    auto find = [&](const char *s, size_t len) {
        for (int j = 0; j < count; j++) if (strlen(name[j]) == len && memcmp(name[j], s, len) == 0) return j;
        return -1;
    };
    *plan = {};
    plan->pages = count;
    for (int i = 0; i < count; i++) {
        SlidePage &p = plan->page[i];
        p.next = -1;
        if (js_str(js_get(page[i], "svg"), text, cap) < 0) continue;   // 長すぎる svg は、deck_read が断る
        for (const char *a = text; (a = strstr(a, "<a")); a += 2) {
            const char *close = strchr(a, '>'), *h = a + 2;
            if (!close || (a[2] != ' ' && a[2] != '\n' && a[2] != '\t' && a[2] != '\r')) continue;   // <animate> など
            while ((h = strstr(h, "href=")) && h < close && h[-1] != ' ' && h[-1] != ':' && h[-1] != '\n') h += 5;
            if (!h || h >= close || (h[5] != '"' && h[5] != '\'') || h[6] != '#') continue;   // 外への URL は押せる所にしない
            const char *to = h + 7, *stop = strchr(to, h[5]);
            const int len = stop ? (int)(stop - to) : 0;
            if (p.links == kLinkMax) return snprintf(why, n, "%d ページ目: 押せる所 <a> は %d 個まで。", i + 1, kLinkMax), false;
            const int t = len == 5 && memcmp(to, "reply", 5) == 0 ? kReply : find(to, (size_t)len);
            if (t == -1 && !(len == 5 && memcmp(to, "reply", 5) == 0))
                return snprintf(why, n, "%d ページ目: <a href=\"#%.*s\"> の行き先のページ「%.*s」がない（svg のあるページだけが行き先になる）。", i + 1, len, to, len, to), false;
            const char *end = strstr(close, "</a");
            inner_text(close + 1, end ? end : close + 1, (*answer)[i][p.links], kAnswer);
            if (t == kReply && !*(*answer)[i][p.links]) return snprintf(why, n, "%d ページ目: <a href=\"#reply\"> の中に、返事として渡す文字がない。", i + 1), false;
            p.to[p.links++] = (int8_t)t;
        }
        char to[kName] = "";
        if (js_str(js_get(page[i], "next"), to, sizeof to) < 0) continue;
        const int nx = find(to, strlen(to));
        if (nx < 0) return snprintf(why, n, "%d ページ目: next の「%s」というページがない（svg のあるページだけが行き先になる）。", i + 1, to), false;
        if (p.links) return snprintf(why, n, "%d ページ目: 押せる所のあるページは、押されるまで待つので、next を書かない。", i + 1), false;
        p.next = (int8_t)nx;
    }
    for (int i = 0; i < count; i++) {   // 待たずに進み続けて、count 歩のうちに、待つページか終わりに着く
        int j = i;
        for (int step = 0; step <= count && j < count && !plan->page[j].links; step++) j = slides_auto(*plan, j);
        if (j < count && !plan->page[j].links) return snprintf(why, n, "%d ページ目から next をたどると、押されるのを待たずに同じページを回り続ける。", i + 1), false;
    }
    return true;
}

static bool same(js_val a, js_val b) { return a.n == b.n && a.p && b.p && memcmp(a.p, b.p, a.n) == 0; }

int deck_fresh(js_val all, js_val heard, char mark, char *out, size_t cap) {
    size_t o = 0;
    int page = 0, first = 0;
    js_iter it = js_iter_begin(js_get(all, "pages"));
    for (js_val v; js_next(&it, nullptr, &v) && o + 4 < cap;) {
        if (!page_ready(v)) continue;
        page++;
        out[o++] = '\f', out[o++] = mark, out[o++] = (char)('A' + page - 1);
        char name[kName] = "";
        js_str(js_get(v, "name"), name, sizeof name);
        const js_val was = page_named(js_get(heard, "pages"), name, {nullptr, 0}), say = js_get(v, "say");
        if (same(say, js_get(was, "say")) && same(js_get(v, "svg"), js_get(was, "svg"))) continue;
        const int32_t n = js_str(say, out + o, cap - o);
        if (n <= 0) continue;
        for (char *c = out + o; *c; c++) if (*c == '\f') *c = ' ';   // 印と間違えない
        o += strlen(out + o);
        if (!first) first = page;
    }
    out[first ? o : 0] = '\0';
    return first;
}
