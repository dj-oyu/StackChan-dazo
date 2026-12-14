#include "lip_aim.h"
#include <math.h>

LipWindow lip_aim(LipAim &a, int64_t now, bool full) {
    a.posed_at = now, a.full = full;
    const float from = (a.lag_us[full] - a.sound_us) * 1e-6f + a.lead, hold = a.hold_us * 1e-6f;
    a.aimed = from + hold / 2;
    return {from, from + hold};
}

bool lip_seen(LipAim &a, int64_t seen, bool talking, LipReport *r) {
    a.lag_us[a.full] += (seen - a.posed_at - a.lag_us[a.full]) / 8;
    if (!talking) {
        const bool report = a.n > 10;   // 短すぎる声は数えない
        if (report) *r = {(a.n - 1) * 1e6f / (a.last - a.from), a.off / (a.n - 1), a.worst, (int)(a.gap / 1000)};
        a.n = 0;
        return report;
    }
    if (!a.n++) a.from = seen, a.gap = 0, a.off = a.worst = 0;
    else {
        const float err = ((a.last + seen) / 2 - a.meant) * 1e-3f;
        if (seen - a.last > a.gap) a.gap = seen - a.last;
        a.off += err, a.worst = fmaxf(a.worst, fabsf(err));
        a.hold_us += (seen - a.last - a.hold_us) / 8;
    }
    a.last = seen, a.meant = a.posed_at + (int64_t)(a.aimed * 1e6f) + a.sound_us;
    return false;
}
