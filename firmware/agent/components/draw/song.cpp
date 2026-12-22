#include "song.h"
#include "draw.h"
#include <string.h>
#include <strings.h>

static constexpr int64_t kStuckUs = 600 * 1000, kLostUs = 10 * 1000 * 1000;

void song_start(Song &s, uint32_t id, int64_t now) {
    memset(&s, 0, offsetof(Song, ring));
    s.state = SONG_FLOWING, s.id = id, s.moved = s.heard = now;
}

size_t song_put(Song &s, const uint8_t *p, size_t n) {
    const size_t room = kSongRing - (s.put - s.have), at = s.put % kSongRing;
    if (n > room) n = room;
    const size_t first = n < kSongRing - at ? n : kSongRing - at;
    memcpy(s.ring + at, p, first), memcpy(s.ring, p + first, n - first);
    s.put += (uint32_t)n;
    return n;
}

size_t song_part(Song &s, int64_t now, uint8_t *out) {
    if (s.state != SONG_FLOWING) return 0;
    if (s.have != s.was || (s.sent == s.have && !s.marked)) s.was = s.have, s.moved = now;   // 進んだか、届くのを待っているものがない
    if (!s.put) s.heard = now;   // まだ何も送れないので、答えも来ない
    if (now - s.heard > kLostUs) return s.state = SONG_LOST, 0;
    if (now - s.moved > kStuckUs) s.sent = s.have, s.marked = false, s.moved = now;
    size_t n = s.put - s.sent;
    if (n ? s.sent - s.have >= kSongAhead : !s.closed || s.marked) return 0;
    if (n > kSongPart) n = kSongPart;
    memcpy(out, &s.id, 4), memcpy(out + 4, &s.sent, 4);
    const size_t at = s.sent % kSongRing, first = n < kSongRing - at ? n : kSongRing - at;
    memcpy(out + kSongHead, s.ring + at, first), memcpy(out + kSongHead + first, s.ring, n - first);
    s.sent += (uint32_t)n;
    s.marked = !n;
    return kSongHead + n;
}

bool song_sounding(const Song &s) { return s.state == SONG_FLOWING && s.put; }

bool song_hushes_mic(bool playing, bool called, int stage) { return playing && !called && !stage; }

bool song_lyrics_forgotten(js_val input) {
    static const char kNone[] = "instrumental";
    char head[64];
    const js_val caption = js_get(input, "caption");
    if (js_str(js_get(input, "lyrics"), head, sizeof head) > 0)
        for (const char *p = head; *p; p++) if ((unsigned char)*p > ' ') return false;
    for (size_t i = 0; i + sizeof kNone - 1 <= caption.n; i++) if (!strncasecmp(caption.p + i, kNone, sizeof kNone - 1)) return false;
    return true;
}

void song_heard(Song &s, uint32_t id, uint32_t have, int state, int64_t now) {
    if (s.state != SONG_FLOWING || id != s.id) return;
    s.heard = now;
    if (have > s.have && have <= s.put) {
        s.have = have;
        if (s.sent < have) s.sent = have;   // 戻ったあとに、前に送った分の答えが来た
    }
    if (state == 2) s.state = s.closed && s.have == s.put ? SONG_OVER : SONG_LOST;
}
