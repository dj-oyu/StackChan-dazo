#include "pages.h"
#include <math.h>

static constexpr float kPage = 5;   // ページを 1 枚増やす損

static float tall(const Piece *p, int from, int to, int fit) { return p[to - 1].end[fit] - p[from].at[fit] + p[from].again[fit]; }   // from から to の前まで

static float page_cost(const Piece *p, int from, int to, int n, float height) {
    const float h = tall(p, from, to, 1), loose = fmaxf(0, height - tall(p, from, to, 2)) / height, blank = fmaxf(0, height - tall(p, from, to, 3)) / height, tight = fmaxf(0, h - height) / height;
    return kPage + (to == n ? 0.3f : 1) * (30 * blank + 120 * blank * blank + 25 * loose * loose) + 60 * tight + (to < n ? p[to].cost : 0);   // 最後のページは、空いていてもよい
}

float plan_pages(const Piece *p, int n, float height, int bytes, int pictures, PlanWork &w, PageFit *page, int most, int *pages) {
    w.best[n] = 0;
    for (int i = n - 1; i >= 0; i--) {   // 後ろから: i から始めるときの、いちばん小さい損
        w.best[i] = INFINITY, w.next[i] = i + 1;
        int size = 0, windows = 0;
        for (int j = i + 1; j <= n; j++) {
            size += p[j - 1].bytes, windows += p[j - 1].picture;
            const float over = tall(p, i, j, 0) - height;
            const bool fits = over <= 0 && size <= bytes && windows <= pictures;
            if (!fits && j > i + 1) break;
            const float cost = w.best[j] + page_cost(p, i, j, n, height) + (over > 0 ? kNever * 10 : 0);   // 1 つでも入らないかたまり
            if (cost < w.best[i]) w.best[i] = cost, w.next[i] = j;
        }
    }
    *pages = 0;
    for (int i = 0; i < n; i = w.next[i]) {
        const int k = (*pages)++, j = w.next[i];
        if (k >= most) continue;
        float t = -1;   // ちょうどページの下まで届く詰め具合
        for (int f = 1; f < kFits; f++) {
            const float low = tall(p, i, j, f - 1), high = tall(p, i, j, f);
            if (height > low) t = f - 2 + fminf(1, (height - low) / fmaxf(high - low, 1));
        }
        page[k] = {i, tall(p, i, j, kFits - 1) < height * 0.7f ? fminf(t, 0.5f) : t};   // 中身が少なすぎるページは、引き伸ばさない
    }
    return w.best[0];
}
