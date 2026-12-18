// 押せるスライドの進み方（components/draw/slides.cpp）を、仕様 spec/slides.qnt のランダムなトレースで再生して確かめる。
//   引数は、run.sh が ITF のトレースを行に直したファイル:
//     trace / page <reply 0|1> <next> <行き先…> / <動き> <引数> <page> <phase> <replies>（動きは init sayDone pick reply flick）
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "slides.h"

static int failed;
#define CHECK(c) do { if (!(c)) { printf("NG %s:%d %s\n", __FILE__, __LINE__, #c); failed++; } } while (0)

static SlidePhase phase_of(const char *s) {
    return !strcmp(s, "Waiting") ? SLIDE_WAITING : !strcmp(s, "Ended") ? SLIDE_ENDED : !strcmp(s, "Replied") ? SLIDE_REPLIED : SLIDE_READING;
}

static int link_to(const Slides &d, int to) {   // 仕様の pick(t) を、行き先が t の <a> の番目に直す
    for (int k = 0; k < d.page[d.at].links; k++) if (d.page[d.at].to[k] == to) return k;
    return -1;
}

static void scenarios() {
    Slides d = {};   // 0 → 1（押せる: 2 か 3）、2 は next で 4 へ、3 → 4（返事）
    d.pages = 5;
    d.page[0] = {{}, 0, -1};
    d.page[1] = {{2, 3}, 2, -1};
    d.page[2] = {{}, 0, 4};
    d.page[3] = {{}, 0, -1};
    d.page[4] = {{kReply}, 1, -1};
    CHECK(slides_load(d) && d.at == 0 && d.phase == SLIDE_READING);
    int route[kSlideMax];
    CHECK(slides_route(d, 0, route) == 2 && route[0] == 0 && route[1] == 1);   // 押せるページで止まる
    CHECK(slides_route(d, 2, route) == 2 && route[0] == 2 && route[1] == 4);   // next で飛ぶ
    CHECK(slides_said(d) && d.at == 1 && slides_said(d) && d.phase == SLIDE_WAITING);
    CHECK(!slides_said(d) && !slides_pick(d, 2));
    CHECK(slides_pick(d, 0) && d.at == 2 && d.phase == SLIDE_READING);
    CHECK(slides_pick(d, 0) == false);   // 2 ページ目には <a> がない
    CHECK(slides_flick(d, -1) && d.at == 1 && slides_flick(d, 1) && d.at == 2);
    CHECK(slides_said(d) && d.at == 4 && slides_pick(d, 0) && d.phase == SLIDE_REPLIED && d.replies == 1);
    CHECK(!slides_flick(d, -1) && !slides_pick(d, 0));   // 返事を渡したら、手を離れる
    Slides loop = {};   // 0 → 1 → 0 と、待たずに回る
    loop.pages = 2, loop.page[0] = {{}, 0, 1}, loop.page[1] = {{}, 0, 0};
    CHECK(!slides_valid(loop) && !slides_load(loop));
    Slides bad = {};   // 押せるページの next / 行き先がない
    bad.pages = 2, bad.page[0] = {{1}, 1, 1}, bad.page[1] = {{}, 0, -1};
    CHECK(!slides_valid(bad));
    bad.page[0] = {{5}, 1, -1};
    CHECK(!slides_valid(bad));
    Slides end = {};   // 最後のページのあとも、フリックで戻れる
    end.pages = 2, end.page[0] = {{}, 0, -1}, end.page[1] = {{}, 0, -1};
    CHECK(slides_load(end) && slides_said(end) && slides_said(end) && end.phase == SLIDE_ENDED && slides_flick(end, -1) && end.at == 0);
}

static int replay(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return printf("NG トレースを開けない: %s\n", path), failed++, 0;
    char line[256];
    Slides d = {};
    int traces = 0, steps = 0, no = 0;
    while (fgets(line, sizeof line, f)) {
        no++;
        char act[16], ph[16];
        int arg, page, replies;
        if (!strncmp(line, "trace", 5)) { d = {}; traces++; continue; }
        if (!strncmp(line, "page ", 5)) {
            SlidePage &p = d.page[d.pages++];
            int reply, next, n = 0, at;
            sscanf(line + 5, "%d %d%n", &reply, &next, &at);
            p = {{}, 0, (int8_t)next};
            for (int t; sscanf(line + 5 + at, "%d%n", &t, &n) == 1; at += n) p.to[p.links++] = (int8_t)t;   // 行き先は小さい順
            if (reply) p.to[p.links++] = kReply;
            continue;
        }
        if (sscanf(line, "%15s %d %d %15s %d", act, &arg, &page, ph, &replies) != 5) continue;
        bool ok = !strcmp(act, "init") ? slides_load(d)
                : !strcmp(act, "sayDone") ? slides_said(d)
                : !strcmp(act, "pick") ? slides_pick(d, link_to(d, arg))
                : !strcmp(act, "reply") ? slides_pick(d, link_to(d, kReply))
                : !strcmp(act, "flick") ? slides_flick(d, arg) : false;
        steps++;
        if (!ok || d.at != page || d.phase != phase_of(ph) || d.replies != replies) {
            printf("NG %s:%d %s %d: 仕様は page %d %s replies %d、実装は %s page %d phase %d replies %d\n", path, no, act, arg, page, ph, replies, ok ? "動いて" : "断って", d.at, (int)d.phase, d.replies);
            failed++;
        }
    }
    fclose(f);
    printf("slides: トレース %d 本、%d 歩を再生\n", traces, steps);
    return steps;
}

int main(int argc, char **argv) {
    scenarios();
    if (argc > 1 && !replay(argv[1])) failed++;
    if (failed) return printf("slides: %d 件の NG\n", failed), 1;
    printf("slides: ok\n");
    return 0;
}
