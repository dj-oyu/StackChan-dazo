#include "apps/log.h"
#include <ctype.h>
#include <mutex>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Ring {
    char (*line)[kLogLine];
    uint32_t cap, n;
};
static Ring s_ring[2];   // 要点、全部
static std::mutex s_lock;

static bool in_key(char c) { return isalnum((unsigned char)c) || c == '_' || c == '-' || c == '+' || c == '/'; }

// 鍵の形をした並びを *** にする。数字と英字が混ざった 20 字以上か、決まった頭で始まるもの。
// cut は、行が長すぎて途中で切れているとき。最後の並びは、鍵の頭かもしれないので必ず伏せる
static void mask(char *s, bool cut) {
    char *out = s;
    while (*s) {
        if (!in_key(*s)) { *out++ = *s++; continue; }
        const char *from = s;
        bool digit = false, alpha = false;
        for (; in_key(*s); s++) {
            digit |= isdigit((unsigned char)*s) != 0;
            alpha |= isalpha((unsigned char)*s) != 0;
        }
        size_t n = (size_t)(s - from);
        bool known = strncmp(from, "sk-", 3) == 0 || strncmp(from, "tskey-", 6) == 0;
        if (!known && !(n >= 20 && digit && alpha) && !(cut && !*s)) {
            memmove(out, from, n);
            out += n;
            continue;
        }
        while (*s == '=') s++;   // Base64 の終わり
        for (size_t i = 0; i < 3 && i < n; i++) *out++ = '*';
    }
    *out = '\0';
}

// 先頭から n バイトまでに縮める。字の途中では切らない
static void trim(char *s, size_t n) {
    if (strlen(s) <= n) return;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    s[n] = '\0';
}

static void add(Ring &r, const char *line) { memcpy(r.line[r.n++ % r.cap], line, kLogLine); }

void log_init(char *mem) {
    std::lock_guard<std::mutex> hold(s_lock);
    s_ring[0] = {(char (*)[kLogLine])mem, kLogBrief, 0};
    s_ring[1] = {(char (*)[kLogLine])mem + kLogBrief, kLogAll, 0};
}

void log_vprintf(const char *fmt, va_list ap) {
    static char raw[3 * kLogLine + 4], line[kLogLine];   // raw は、最後の字が途中で切れてもよいように少し長い
    std::lock_guard<std::mutex> hold(s_lock);
    if (!s_ring[0].line) return;
    int len = vsnprintf(raw, sizeof raw, fmt, ap);
    if (len < 0) return;
    bool cut = len >= (int)sizeof raw;
    if (cut) trim(raw, 3 * kLogLine);
    char *s = raw;
    if (*s == '\x1b')   // 色
        while (*s && *s++ != 'm') {}
    s[strcspn(s, "\x1b\r\n")] = '\0';
    if (!*s) return;

    // 「I (123) tag: 文」なら、段階と、起動してからの時間を取り出す
    char level = 'I', *text = s, *end = s;
    bool note = false;
    unsigned long sec = 0;
    if (strchr("EWIDV", s[0]) && s[1] == ' ' && s[2] == '(') sec = strtoul(s + 3, &end, 10) / 1000;
    bool parsed = end != s && end[0] == ')' && end[1] == ' ';
    if (parsed) {
        level = s[0] == 'E' || s[0] == 'W' ? s[0] : 'I';
        text = end + 2;
        note = strncmp(text, LOG_NOTE ": ", sizeof(LOG_NOTE ": ") - 1) == 0;
        if (note) text += sizeof(LOG_NOTE ": ") - 1;
    }
    mask(text, cut);
    char when[24] = "";
    if (parsed && sec >= 3600) snprintf(when, sizeof when, "%lu:%02lu:%02lu ", sec / 3600, sec / 60 % 60, sec % 60);
    else if (parsed) snprintf(when, sizeof when, "%lu:%02lu ", sec / 60, sec % 60);
    trim(text, sizeof line - 2 - strlen(when));
    memset(line, 0, sizeof line);
    line[0] = level;
    strcat(line, when);
    strcat(line, text);
    add(s_ring[1], line);
    if (note || level != 'I') add(s_ring[0], line);
}

uint32_t log_count(bool all) {
    std::lock_guard<std::mutex> hold(s_lock);
    return s_ring[all].n;
}

bool log_get(bool all, uint32_t i, char out[kLogLine]) {
    std::lock_guard<std::mutex> hold(s_lock);
    const Ring &r = s_ring[all];
    if (i >= r.n || r.n - i > r.cap) return false;
    memcpy(out, r.line[i % r.cap], kLogLine);
    return true;
}
