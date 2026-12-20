#include "muse_control.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define REGISTER_WAIT_MS 30000u
#define GET_WAIT_MS 15000u
#define GET_STREAM 100
#define BEAT_MS (24u * 3600u * 1000u)

static void say(muse_control_t *m, const char *what, unsigned n) {
    char line[96];
    snprintf(line, sizeof line, "%s (%u)", what, n);
    if (m->log) m->log(line);
}

void muse_control_init(muse_control_t *m, mglc_t *carrier, const muse_identity_t *id, void (*log)(const char *line)) {
    memset(m, 0, sizeof *m);
    m->carrier = carrier, m->id = id, m->log = log;
}

// ---------- 送る ----------

static void begin(muse_control_t *m, jw *w) { jw_init(w, m->tx + 4, sizeof m->tx - 4); }

static bool commit(muse_control_t *m, jw *w) {
    const int32_t n = jw_end(w);
    if (n < 0) return false;
    mgc_le32((uint8_t *)m->tx, (uint32_t)n);
    m->tx_n = 4 + (size_t)n, m->tx_off = 0;
    return true;
}

static void pair(jw *w, const char *key, const char *value) {
    jw_key(w, key);
    jw_str(w, value);
}

static void object(jw *w, const char *key, const char *json) {
    jw_key(w, key);
    jw_raw(w, json ? json : "{}", json ? strlen(json) : 2);
}

static bool send_register(muse_control_t *m, uint32_t now) {
    const muse_identity_t *id = m->id;
    jw w;
    begin(m, &w);
    snprintf(m->reg_id, sizeof m->reg_id, "reg-%08x-%u", (unsigned)now, (unsigned)++m->seq);
    jw_obj(&w);
    pair(&w, "type", "req");
    pair(&w, "id", m->reg_id);
    pair(&w, "method", "link.register");
    jw_key(&w, "params"), jw_obj(&w);
    pair(&w, "node_id", id->node_id);
    pair(&w, "display_name", id->display_name);
    pair(&w, "platform", "esp32");
    pair(&w, "version", id->version);
    pair(&w, "device_family", "gadget");
    pair(&w, "model_id", id->model_id);
    jw_key(&w, "is_wakeup_supported"), jw_bool(&w, false);
    jw_key(&w, "metadata"), jw_obj(&w), pair(&w, "model_name", id->model_name), jw_obj_end(&w);
    jw_key(&w, "commands_v2"), jw_obj(&w);
    for (int i = 0; i < id->ncmds; i++) {
        const muse_cmd_t *c = &id->cmds[i];
        jw_key(&w, c->name), jw_obj(&w);
        pair(&w, "description", c->description);
        object(&w, "required", c->required);
        object(&w, "optional", c->optional);
        jw_obj_end(&w);
    }
    jw_obj_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    m->reg_waiting = true, m->reg_at = now;
    return commit(m, &w);
}

static void result(muse_control_t *m, const char *id, const muse_cmd_t *cmd, js_val params) {
    const char *error = cmd ? NULL : "unsupported command";
    jw w;
    if (!error) {
        begin(m, &w);
        jw_obj(&w);
        pair(&w, "method", "link.result");
        pair(&w, "id", id);
        jw_key(&w, "ok"), jw_bool(&w, true);
        jw_key(&w, "payload");
        error = cmd->run(params, &w);
        jw_obj_end(&w);
        if (!error && commit(m, &w)) return;
        if (!error) error = "result too large";
    }
    begin(m, &w);   // 途中まで書いた payload は捨てて、断りに書き直す
    jw_obj(&w);
    pair(&w, "method", "link.result");
    pair(&w, "id", id);
    jw_key(&w, "ok"), jw_bool(&w, false);
    pair(&w, "error", error);
    jw_obj_end(&w);
    commit(m, &w);
}

// 送りかけを、列の空きの分だけ積む。積み終えたら true
static bool flush(muse_control_t *m) {
    while (m->tx_off < m->tx_n) {
        size_t n = m->tx_n - m->tx_off;
        if (n > MUSE_CHUNK_MAX) n = MUSE_CHUNK_MAX;
        if (mglc_room(m->carrier) < n + MGC_WIRE_CHUNK_OVERHEAD) return false;
        const size_t len = mgc_wire_chunk(m->out, sizeof m->out, MGC_SERVICE_GADGET, MGC_CTRL_STREAM, (const uint8_t *)m->tx + m->tx_off, n, false);
        if (!len || !mglc_send(m->carrier, m->sid, m->out, len)) return false;
        m->tx_off += n;
    }
    m->tx_n = m->tx_off = 0;
    return true;
}

// ---------- 受ける ----------

