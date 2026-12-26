#include "muse_clip.h"
#include <stdio.h>
#include <string.h>

#define URL_HEAD "/api/gadget/identity/avatar?"

static bool end(muse_clip_t *c, const char *why) {
    c->why = why, c->stage = why ? MUSE_CLIP_FAILED : MUSE_CLIP_READY;
    return true;
}

// 返事の URL は、アバターのファイルを指すものだけを使う
static bool url(muse_clip_t *c, js_val v) {
    const int32_t n = js_str(v, c->url, sizeof c->url);
    if (n <= 0 || n >= (int32_t)sizeof c->url || strncmp(c->url, URL_HEAD, sizeof URL_HEAD - 1) != 0) return false;
    for (int32_t i = 0; i < n; i++)
        if (c->url[i] <= ' ' || c->url[i] >= 0x7f) return false;
    return true;
}

static const char *identity(muse_clip_t *c) {
    const js_val all = js_get(js_get(js_get(js_parse((const char *)c->file, c->len), "result"), "avatar"), "video_variants");
    if (js_type(all) != JS_OBJ) return "no clips";
    jw w;
    js_val key, v;
    char name[32];
    jw_init(&w, c->names, sizeof c->names), jw_arr(&w);
    for (js_iter it = js_iter_begin(all); js_next(&it, &key, &v);)
        if (js_type(v) == JS_OBJ && js_str(key, name, sizeof name) > 0) jw_str(&w, name);
    jw_arr_end(&w);
    if (jw_end(&w) < 0) strcpy(c->names, "[]");
    if (!c->kind[0]) return NULL;
    v = js_get(all, c->kind);
    if (!url(c, js_get(v, c->light ? "light" : "dark")) && !url(c, js_get(v, c->light ? "dark" : "light"))) return "no such clip";
    return NULL;
}

static bool ask(muse_clip_t *c, muse_control_t *m, uint32_t now) {
    const bool file = c->stage == MUSE_CLIP_FILE;
    size_t want = MUSE_CLIP_MAX - c->len;
    if (want > MUSE_CLIP_PIECE) want = MUSE_CLIP_PIECE;
    return muse_control_get(m, file ? c->url : "/api/gadget/identity", c->len, file ? want : 0, c->file + c->len, MUSE_CLIP_MAX - c->len, now);
}

bool muse_clip_step(muse_clip_t *c, muse_control_t *m, uint32_t now) {
    if (c->stage >= MUSE_CLIP_READY) return true;
    if (c->stage == MUSE_CLIP_WAIT) {
        if (m->link == MUSE_LINK_REGISTERED && m->get.state != MUSE_GET_BUSY && ask(c, m, now)) c->stage = MUSE_CLIP_IDENTITY;
        return false;
    }
    const muse_get_t *g = &m->get;
    if (g->state == MUSE_GET_BUSY) return false;
    c->status = g->status;
    if (g->state == MUSE_GET_FAILED) return end(c, g->why);
    if (g->state == MUSE_GET_DONE) {
        if (c->stage == MUSE_CLIP_IDENTITY) {
            if (g->status != 200) return end(c, "identity refused");
            c->len = g->len;
            const char *why = identity(c);
            c->len = 0;
            if (why || !c->kind[0]) return end(c, why);
            c->stage = MUSE_CLIP_FILE;
        } else {
            if (g->status != 206 && !(g->status == 200 && !c->len)) return end(c, "file refused");
            if (!c->len) memcpy(c->etag, g->etag, sizeof c->etag);
            else if (strcmp(c->etag, g->etag) != 0) return end(c, "file changed");   // 途中で絵が替わった
            c->len += g->len;
            if (g->status == 200 || (g->total && c->len == g->total)) return end(c, c->len ? NULL : "empty file");
            if (!g->len || !g->total || c->len > g->total) return end(c, "bad piece");
            if (c->len == MUSE_CLIP_MAX) return end(c, "file too large");
        }
        m->get.state = MUSE_GET_IDLE;   // 次を頼む。列に空きがなければ、次の回に
    }
    if (!ask(c, m, now) && m->link != MUSE_LINK_REGISTERED) return end(c, "link down");
    return false;
}
