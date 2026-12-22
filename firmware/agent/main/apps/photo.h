#pragma once
#include <stdint.h>

// x は画面座標、py は液晶の行。キーボードより上の余白を使う。
struct PhotoTap {
    enum Action { Pass, Block, Open, Discard, Keep };
    Action action = Pass;
    bool held = false;
    Action update(bool down, bool ask, bool review, int x, int py) {
        Action hit = !ask ? Pass : review ? (py < 360 ? Block : x < 160 ? Discard : Keep)
                                          : py < 60 && x < 260 ? Open : Pass;
        if (down) {
            if (!held) action = hit;
            else if (action != Pass && hit != action) action = Block;
            held = true;
            return action == Pass ? Pass : Block;
        }
        if (!held) return Pass;
        held = false;
        return !ask && action != Pass ? Block : action;
    }
};

struct Band;
bool photo_draw(const Band &b);
void photo_action(PhotoTap::Action action, char *(*capture)(uint16_t **));
bool photo_review();
char *photo_take();
void photo_clear();
