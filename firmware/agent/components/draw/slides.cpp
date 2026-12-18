#include "slides.h"

static bool touchable(const SlidePage &p) { return p.links > 0; }
static bool in_deck(const Slides &d, int i) { return i >= 0 && i < d.pages; }

int slides_auto(const Slides &d, int i) { return d.page[i].next >= 0 ? d.page[i].next : i + 1; }

bool slides_valid(const Slides &d) {
    if (d.pages <= 0 || d.pages > kSlideMax) return false;
    for (int i = 0; i < d.pages; i++) {
        const SlidePage &p = d.page[i];
        if (p.links > kLinkMax || (p.next != -1 && !in_deck(d, p.next)) || (touchable(p) && p.next >= 0)) return false;
        for (int k = 0; k < p.links; k++) if (p.to[k] != kReply && !in_deck(d, p.to[k])) return false;
        int j = i;   // settles: pages 歩のうちに、待つページか終わりに着く
        for (int step = 0; step < d.pages && j < d.pages && !touchable(d.page[j]); step++) j = slides_auto(d, j);
        if (j < d.pages && !touchable(d.page[j])) return false;
    }
    return true;
}

static void read_at(Slides &d, int i) { d.at = i, d.phase = SLIDE_READING; }
static bool live(const Slides &d) { return d.phase == SLIDE_READING || d.phase == SLIDE_WAITING; }

bool slides_load(Slides &d) {
    if (!slides_valid(d)) return false;
    d.replies = 0;
    read_at(d, 0);
    return true;
}

bool slides_said(Slides &d) {
    if (d.phase != SLIDE_READING) return false;
    const int n = slides_auto(d, d.at);
    if (touchable(d.page[d.at])) d.phase = SLIDE_WAITING;
    else if (n >= d.pages) d.phase = SLIDE_ENDED;
    else read_at(d, n);
    return true;
}

bool slides_pick(Slides &d, int link) {
    if (!live(d) || link < 0 || link >= d.page[d.at].links) return false;
    const int to = d.page[d.at].to[link];
    if (to == kReply) d.phase = SLIDE_REPLIED, d.replies++;
    else read_at(d, to);
    return true;
}

bool slides_flick(Slides &d, int dir) {
    if (d.phase == SLIDE_REPLIED || (dir != -1 && dir != 1) || !in_deck(d, d.at + dir)) return false;
    read_at(d, d.at + dir);
    return true;
}

int slides_route(const Slides &d, int from, int *route) {
    int n = 0;
    for (int i = from; in_deck(d, i) && n < d.pages; i = slides_auto(d, i)) {
        route[n++] = i;
        if (touchable(d.page[i])) break;
    }
    return n;
}
