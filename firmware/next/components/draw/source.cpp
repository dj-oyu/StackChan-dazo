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
        if (strcmp(key, "moves") == 0 && js_type(js_get(but, "svg")) != JS_NONE) continue;   // 動きの表は、前の絵のもの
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

static bool same(js_val a, js_val b) { return a.n == b.n && a.p && b.p && memcmp(a.p, b.p, a.n) == 0; }

int deck_fresh(js_val all, js_val heard, char mark, char *out, size_t cap) {
    size_t o = 0;
    int page = 0, first = 0;
    js_iter it = js_iter_begin(js_get(all, "pages"));
    for (js_val v; js_next(&it, nullptr, &v) && o + 3 < cap;) {
        if (!page_ready(v)) continue;
        page++;
        out[o++] = '\f', out[o++] = mark;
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
