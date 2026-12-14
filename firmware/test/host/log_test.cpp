// ログ画面の行をためる処理（agent/main/apps/log.cpp）のテスト。使う鍵はどれも作り物
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "apps/log.h"

static int s_failed;
#define CHECK(c) \
    do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); s_failed++; } } while (0)

static char s_mem[kLogMem];
static std::string last(bool all) {
    char s[kLogLine] = "";
    return log_count(all) && log_get(all, log_count(all) - 1, s) ? s : "";
}
static void put(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
}

int main() {
    put("I (1) sc: まだ用意していない\n");   // 用意する前でも落ちない
    log_init(s_mem);
    CHECK(log_count(false) == 0 && log_count(true) == 0);

    // 要点には、自分で選んだ行（sc）と、警告・エラーだけが入る。先頭の 1 字は段階
    put("I (%d) %s: %s\n", 16325, "sc", "Claude に送った");
    CHECK(last(false) == "I0:16 Claude に送った" && last(true) == last(false));
    put("\x1b[0;32mI (3725000) wifi: connected\x1b[0m\n");
    CHECK(last(true) == "I1:02:05 wifi: connected" && log_count(false) == 1);
    put("\x1b[0;31mE (500) esp-tls: failed\x1b[0m\n");
    CHECK(last(false) == "E0:00 esp-tls: failed");
    put("W (61000) brain: 遅い\r\n");
    CHECK(last(false) == "W1:01 brain: 遅い");
    put("wifi:state: run\n");   // 決まった形でない行は、全部のほうだけ
    CHECK(last(true) == "Iwifi:state: run" && log_count(false) == 3);
    put("\n");
    CHECK(log_count(true) == 5);

    // 鍵の形をした並びは伏せる。どの種類でも、行のどこにあっても
    const char *keys[] = {"sk-ant-api03-AbCdEf0123456789_xyzXYZ-0123456789", "sk-ant-short", "tskey-auth-kABC1", "tskey-x",
                          "AAFakeFake0123456789fakefakefake_-x", "0123456789abcdef0123456789abcdef",
                          "q83vEjRWeJCrze8SNFZ4kKvN7xI0VniQq83vEjRWeJA="};
    for (const char *k : keys) {
        put("E (1) x: key=%s end\n", k);
        CHECK(last(false) == "E0:00 x: key=*** end");
        put("%s\n", k);
        CHECK(last(true) == "I***");
    }
    put("E (1) x: https://api.telegram.org/bot123456789:AAFakeFake0123456789fakefakefake_-x/getMe\n");
    CHECK(last(false).find("AAFake") == std::string::npos && last(false).find("fakefake") == std::string::npos);
    // 伏せなくてよいもの
    put("E (1) x: ESP_ERR_HTTP_FETCH_HEADER 192.168.0.10 api.anthropic.com 2026-10-21\n");
    CHECK(last(false) == "E0:00 x: ESP_ERR_HTTP_FETCH_HEADER 192.168.0.10 api.anthropic.com 2026-10-21");

    // 長い行は、字の途中で切らない。切った所に鍵の頭が残らない
    std::string dots(kLogLine * 3, '.');
    for (int pad = 0; pad < 2 * kLogLine; pad++) {
        put("E (1) x: %.*s%s\n", pad, dots.c_str(), keys[0]);
        CHECK(last(false).find("sk-") == std::string::npos && last(false).find("AbCd") == std::string::npos);
        CHECK((int)last(false).size() < kLogLine);
    }
    // 伏せて短くなったので、切れた所が見える行でも同じ
    std::string run = "x0x0x0x0x0x0x0x0x0x0x0x0";
    while (run.size() < 4 * kLogLine) run += run;
    for (int n = 3 * kLogLine - 80; n < 3 * kLogLine + 10; n++) {
        put("E (1) x: %.*s %s\n", n, run.c_str(), "AbCdFakeFake0123456789fakefakefake");
        CHECK(last(false).find("Ab") == std::string::npos && last(false).find("x0") == std::string::npos);
    }
    std::string kana;
    for (int i = 0; i < kLogLine; i++) kana += "あ";
    for (int pad = 0; pad < 3; pad++) {
        put("E (1) x: %.*s%s\n", pad, "..", kana.c_str());
        std::string s = last(false);
        CHECK(s.size() >= 3 && s.compare(s.size() - 3, 3, "あ") == 0);
    }

    // 古い行から消える。細かい行がいくら来ても、要点は残る
    uint32_t brief = log_count(false);
    std::string keep = last(false);
    for (int i = 0; i < 5000; i++) put("I (1) noise: %d\n", i);
    CHECK(log_count(false) == brief && last(false) == keep);
    CHECK(last(true) == "I0:00 noise: 4999");
    char s[kLogLine];
    uint32_t end = log_count(true);
    CHECK(!log_get(true, end, s) && !log_get(true, 0, s));
    CHECK(log_get(true, end - kLogAll, s) && !log_get(true, end - kLogAll - 1, s));

    printf(s_failed ? "log: %d 件失敗\n" : "log: ok\n", s_failed);
    return s_failed ? 1 : 0;
}
