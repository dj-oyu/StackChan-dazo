#pragma once
#include "jscan.h"
#include <string.h>

// USB に渡す最後のキュー。1つでもおかしければ変更しない。
struct Setlist {
    int mood = 0, energy = 2;
    char title[49] = "GROOVE";
    bool active() const { return mood != 4; }
    bool update(js_val obj) {
        if (js_type(obj) != JS_OBJ) return false;
        Setlist v = *this;
        js_iter it = js_iter_begin(obj);
        js_val k, a;
        unsigned seen = 0;
        while (js_next(&it, &k, &a)) {
            unsigned bit = js_str_eq(k,"mood") ? 1 : js_str_eq(k,"energy") ? 2 : js_str_eq(k,"text") ? 4 : 0;
            if (!bit || (seen & bit)) return false;
            seen |= bit;
            if (bit == 1) {
                const char *names[] = {"funk","chill","pop","dream","stop"};
                int i = 0;
                while (i < 5 && !js_str_eq(a,names[i])) ++i;
                if (i == 5) return false;
                v.mood = i;
            } else if (bit == 2) {
                int64_t n;
                if (!js_int(a,&n) || n < 1 || n > 3) return false;
                v.energy = (int)n;
            } else {
                int n = js_str(a,v.title,sizeof v.title);
                if (n < 1 || n >= (int)sizeof v.title) return false;
                int chars = 0;
                for (int j=0; j<n; ++j) {
                    unsigned char b = v.title[j];
                    if (b < 32 || b == 127) return false;
                    if ((b & 192) != 128) ++chars;
                }
                if (chars > 12) return false;
            }
        }
        if (!seen) return false;
        if (v.mood == 4 && !(seen & 1)) v.mood = 0;
        *this = v;
        return true;
    }
};