static void invoke(muse_control_t *m, js_val msg) {
    char id[MUSE_ID_MAX + 1], name[64];
    const int32_t n = js_str(js_get(msg, "id"), id, sizeof id);
    if (n <= 0 || n > MUSE_ID_MAX) return say(m, "ID のない命令、または ID が長すぎる命令を捨てた", n < 0 ? 0 : (unsigned)n);
    const int32_t len = js_str(js_get(msg, "command"), name, sizeof name);
    const muse_cmd_t *cmd = NULL;
    for (int i = 0; len > 0 && len < (int32_t)sizeof name && i < m->id->ncmds; i++)
        if (strcmp(m->id->cmds[i].name, name) == 0) cmd = &m->id->cmds[i];
    m->invokes++;
    say(m, cmd ? cmd->name : "知らない命令", (unsigned)m->invokes);
    js_val params = js_get(msg, "params");
    if (js_type(params) != JS_OBJ) params = (js_val){0};
    result(m, id, cmd, params);
}

static void record(muse_control_t *m, const char *json, size_t n, uint32_t now) {
    const js_val msg = js_parse(json, n);
    if (js_type(msg) != JS_OBJ) return say(m, "JSON のオブジェクトでないものを捨てた", (unsigned)n);
    if (m->reg_waiting && js_str_eq(js_get(msg, "id"), m->reg_id)) {
        const js_type_t err = js_type(js_get(msg, "error"));
        const bool ok = (err == JS_NONE || err == JS_NULL || err == JS_FALSE) && js_str_eq(js_get(msg, "type"), "res") &&
                        js_str_eq(js_get(js_get(msg, "result"), "status"), "registered");
        m->reg_waiting = false, m->link = ok ? MUSE_LINK_REGISTERED : MUSE_LINK_REFUSED;
        m->beat = ok, m->beat_at = now;
        say(m, ok ? "Muse に登録できた" : "Muse に登録を断られた", (unsigned)n);
    } else if (js_str_eq(js_get(msg, "method"), "link.invoke")) {
        invoke(m, msg);
    } else if (js_str_eq(js_get(msg, "type"), "event") && (js_str_eq(js_get(msg, "event"), "node.unpaired") || js_str_eq(js_get(msg, "event"), "link.unpaired"))) {
        m->link = MUSE_LINK_UNPAIRED;
        say(m, "Muse の側でペアリングが解かれた", (unsigned)n);
        mglc_end(m->carrier, m->sid);
    } else {
        say(m, "使わない知らせ", (unsigned)n);
    }
}

// たまっている中から 1 件（長さ 4 バイト + JSON。長さ 0 は生きている合図）。なければ false
static bool next_record(muse_control_t *m, uint32_t now) {
    char *in = m->in + 16;
    size_t used = m->skip < m->in_n ? m->skip : m->in_n;
    m->skip -= used;
    bool got = used > 0;
    if (!got && m->in_n >= 4) {
        const uint8_t *h = (const uint8_t *)in;
        const uint32_t len = h[0] | (uint32_t)h[1] << 8 | (uint32_t)h[2] << 16 | (uint32_t)h[3] << 24;
        if (len > MUSE_RECORD_MAX) {
            say(m, "長すぎる 1 件を読み飛ばす", (unsigned)len);
            m->skip = len, used = 4, got = true;
        } else if (m->in_n - 4 >= len) {
            if (len) record(m, in + 4, len, now);
            used = 4 + len, got = true;
        }
    }
    memmove(in, in + used, m->in_n - used);
    m->in_n -= used;
    return got;
}

// ---------- 読む（GET） ----------

static void get_end(muse_control_t *m, const char *why) {
    m->get.why = why, m->get.state = why ? MUSE_GET_FAILED : MUSE_GET_DONE;
}

// 途中でやめる。VM にも、もう送らなくてよいと伝える（伝えられなくても、届いた分は捨てる）
static void get_cancel(muse_control_t *m, const char *why) {
    const size_t n = mgc_wire_reset(m->out, sizeof m->out, MGC_SERVICE_GADGET, m->get.stream, MGC_RESET_CANCELLED, NULL);
    if (n) mglc_send(m->carrier, m->sid, m->out, n);
    get_end(m, why);
}

static bool named(const mgc_hdr_t *h, const char *name) { return h->key_len == strlen(name) && strncasecmp(h->key, name, h->key_len) == 0; }

static void get_take(muse_control_t *m, const mgc_frame_t *f, uint32_t now) {
    muse_get_t *g = &m->get;
    g->at = now;
    if (f->kind == MGC_FRAME_RESET) return get_end(m, "reset by VM");
    if (f->kind == MGC_FRAME_RESPONSE) {
        g->status = (int)f->status;
        for (int i = 0; i < f->nh; i++) {
            char v[96];
            const mgc_hdr_t *h = &f->hdrs[i];
            if (!h->value_len || h->value_len >= sizeof v) continue;
            memcpy(v, h->value, h->value_len), v[h->value_len] = '\0';
            const char *slash = strchr(v, '/');
            if (named(h, "etag")) strcpy(g->etag, v);
            else if (named(h, "content-range") && slash) g->total = strtoul(slash + 1, NULL, 10);
        }
    }
    if (f->len > g->cap - g->len) return get_cancel(m, "reply too large");
    if (f->len) memcpy(g->buf + g->len, f->data, f->len), g->len += f->len;
    if (f->end) get_end(m, g->status ? NULL : "no status");
}

