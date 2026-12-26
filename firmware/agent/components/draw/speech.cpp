#include "speech.h"
#include <string.h>

static constexpr int64_t kAgainUs = 300 * 1000, kRefusedUs = 1500 * 1000, kLostUs = 4 * 1000 * 1000;

void speech_start(Speech &s, uint32_t id, int64_t now) {
    s.state = SPEECH_ASKED, s.id = id, s.asked = s.heard = now, s.sent = now - kAgainUs;
    s.hush_now = false;   // 前の文は、話し終えたか、もうやめさせた
}

void speech_stop(Speech &s) {
    if (s.state == SPEECH_ASKED || s.state == SPEECH_SOUNDING) s.hush = s.id, s.hush_now = true;
    s.state = SPEECH_NONE;
}

SpeechSend speech_step(Speech &s, int64_t now) {
    if (s.hush_now) return s.hush_now = false, SPEECH_SEND_STOP;
    if (s.state == SPEECH_SOUNDING && now - s.heard > kLostUs) s.state = SPEECH_LOST;
    if (s.state != SPEECH_ASKED) return SPEECH_SEND_NONE;
    if (now - s.asked >= kRefusedUs) return s.state = SPEECH_REFUSED, s.hush = s.id, SPEECH_SEND_STOP;   // 答えだけが欠けていたら、2 つの声が重なるので
    if (now - s.sent < kAgainUs) return SPEECH_SEND_NONE;
    return s.sent = now, SPEECH_SEND_TEXT;
}

void speech_heard(Speech &s, uint32_t id, int state, int64_t now) {
    if (id && id == s.hush && state == 1) s.hush_now = true;   // やめさせたのが届いていない
    if (id != s.id || (s.state != SPEECH_ASKED && s.state != SPEECH_SOUNDING)) return;
    s.heard = now;
    if (s.state == SPEECH_ASKED) s.taken = now;
    if (state == 1) s.state = SPEECH_SOUNDING;
    if (state == 2) s.state = SPEECH_SAID;
}

size_t speech_part(uint32_t id, const char *text, size_t n, uint8_t *out, size_t cap) {
    if (kSpeechHead + n > cap) return 0;
    const uint8_t how[4] = {kSpeechVoice, 0, kSpeechSpeed, 0};
    memcpy(out, &id, 4), memcpy(out + 4, how, 4);
    if (n) memcpy(out + kSpeechHead, text, n);
    return kSpeechHead + n;
}
