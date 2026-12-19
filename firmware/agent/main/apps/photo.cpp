#include "apps/photo.h"
#include "apps/text.h"
#include <string.h>
#include <stdlib.h>

namespace {
uint16_t *frame;
char *draft;
bool review, failed;

void label(const Band &b, int x, int y, int w, const char *text) {
    draw_text(b, x + (w - text_width(text)) / 2, y, w, rgb565(0xffffff), text);
}
}

bool photo_review() { return review; }
void photo_clear() {
    free(frame);
    free(draft);
    frame = nullptr;
    draft = nullptr;
    review = failed = false;
}
char *photo_take() {
    if (review) return nullptr;
    char *owned = draft;
    draft = nullptr;
    photo_clear();
    return owned;
}

void photo_action(PhotoTap::Action action, char *(*capture)(uint16_t **)) {
    if (action == PhotoTap::Open) {
        if (!draft) draft = capture(&frame);
        review = draft != nullptr;
        failed = !review;
    } else if (action == PhotoTap::Discard) photo_clear();
    else if (action == PhotoTap::Keep) review = false;
}

bool photo_draw(const Band &b) {
    if (!review) {
        fill_rect(b, 0, -40, 260, 40, rgb565(failed ? 0x963b30 : draft ? 0x106552 : 0x244776));
        label(b, 0, -33, 260, failed ? "撮影失敗・再試行" : draft ? "写真１枚・確認／外す" : "＋ 写真を撮る");
        return false;
    }
    label(b, 0, -28, 320, "確定で文と写真をClaudeへ");
    for (int r = 0; r < b.prows; ++r) {
        int y = b.py0 + r - 96;
        if (y < 0 || y >= 240) continue;
        auto *dst = b.px + r * kPanelW + 80;
        memcpy(dst, frame + y * 320, 320 * sizeof *dst);
    }
    fill_rect(b, 0, 200, 160, 40, rgb565(0x353f52));
    fill_rect(b, 160, 200, 160, 40, rgb565(0x106552));
    label(b, 0, 225, 160, "破棄");
    label(b, 160, 225, 160, "添付");
    return true;
}