bool muse_control_get(muse_control_t *m, const char *path, size_t offset, size_t want, uint8_t *buf, size_t cap, uint32_t now) {
    if (m->link != MUSE_LINK_REGISTERED || m->get.state == MUSE_GET_BUSY) return false;
    char range[48];
    snprintf(range, sizeof range, "bytes=%u-%u", (unsigned)offset, (unsigned)(offset + want - 1));
    const char *const hdrs[] = {"Range", range};
    const int64_t stream = m->get.stream + 1;   // 同じセッションで、番号を使い回さない
    const size_t n = mgc_wire_request(m->out, sizeof m->out, MGC_SERVICE_GADGET, stream, "GET", path, hdrs, want ? 1 : 0, NULL, 0, true);
    if (!n || !mglc_send(m->carrier, m->sid, m->out, n)) return false;
    m->get = (muse_get_t){.state = MUSE_GET_BUSY, .buf = buf, .cap = cap, .stream = stream, .at = now};
    return true;
}

// 届いた 1 通を、たまっているところに足す。続けられなければ false
static bool take(muse_control_t *m, size_t n, uint32_t now) {
    mgc_frame_t f;
    const bool bad = mgc_wire_parse(m->msg, n, &f) || f.kind == MGC_FRAME_OTHER;
    if (!bad && m->get.state == MUSE_GET_BUSY && f.stream == m->get.stream) {
        get_take(m, &f, now);
        return true;
    }
    if (!bad && f.stream > GET_STREAM && f.stream <= m->get.stream) return true;   // やめたものの続き
    if (bad || f.stream != MGC_CTRL_STREAM) {
        say(m, "使わないフレーム", (unsigned)n);
        return true;
    }
    if (f.kind == MGC_FRAME_RESET || (f.kind == MGC_FRAME_RESPONSE && f.status != 200)) {
        say(m, "VM が命令の口を閉じた", f.kind == MGC_FRAME_RESPONSE ? (unsigned)f.status : 0);
        return false;
    }
    if (f.len) memcpy(m->in + 16 + m->in_n, f.data, f.len), m->in_n += f.len;
    return !f.end;
}

static bool open_session(muse_control_t *m, uint32_t now) {
    m->in_n = m->skip = m->tx_n = m->tx_off = 0;
    m->reg_waiting = m->beat = false;
    const size_t n = mgc_wire_request(m->out, sizeof m->out, MGC_SERVICE_GADGET, MGC_CTRL_STREAM, "POST", "/api/gadget/control", NULL, 0, NULL, 0, false);
    m->link = MUSE_LINK_OPEN;
    return n && mglc_send(m->carrier, m->sid, m->out, n) && send_register(m, now);
}

void muse_control_step(muse_control_t *m, uint32_t now) {
    if (m->link == MUSE_LINK_UNPAIRED) return;
    const uint32_t sid = mglc_session_id(m->carrier, 0);
    if (sid != m->sid) {
        m->sid = sid;
        m->link = MUSE_LINK_DOWN;
        if (m->get.state == MUSE_GET_BUSY) get_end(m, "link down");
        m->get.stream = GET_STREAM;
        if (sid && !open_session(m, now)) {
            say(m, "命令の口を開けない", 0);
            mglc_end(m->carrier, sid);
            return;
        }
    }
    if (!sid) return;
    if (m->reg_waiting && now - m->reg_at >= REGISTER_WAIT_MS) {
        m->reg_waiting = false, m->link = MUSE_LINK_REFUSED;
        say(m, "登録の返事が来ない", REGISTER_WAIT_MS / 1000);
    }
    if (m->get.state == MUSE_GET_BUSY && now - m->get.at >= GET_WAIT_MS) get_cancel(m, "no reply");
    if (m->link == MUSE_LINK_REGISTERED && now - m->beat_at >= BEAT_MS) m->beat = true, m->beat_at = now;
    // 送りかけがあるうちは、次の 1 件を読まない。命令 1 つに返事は 1 つで、返事の置き場も 1 つ
    while (flush(m) && m->link != MUSE_LINK_UNPAIRED) {
        if (m->beat) {
            jw w;
            m->beat = false;
            begin(m, &w), jw_obj(&w), pair(&w, "method", "link.heartbeat"), jw_obj_end(&w), commit(m, &w);
            continue;
        }
        if (next_record(m, now)) continue;
        if (!mglc_next_len(m->carrier, sid)) return;
        const size_t n = mglc_take(m->carrier, sid, m->msg, sizeof m->msg);
        if (n && !take(m, n, now)) {
            mglc_end(m->carrier, sid);
            return;
        }
    }
}
