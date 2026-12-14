// Telegram の JSON（tg_json.h）。返事は受けた場所のまま読み、本文は呼ぶ側の置き場に書く
#include "tg_json.h"

tg_updates_t tg_updates_begin(const char *buf, size_t len, js_iter *it) {
    js_val root = js_parse(buf, len);
    if (!root.p) return TG_BAD;
    if (js_type(js_get(root, "ok")) != JS_TRUE) return TG_NOT_OK;
    js_val result = js_get(root, "result");
    if (js_type(result) != JS_ARR) return TG_EMPTY;
    *it = js_iter_begin(result);
    return TG_LIST;
}

bool tg_updates_next(js_iter *it, tg_update_t *u) {
    js_val v;
    if (!js_next(it, NULL, &v)) return false;
    u->has_id = js_int(js_get(v, "update_id"), &u->update_id);
    js_val msg = js_get(v, "message");
    u->text = js_get(msg, "text");
    u->has_text = js_type(u->text) == JS_STR && js_int(js_get(js_get(msg, "chat"), "id"), &u->chat_id);
    return true;
}

int32_t tg_send_body(char *buf, size_t cap, int64_t chat_id, const char *text) {
    jw w;
    jw_init(&w, buf, cap);
    jw_obj(&w);
    jw_key(&w, "chat_id");
    jw_int(&w, chat_id);
    jw_key(&w, "text");
    jw_str(&w, text);
    jw_obj_end(&w);
    return jw_end(&w);
}
