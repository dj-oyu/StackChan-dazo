// にせの cJSON の中身（決まりは cJSON.h の頭）。読むのも書くのも jscan
#include "cJSON.h"
#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jscan.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#define ROOT 1024   // 根の印。type の上のビットに置く（本物の cJSON_IsReference 256・cJSON_StringIsConst 512 の隣）

EXT_RAM_BSS_ATTR static _Alignas(16) char s_arena[ZC_CJSON_ARENA];
static size_t s_used;
static int s_roots;

static void *take(size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (n > sizeof s_arena - s_used) return NULL;
    void *p = s_arena + s_used;
    s_used += n;
    return memset(p, 0, n);
}

static cJSON *node(int type) {
    cJSON *c = take(sizeof *c);
    if (c) c->type = type;
    return c;
}

static cJSON *root(cJSON *c) {
    if (c) {
        c->type |= ROOT;
        s_roots++;
    }
    return c;
}

static char *copy(const char *s) {
    char *d = take(strlen(s) + 1);
    return d ? strcpy(d, s) : NULL;
}

static void set_num(cJSON *c, double d) {   // 本物の parse_number・cJSON_CreateNumber と同じ止め方
    c->valuedouble = d;
    c->valueint = d >= INT_MAX ? INT_MAX : d <= (double)INT_MIN ? INT_MIN : (int)d;
}

static void append(cJSON *parent, cJSON *item) {
    cJSON *first = parent->child;
    if (!first) first = parent->child = item;
    else first->prev->next = item, item->prev = first->prev;
    first->prev = item;
}

// 本文の文字列 v の中身（エスケープを直したもの）を、置き場に写す。中身は元より長くならない
static char *text(js_val v) {
    char *s = take(v.n);
    if (s) js_str(v, s, v.n);
    return s;
}

// 本文の値 v から節を 1 つ作る。配列とオブジェクトは範囲だけ覚える
static cJSON *from_val(js_val v) {
    static const int TYPE[] = {[JS_NULL] = cJSON_NULL, [JS_FALSE] = cJSON_False, [JS_TRUE] = cJSON_True, [JS_NUM] = cJSON_Number,
                               [JS_STR] = cJSON_String, [JS_ARR] = cJSON_Array, [JS_OBJ] = cJSON_Object};
    js_type_t t = js_type(v);
    cJSON *c = t == JS_NONE ? NULL : node(TYPE[t]);
    if (!c) return NULL;
    if (t == JS_TRUE) c->valueint = 1;
    if (t == JS_STR && !(c->valuestring = text(v))) return NULL;
    if (t == JS_ARR || t == JS_OBJ) c->src = v.p, c->src_n = v.n;
    if (t == JS_NUM) {   // strtod には終わりの 0 が要るので、いったん置き場に写す（すぐ戻す）
        size_t mark = s_used;
        char *s = take(v.n + 1);
        if (!s) return NULL;
        memcpy(s, v.p, v.n);
        set_num(c, strtod(s, NULL));
        s_used = mark;
    }
    return c;
}

// 範囲だけ覚えている節の子を、全部作る（書き出すときと、子を足すとき）。置き場が足りなければ false
static bool expand(cJSON *c) {
    if (!c->src) return true;
    js_iter it = js_iter_begin((js_val){c->src, c->src_n});
    js_val k, v;
    while (js_next(&it, &k, &v)) {
        cJSON *e = from_val(v);
        if (!e || (k.p && !(e->string = text(k)))) {
            c->child = NULL;
            return false;
        }
        append(c, e);
    }
    c->src = NULL;
    return true;
}

static bool same(const char *name, const char *s, size_t n) {   // 本物の case_insensitive_strcmp と同じ比べ方
    for (size_t i = 0; i < n; i++)
        if (!name[i] || tolower((unsigned char)name[i]) != tolower((unsigned char)s[i])) return false;
    return !name[n];
}

static void print(jw *w, const cJSON *c) {
    int t = c->type & 0xFF;
    if (t == cJSON_NULL) jw_raw(w, "null", 4);
    else if (t == cJSON_False || t == cJSON_True) jw_bool(w, t == cJSON_True);
    else if (t == cJSON_String) jw_str(w, c->valuestring ? c->valuestring : "");
    else if (t == cJSON_Number) {   // 本物の print_number と同じ: 整数ならそのまま、ほかは 15 桁、戻らなければ 17 桁
        double d = c->valuedouble;
        char s[32];
        if (isnan(d) || isinf(d)) jw_raw(w, "null", 4);
        else if (d == (double)c->valueint) jw_int(w, c->valueint);
        else {
            int n = snprintf(s, sizeof s, "%1.15g", d);
            double back = strtod(s, NULL);
            if (fabs(back - d) > fmax(fabs(back), fabs(d)) * DBL_EPSILON) n = snprintf(s, sizeof s, "%1.17g", d);
            jw_raw(w, s, (size_t)n);
        }
    } else if ((t == cJSON_Array || t == cJSON_Object) && expand((cJSON *)c)) {
        t == cJSON_Object ? jw_obj(w) : jw_arr(w);
        for (const cJSON *e = c->child; e; e = e->next) {
            if (t == cJSON_Object) jw_key(w, e->string ? e->string : "");
            print(w, e);
        }
        t == cJSON_Object ? jw_obj_end(w) : jw_arr_end(w);
    } else w->err = true;   // 種類の分からない節（本物も書けない）か、置き場が足りない
}

cJSON *cJSON_ParseWithLength(const char *value, size_t buffer_length) {
    return value ? root(from_val(js_parse(value, buffer_length))) : NULL;
}

void cJSON_Delete(cJSON *item) {
    if (!item || !(item->type & ROOT)) return;
    item->type &= ~ROOT;
    if (--s_roots == 0) s_used = 0;
}

cJSON *cJSON_GetObjectItem(const cJSON *object, const char *string) {
    if (!object || !string) return NULL;
    if (!object->src) {   // 自分で作った木か、子を作り終えた節
        for (cJSON *e = object->child; e; e = e->next)
            if (e->string && same(string, e->string, strlen(e->string))) return e;
        return NULL;
    }
    if ((object->type & 0xFF) != cJSON_Object) return NULL;
    js_iter it = js_iter_begin((js_val){object->src, object->src_n});
    js_val k, v;
    while (js_next(&it, &k, &v)) {
        size_t mark = s_used, n;
        const char *s;
        if (!js_str_view(k, &s, &n)) {   // エスケープのある名前は、直してから比べる（置き場はすぐ戻す）
            if (!(s = text(k))) return NULL;
            n = strlen(s);
        }
        bool hit = same(string, s, n);
        s_used = mark;
        if (hit) return from_val(v);
    }
    return NULL;
}

cJSON_bool cJSON_IsString(const cJSON *item) { return item && (item->type & 0xFF) == cJSON_String; }
cJSON_bool cJSON_IsNumber(const cJSON *item) { return item && (item->type & 0xFF) == cJSON_Number; }
cJSON *cJSON_CreateObject(void) { return root(node(cJSON_Object)); }
cJSON *cJSON_CreateArray(void) { return root(node(cJSON_Array)); }

static cJSON *add(cJSON *object, const char *name, cJSON *item) {
    if (!object || !name || !item || !expand(object) || !(item->string = copy(name))) return NULL;
    append(object, item);
    return item;
}

cJSON *cJSON_AddStringToObject(cJSON *object, const char *name, const char *string) {
    cJSON *c = string ? node(cJSON_String) : NULL;
    if (c && !(c->valuestring = copy(string))) c = NULL;
    return add(object, name, c);
}

cJSON *cJSON_AddNumberToObject(cJSON *object, const char *name, double number) {
    cJSON *c = node(cJSON_Number);
    if (c) set_num(c, number);
    return add(object, name, c);
}

cJSON *cJSON_AddBoolToObject(cJSON *object, const char *name, cJSON_bool boolean) {
    return add(object, name, node(boolean ? cJSON_True : cJSON_False));
}

cJSON_bool cJSON_AddItemToArray(cJSON *array, cJSON *item) {
    if (!item || !array || array == item || !expand(array)) return false;
    if (item->type & ROOT) {   // 付けた節は、根でなくなる
        item->type &= ~ROOT;
        s_roots--;
    }
    append(array, item);
    return true;
}

char *cJSON_PrintUnformatted(const cJSON *item) {
    if (!item) return NULL;
    jw w;
    jw_init(&w, NULL, 0);   // 1 回目は長さだけ数える
    print(&w, item);
    int32_t n = jw_end(&w);
    char *out = n < 0 ? NULL : take((size_t)n + 1);
    if (!out) return NULL;
    jw_init(&w, out, (size_t)n + 1);
    print(&w, item);
    return jw_end(&w) == n ? out : NULL;
}

void cJSON_free(void *object) { (void)object; }
