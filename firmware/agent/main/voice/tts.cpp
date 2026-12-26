// 読み上げ（sanoTTS-jp。実機だけ）。文 → 英単語を読みに・全角に（tts_text_prep）→ 文ごとに辞書で ids（saan_kanji_to_ids）
// → 合成（saan_stream）→ スピーカー。重みと辞書は flash の区画を mmap したまま読む（agent/voice_data.ps1 で書く）。
// 1 文が長すぎる（形態素 44 個・ids 350 個を超える）ときは、読点で区切り直す
// 文を話せる画面（Guition）がつながっていれば、文を送って画面に話させる（tell）。こちらは音を作らず、口・字幕・ページの時計だけを同じように進める
#include <math.h>
#include <string.h>
#include "devices/devices.h"
#include "devices/audio_memory.h"
#include <atomic>
#include <new>
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "voice/voice.h"
#include "voice/caption.h"
#include "en_kana.h"
#include "lips.h"
#include "draw.h"
#include "tts_text.h"
#include "tts_gain.h"
extern "C" {
#include "jdict.h"
#include "saan_kanji.h"
#include "saanotts.h"
#include "saanotts_stream.h"
}

static const char *TAG = "tts";
static constexpr size_t kArena = 136 * 1024;   // 漢字の経路の作業領域（sanoTTS-jp の M5 構成と同じ）。PSRAM
static constexpr float kSlow = 1.15f;          // 話す速さ（音素の長さに掛ける。ユーザー: 早口に聞こえる）。声の高さは変わらない
static constexpr int kMaxIds = 350;            // 学習した長さの上限（sanoTTS-jp の SAAN_MAX_IDS）
static constexpr size_t kPiece = 512;         // 前処理に 1 回で渡す長さ（文の区切りで切る）。文全体の長さには上限がない
static constexpr int kIdsCap = 2 * kPiece + 3;
static constexpr size_t kTmp = 4 * kPiece, kFull = 8 * kPiece;   // 前処理で伸びる分（英単語の読み、全角）
static constexpr float kCushion = 0.3f;        // 文を鳴らし始めるまでに、最低でもためておく音（秒）
static constexpr int kChunk = 2048;            // スピーカーに 1 回で送るサンプルの数

static QueueHandle_t s_fifo, s_q;   // 積んだ文（PSRAM に写した文のポインタ。仕様の queue と同じ順）/ 合成のタスクに渡した文。喋り終えたら合成のタスクが放す
static bool s_ok;   // 起動時の準備がそろった
static volatile bool s_busy, s_stop;   // 渡した文を鳴らし終えていない / 止めてほしい
static saan_weights s_w;
static jdict_t s_dict;
static en_kana_t s_ek;
static uint8_t *s_karena, *s_arena;   // 漢字の経路（PSRAM）/ 合成（内蔵。voice_init で起動の最初に取る）
static size_t s_arena_n;
static char *s_raw, *s_tmp, *s_full;
EXT_RAM_BSS_ATTR static int32_t s_ids[kIdsCap];   // 読み上げだけが使う表は PSRAM に置く（内蔵は作業領域に回す）

// 合成した音をためる輪（PSRAM）。合成は音とほぼ同じ速さ（音の 0.7〜0.85 倍）なので、
// 文の途中から鳴らし始めても合成が追いつくところ（speak_piece）まで待って鳴らし、鳴らしている間に続きを合成する。数は起動からのサンプル数（2^32 で一周しても輪とずれない）
static constexpr uint32_t kRing = 1u << 19;   // 約 24 秒
EXT_RAM_BSS_ATTR AudioMemory audio_memory;
AudioGate audio_gate;
static int16_t *s_ring;
EXT_RAM_BSS_ATTR static uint8_t s_level[kRing / SAAN_HOP];     // 256 サンプルごとの声の大きさ（口の開き具合）
EXT_RAM_BSS_ATTR static LipFrame s_lips[kRing / SAAN_HOP];     // 同じ刻みの口（形は音素、開きは声の大きさ）
static LipTape s_tape = {s_lips, kRing / SAAN_HOP, SAAN_HOP, SAAN_SR};
static constexpr int kTrack = 2048;           // 1 文の口の並びの上限（約 24 秒。350 ids で 10 秒ほど）
EXT_RAM_BSS_ATTR static LipFrame s_track[kTrack];   // 合成中の文の口の並び
static int s_track_n;                         // その長さ（長すぎて作れなければ 0。声の大きさと乱数で動かす）
static uint32_t s_head;                       // 合成したところ（合成のタスクだけが書く）
static uint32_t s_end;                        // 合成中の文が終わるところ（長さは合成の初めに決まる。字幕の進み具合に使う）
static volatile bool s_first;                 // 頼まれた文の、最初の音をまだ鳴らしていない
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_ready, s_sent;              // 鳴らしてよいところ / スピーカーに送ったところ
static uint32_t s_skip, s_skip_to;            // 1 なら s_skip_to まで鳴らさずに飛ばす（止めたとき。鳴らすタスクが飛ばして 0 に戻す）
static uint32_t s_from;                       // 途切れずに鳴らし始めたところと、その時刻
static int64_t s_from_at;
static constexpr int kMarks = 128;            // 字幕の印（原文の文ごと）。輪の 24 秒に短い文が並んでも足りる数
EXT_RAM_BSS_ATTR static CaptionMark s_mark[kMarks];
static volatile bool s_mute;                  // 輪の音を鳴らさず、時計だけを進める（画面が話している）
static std::atomic<bool> s_body;              // いつも本体の声で話す
static float s_pace = 1.25f;                  // 画面の声の長さ ÷ こちらの見積もり。1 文ごとに直す（初めの値は、実機で測った 4 文から）
static int s_marks;                           // 今の文で置いた印の数（s_mux で守る。喋り終えたら 0）

static uint32_t get(uint32_t *v) {
    portENTER_CRITICAL(&s_mux);
    uint32_t x = *v;
    portEXIT_CRITICAL(&s_mux);
    return x;
}

static const void *map(const char *label, size_t *n) {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    const void *base = nullptr;
#if CONFIG_SC_BOARD_MOSAICO   // ESP-Mosaico は flash を mmap で読むと極端に遅い（初めての文で数十秒）。PSRAM（32 MB）に写して読む
    void *copy = p ? heap_caps_aligned_alloc(64, p->size, MALLOC_CAP_SPIRAM) : nullptr;
    if (!copy || esp_partition_read(p, 0, copy, p->size) != ESP_OK) return free(copy), nullptr;
    base = copy;
#else
    esp_partition_mmap_handle_t h;
    if (!p || esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &base, &h) != ESP_OK) return nullptr;
#endif
    *n = p->size;
    return base;
}

static bool open_all() {
    size_t nw = 0, nd = 0, ne = 0;
#ifdef SC_HN112
    extern const uint8_t hn_start[] asm("_binary_hn112_bin_start"), hn_end[] asm("_binary_hn112_bin_end");
    const void *w = hn_start;
    nw = hn_end - hn_start;
#else
    const void *w = map("tts_model", &nw);
#endif
    const void *d = map("tts_dict", &nd), *e = map("en_kana", &ne);
    bool fast = s_arena != nullptr;
    if (!s_arena) s_arena = (uint8_t *)heap_caps_aligned_alloc(16, s_arena_n, MALLOC_CAP_SPIRAM);   // 内蔵に取れなかったら PSRAM（遅い）
    s_karena = (uint8_t *)heap_caps_aligned_alloc(16, kArena, MALLOC_CAP_SPIRAM);
    auto *pool = (jdict_poolbuf_t *)heap_caps_malloc(sizeof(jdict_poolbuf_t), MALLOC_CAP_SPIRAM);
    auto *ebuf = (en_kana_buf_t *)heap_caps_malloc(sizeof(en_kana_buf_t), MALLOC_CAP_SPIRAM);
    s_raw = (char *)heap_caps_malloc(kPiece, MALLOC_CAP_SPIRAM);
    s_tmp = (char *)heap_caps_malloc(kTmp, MALLOC_CAP_SPIRAM);
    s_full = (char *)heap_caps_malloc(kFull, MALLOC_CAP_SPIRAM);
    static_assert(sizeof audio_memory.output.pcm == kRing * sizeof(int16_t));
    if (!w || !d || !e || !s_arena || !s_karena || !pool || !ebuf || !s_raw || !s_tmp || !s_full) {
        ESP_LOGE(TAG, "区画か作業領域がない（model=%d dict=%d en_kana=%d）", w != nullptr, d != nullptr, e != nullptr);
        return false;
    }
    if (saan_weights_open(&s_w, w, nw) != SAAN_OK || jdict_open(&s_dict, (const uint8_t *)d, nd) != 0 ||
        en_kana_open(&s_ek, (const uint8_t *)e, ne, ebuf) != 0) {
        ESP_LOGE(TAG, "重みか辞書が読めない（agent/voice_data.ps1 で書いたか）");
        return false;
    }
    jdict_set_poolbuf(&s_dict, pool);
    ESP_LOGI(TAG, "ready: 合成の作業領域 %u B (%s), en_kana %u 語, 内蔵の空き %u B（最大 %u B）", (unsigned)s_arena_n, fast ? "内蔵" : "PSRAM",
             (unsigned)s_ek.n_words, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return true;
}

// 合成した float の音を int16 にして輪にためる。音の大きさも覚える。輪がいっぱいなら、鳴って空くまで待つ
static void store(const float *x, int n, int frame) {   // frame は、文の何こま目から
    while (s_head + n - get(&s_sent) > kRing) {
        if (s_stop) return;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    const float gain = tts_gain(s_w.base);
    for (int i = 0; i < n; i += SAAN_HOP) {
        float sq = 0;
        for (int j = 0; j < SAAN_HOP; j++) sq += x[i + j] * x[i + j];
        float lv = sqrtf(sq / SAAN_HOP) * gain * 5.0f;   // 話し声の RMS はおよそ 0.02〜0.2
        const uint32_t at = (s_head + i) / SAAN_HOP % (kRing / SAAN_HOP);
        s_level[at] = (uint8_t)(lv > 1 ? 255 : lv * 255);
        const int k = frame + i / SAAN_HOP;
        lip_tape_put(s_tape, s_head + i, k < s_track_n ? &s_track[k] : nullptr, lv);
    }
    for (int i = 0; i < n; i++) {
        s_ring[(s_head + i) % kRing] = tts_pcm(x[i], gain);
    }
    s_head += n;
}

// 鳴らしてよいところまでを、スピーカーに送り続ける
static void player(void *) {
    for (;;) {
        portENTER_CRITICAL(&s_mux);   // 止めたなら、鳴らしていない音を捨てる（送っている途中の塊はないので、ここで動かしてよい）
        if (s_skip) s_sent = s_ready = s_from = s_skip_to, s_from_at = esp_timer_get_time(), s_skip = 0;
        portEXIT_CRITICAL(&s_mux);
        uint32_t t = get(&s_sent), r = get(&s_ready);
        if (t == r) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&s_mux);   // 前の音が鳴り終わっていたら、ここから鳴り始める
        const int64_t quiet = now - s_from_at - (int64_t)(t - s_from) * 1000000 / SAAN_SR;
        if (quiet >= 0) s_from = t, s_from_at = now;
        portEXIT_CRITICAL(&s_mux);
        if (quiet > 0 && !s_first && !s_mute) ESP_LOGI(TAG, "次の文の合成を待って %d ms 途切れた", (int)(quiet / 1000));
        s_first = false;
        uint32_t i = t % kRing, n = r - t;
        if (n > kRing - i) n = kRing - i;
        if (n > (uint32_t)kChunk) n = kChunk;
        if (s_mute) {   // 鳴らしたつもりで、n サンプル分だけ待つ
            const int64_t until = s_from_at + (int64_t)(t + n - s_from) * 1000000 / SAAN_SR;
            while (!s_stop && !get(&s_skip) && esp_timer_get_time() < until) vTaskDelay(1);
        } else devices_play(SAAN_SR, s_ring + i, n);
        portENTER_CRITICAL(&s_mux);
        s_sent = t + n;
        portEXIT_CRITICAL(&s_mux);
    }
}

// 原文の文の音が、輪のどこから始まるかを残す（合成し始める前に呼ぶ）
static void mark(const char *s, size_t n, int deck, int page) {
    const char *t = caption_trim(s, &n);
    if (!n) return;
    portENTER_CRITICAL(&s_mux);
    s_mark[s_marks % kMarks] = {s_head, t, (uint16_t)n, deck, page};
    s_marks++;
    portEXIT_CRITICAL(&s_mux);
}

static int heard_mark(uint32_t lead, float *frac) {   // 聞こえている文の印。s_mux の中で呼ぶ
    int64_t played = (esp_timer_get_time() - s_from_at) * SAAN_SR / 1000000, sent = (int32_t)(s_sent - s_from);
    uint32_t heard = s_from + (uint32_t)(played < sent ? played : sent);   // 鳴らし始める前は、送ったところ（次の文の頭）
    return caption_pick(s_mark, s_marks, kMarks, heard, lead, (int32_t)(s_end - s_head) > 0 ? s_end : s_head, frac);
}

bool voice_page(int *deck, int *page) {
    float frac;
    portENTER_CRITICAL(&s_mux);
    const int i = heard_mark(SAAN_SR / 5, &frac);   // 絵が届いて描かれる分だけ先にめくる
    *deck = i < 0 ? 0 : s_mark[i].deck, *page = i < 0 ? 0 : s_mark[i].page;
    portEXIT_CRITICAL(&s_mux);
    return *page > 0;
}

bool voice_caption(char *out, size_t cap, float *frac) {
    *frac = 0;
    portENTER_CRITICAL(&s_mux);
    int i = heard_mark(SAAN_SR / 2, frac);   // 声より 0.5 秒先に出す（ユーザー: 字幕が先に見えるほうが聞き取りやすい）
    size_t n = i < 0 ? 0 : s_mark[i].len < cap - 1 ? s_mark[i].len : cap - 1;
    if (n) memcpy(out, s_mark[i].text, n);   // 原文は、喋り終えて印を消すまで放さない
    out[n] = '\0';
    portEXIT_CRITICAL(&s_mux);
    return n > 0;
}

float voice_level() {
    portENTER_CRITICAL(&s_mux);
    int64_t pos = s_from + (esp_timer_get_time() - s_from_at) * SAAN_SR / 1000000;
    const uint32_t ready = s_ready;   // s_sent は、93 ms 分を送り終えるまで進まず、途中で音に追い越される
    portEXIT_CRITICAL(&s_mux);
    if (pos >= (int64_t)s_from + (uint32_t)(ready - s_from)) return 0;   // 鳴り終わった
    return s_level[(uint32_t)pos / SAAN_HOP % (kRing / SAAN_HOP)] / 255.0f;
}

bool voice_lips(float lead, float until, FaceMouth *m) {
    portENTER_CRITICAL(&s_mux);
    const uint32_t from = s_from, ready = s_ready;
    const int64_t from_at = s_from_at;
    portEXIT_CRITICAL(&s_mux);
    const int64_t pos = (esp_timer_get_time() - from_at) * SAAN_SR / 1000000;   // 鳴り始めてからのサンプル数
    if (pos >= (int32_t)(ready - from)) return false;   // 鳴り終わった
    return lip_tape_pick(s_tape, from, pos + (int64_t)(lead * SAAN_SR), pos + (int64_t)(until * SAAN_SR), (int32_t)(ready - from), m);
}

// 1 文の読み（カタカナ）を、外の文字の液晶に流す。辞書の「読み」の列（9 列目）を並べ、読みのない語は表層のまま。
// 辞書は展開の置き場を 1 つ共有しているので、引くのは合成のタスクだけ（漢字の経路の作業領域も、ここでは空いている）
EXT_RAM_BSS_ATTR static uint8_t s_key[SAAN_KANJI_KEY_MAX];
EXT_RAM_BSS_ATTR static jdict_token_t s_tok[SAAN_KANJI_MAX_INPUT_TOK];
EXT_RAM_BSS_ATTR static char s_read[1024];
static void show_reading(const char *s, size_t n) {
    size_t kn = sizeof s_key, o = 0;
    if (!devices_marquee_on()) return;   // 液晶がなければ、辞書を引き直さない（合成が遅れないように）
    if (jdict_encode_key(&s_dict, (const uint8_t *)s, n, s_key, &kn) != 0) return;
    int nt = jdict_analyze(&s_dict, s_key, kn, s_karena, kArena, s_tok, SAAN_KANJI_MAX_INPUT_TOK);
    for (int i = 0; i < nt; i++) {
        char surf[128], feat[320];
        if (jdict_key_to_utf8(&s_dict, s_key, s_tok[i].begin, s_tok[i].end, surf, sizeof surf) < 0) continue;
        bool unk = s_tok[i].entry & JDICT_UNKNOWN_FLAG;
        int r = unk ? jdict_unk_guess(&s_dict, s_tok[i].entry, surf, feat, sizeof feat)
                    : jdict_entry_feature(&s_dict, s_tok[i].entry, surf, feat, sizeof feat);
        const char *w = surf;
        size_t wn = strlen(surf);
        if (r >= 0) {   // 表層,品詞,細分類1,細分類2,細分類3,活用型,活用形,原形,読み,…
            const char *f = feat;
            for (int col = 0; col < 8 && f; col++) f = strchr(f, ','), f = f ? f + 1 : nullptr;
            const char *e = f ? strchr(f, ',') : nullptr;
            if (f && e && e > f && !(e - f == 1 && *f == '*')) w = f, wn = e - f;
        }
        if (o + wn >= sizeof s_read) break;
        memcpy(s_read + o, w, wn), o += wn;
    }
    s_read[o] = '\0';
    devices_marquee(s_read);
}

// 1 文を合成して鳴らす。長すぎれば false（区切り直す）
static bool speak_piece(const char *s, size_t n) {
    int32_t n_ids = 0;
    int n_tok = 0;
    saan_kanji_status k = saan_kanji_to_ids(&s_dict, s, n, s_karena, kArena, s_ids, kIdsCap, &n_ids, &n_tok);
    if (k == SAAN_KANJI_ERR_TOO_LONG || (k == SAAN_KANJI_OK && n_ids > kMaxIds)) return false;
    if (k != SAAN_KANJI_OK) {
        ESP_LOGW(TAG, "読めない（%s）: %.*s", saan_kanji_strerror(k), (int)n, s);
        return true;
    }
    show_reading(s, n);
    saan_arena a;
    saan_arena_init(&a, s_arena, s_arena_n);
    saan_stream st;
    int64_t t0 = esp_timer_get_time();
    if (saan_stream_init(&st, &s_w, &a, s_ids, n_ids, SAAN_S_V * kSlow) != SAAN_OK || a.used != saan_stream_arena_used(n_ids)) {
        ESP_LOGE(TAG, "合成を始められない: %.*s", (int)n, s);
        return true;
    }
    s_track_n = lips_track(kSanoTtsPhones, s_ids, st.d_hat, n_ids, s_track, kTrack);   // 音と同じ刻みの口の並び（長さは合成が決めたもの）
    const float *x = nullptr;
    int32_t got = 0;
    int frames = 0;
    int64_t rest = t0;
    int total = 0;
    for (int i = 0; i < n_ids; i++) total += st.d_hat[i];
    portENTER_CRITICAL(&s_mux);
    s_end = s_head + total * SAAN_HOP;
    portEXIT_CRITICAL(&s_mux);
    const int64_t begin = esp_timer_get_time();
    bool go = false;   // この文を鳴らし始めてよい
    while (!s_stop && saan_stream_pull_ptr(&st, &x, &got) == SAAN_OK && got > 0) {
        store(x, got * SAAN_HOP, frames);
        frames += got;
        // 残りの合成が鳴る速さに遅れても、ためた分で埋まるなら鳴らし始める。合成は場面で遅くなるので、今までの速さの 1.25 倍かかると見る
        const float made = (float)frames * SAAN_HOP / SAAN_SR, left = (float)(total - frames) * SAAN_HOP / SAAN_SR;
        const float pace = (float)(esp_timer_get_time() - begin) * 1.25e-6f / made;   // 1 秒の音を作るのにかかる秒数
        go = go || made >= kCushion + left * fmaxf(0, pace - 1);
        if (go) {
            portENTER_CRITICAL(&s_mux);
            s_ready = s_head;
            portEXIT_CRITICAL(&s_mux);
        }
        if (esp_timer_get_time() - rest > 1000000) vTaskDelay(1), rest = esp_timer_get_time();   // 1 秒に 1 回、core 1 のアイドルにも回す（5 秒回さないとウォッチドッグが鳴る。1 回 10 ms なので、毎回だと遅くなる）
    }
    portENTER_CRITICAL(&s_mux);
    s_ready = s_end = s_head;
    portEXIT_CRITICAL(&s_mux);
    double audio = (double)frames * SAAN_HOP / SAAN_SR, ms = (esp_timer_get_time() - t0) / 1000.0;
    ESP_LOGI(TAG, "%d ids / %.2f s を %.0f ms（xRT %.2f、作業領域 %u B、スタックの残り %u B）: %.*s", (int)n_ids, audio, ms, ms / 1000.0 / audio,
             (unsigned)a.peak, (unsigned)uxTaskGetStackHighWaterMark(nullptr), (int)n, s);
    return true;
}

// s の先頭から、区切り（。！？ と改行、weak なら 、， も）までの長さ。区切りも含める
static size_t cut(const char *s, size_t n, bool weak) {
    static const char *strong[] = {"。", "！", "？", "\n"}, *soft[] = {"、", "，"};
    for (size_t i = 0; i < n; i++) {
        for (const char *t : strong) if (strncmp(s + i, t, strlen(t)) == 0) return i + strlen(t);
        if (weak) for (const char *t : soft) if (strncmp(s + i, t, strlen(t)) == 0) return i + strlen(t);
    }
    return n;
}

// 前処理の前の文を、max バイト以内で切る長さ。文の区切り（。！？!? と改行）があればそこで、なければ読点、それもなければ字の頭で
static size_t cut_raw(const char *s, size_t n, size_t max) {
    if (n <= max) return n;
    size_t strong = 0, soft = 0;
    for (size_t i = 0; i < max;) {
        size_t c = cut(s + i, 1, true);   // s + i から始まる区切りなら、その長さ
        if (c > 1 && i + c <= max) { (strncmp(s + i, "、", c) && strncmp(s + i, "，", c) ? strong : soft) = i + c; i += c; continue; }
        if (s[i] == '!' || s[i] == '?' || s[i] == '\n') strong = i + 1;
        i++;
    }
    if (strong) return strong;
    if (soft) return soft;
    size_t j = max;
    while (j > 0 && ((uint8_t)s[j] & 0xC0) == 0x80) j--;
    return j ? j : max;
}

static void wait_played() { while (!s_stop && get(&s_sent) != get(&s_ready)) vTaskDelay(pdMS_TO_TICKS(20)); }

static void skip_rest() {   // 鳴らしていない音を捨て、鳴らすタスクが捨て終えるのを待つ
    portENTER_CRITICAL(&s_mux);
    s_skip_to = s_head, s_skip = 1;
    portEXIT_CRITICAL(&s_mux);
    while (get(&s_skip)) vTaskDelay(1);
}

// 画面が話す文の口を、こちらの辞書と音素の長さから作って輪に置く（音は置かない）。まだ時計は進めない
static void shape(const char *s, size_t n) {
    int32_t n_ids = 0;
    int n_tok = 0;
    saan_arena a;
    saan_stream st;
    if (saan_kanji_to_ids(&s_dict, s, n, s_karena, kArena, s_ids, kIdsCap, &n_ids, &n_tok) != SAAN_KANJI_OK || n_ids > kMaxIds) return;
    show_reading(s, n);
    saan_arena_init(&a, s_arena, s_arena_n);
    if (saan_stream_init(&st, &s_w, &a, s_ids, n_ids, SAAN_S_V * kSlow * s_pace) != SAAN_OK) return;
    const int frames = lips_track(kSanoTtsPhones, s_ids, st.d_hat, n_ids, s_track, kTrack);
    for (int i = 0; i < frames && s_head + SAAN_HOP - get(&s_sent) <= kRing; i++, s_head += SAAN_HOP) {
        const FaceMouth m = lips_unpack(s_track[i]);
        const float lv = m.open > 0 || m.press > 0 ? 0.2f : 0;   // 音の大きさは分からないので、声の出ている所はどこも同じとみなす
        s_level[s_head / SAAN_HOP % (kRing / SAAN_HOP)] = (uint8_t)(lv * 255);
        lip_tape_put(s_tape, s_head, &s_track[i], lv);
    }
}

// 原文の 1 文を画面に話させ、話し終えるまで待つ。画面が受け取らなければ false（本体の声で話す）
static bool tell(const char *s, size_t n) {
    static constexpr int64_t kFirstUs = 130 * 1000;   // 画面が受け取ってから、音が出るまで（測った 0.10〜0.16 秒）
    wait_played();   // 前の文を本体の声で話していた
    if (s_stop || !draw_speech_start(s, n)) return s_stop;
    s_mute = true;
    const uint32_t begin = s_head;
    const int64_t t0 = esp_timer_get_time();
    int64_t heard = 0;
    memcpy(s_raw, s, n), s_raw[n] = '\0';
    if (tts_text_prep(&s_ek, s_raw, s_tmp, kTmp, s_full, kFull) == 0)
        for (const char *p = s_full, *end = s_full + strlen(s_full); p < end && !s_stop;) {
            const size_t m = cut(p, end - p, true);
            shape(p, m), p += m;
            draw_speech_wait();
        }
    portENTER_CRITICAL(&s_mux);
    s_end = s_head;
    portEXIT_CRITICAL(&s_mux);
    const int made = (int)((esp_timer_get_time() - t0) / 1000);
    DrawSpeech state = SPEECH_ASKED;
    bool going = false;
    while (!s_stop && ((state = draw_speech_wait()) == SPEECH_ASKED || state == SPEECH_SOUNDING)) {
        if (state != SPEECH_SOUNDING) continue;
        if (!heard) heard = draw_speech_heard();
        if (going || esp_timer_get_time() < heard + kFirstUs) continue;
        portENTER_CRITICAL(&s_mux);
        s_ready = s_head;
        portEXIT_CRITICAL(&s_mux);
        going = true;
    }
    if (s_stop) return draw_speech_stop(), true;   // 残りの時計は task が捨てる
    if (state == SPEECH_REFUSED) {
        s_head = begin;   // 置いた口は、本体の声の口で上書きする
        s_mute = false;
        ESP_LOGW(TAG, "画面が文を受け取らないので、本体の声で話す");
        return false;
    }
    skip_rest();   // 見積もりより早く話し終えた分
    s_mute = false;
    const float took = heard ? (esp_timer_get_time() - heard - kFirstUs) * 1e-6f : 0, guess = (float)(s_head - begin) / SAAN_SR;
    ESP_LOGI(TAG, "画面が話した: %.2f 秒（見積もり %.2f 秒、口を作るのに %d ms、受け取るまで %d ms%s）: %.*s", took, guess, made,
             heard ? (int)((heard - t0) / 1000) : -1, state == SPEECH_LOST ? "、途中で切れた" : "", (int)n, s);
    if (state == SPEECH_SAID && took > 1 && guess > 1) s_pace = fminf(1.6f, fmaxf(0.6f, s_pace * (1 + (took / guess - 1) * 0.5f)));
    return true;
}

static void speak(const char *text) {
    int deck = 0, page = 0;
    for (const char *r = text, *rend = text + strlen(text); r < rend && !s_stop;) {
        if (caption_break(&r, rend, &deck, &page)) continue;
        size_t rn = cut_raw(r, caption_sentence(r, rend - r), kPiece - 1);   // 原文を文で切ってから前処理する（字幕の位置を原文で持つ）
        mark(r, rn, deck, page);
        const char *const from = r;
        r += rn;
        if (!s_body && draw_speech_ready() && tell(from, rn)) continue;
        memcpy(s_raw, from, rn), s_raw[rn] = '\0';
        if (tts_text_prep(&s_ek, s_raw, s_tmp, kTmp, s_full, kFull) != 0) {
            ESP_LOGW(TAG, "前処理で伸びすぎた: %s", s_raw);
            continue;
        }
        for (const char *p = s_full, *end = s_full + strlen(s_full); p < end && !s_stop;) {
            size_t n = cut(p, end - p, false);
            if (!speak_piece(p, n))   // 長すぎる文は読点で区切る。それでも長い句は飛ばす
                for (const char *q = p; q < p + n && !s_stop;) {
                    size_t m = cut(q, p + n - q, true);
                    if (!speak_piece(q, m)) ESP_LOGW(TAG, "句が長すぎる: %.*s", (int)m, q);
                    q += m;
                }
            p += n;
        }
    }
}

static void task(void *) {
    char *text;
    // 最初の文を受け取ったら、合成の前にスピーカーを起こす（アンプの PLL がロックするまで少しかかる。起動の時点ではまだ I2C がない）
    for (bool awake = false; xQueueReceive(s_q, &text, portMAX_DELAY) == pdTRUE; awake = true) {
        if (!audio_gate.take()) {
            ESP_LOGE(TAG, "録音中のため再生できない");
            free(text);
            s_busy = false;
            continue;
        }
        s_ring = (new (&audio_memory.output) AudioMemory::Output)->pcm;
        if (!awake) devices_play(SAAN_SR, nullptr, 0);
        s_first = true;
        speak(text);
        wait_played();   // 鳴り終わるまで
        if (s_stop) skip_rest();
        s_mute = false;
        portENTER_CRITICAL(&s_mux);   // 字幕が指す原文を放す前に、印を消す
        s_marks = 0;
        portEXIT_CRITICAL(&s_mux);
        audio_gate.release();
        free(text);
        s_busy = false;
    }
}

// 起動の最初に、要るものを全部取って開き、合成と再生のタスクを立てる。あとから確保と解放をくり返さない。
// 作業領域は内蔵 RAM に連続で取るので、ほかの部品が内蔵 RAM を細かく使い始める前でないと取れない。
// 区画の mmap はキャッシュを止めるので、スタックが内蔵にある起動のタスクで行う（合成のタスクのスタックは PSRAM）
void voice_init() {
    s_arena_n = (saan_stream_arena_peak(kMaxIds) + 1024 + 15) & ~(size_t)15;   // 学習した長さの上限での最大と、少しの余裕
    s_arena = arena_init(s_arena_n);   // 作業領域は読み上げがいちばん大きく使うので、その大きさで取る
    s_q = xQueueCreateWithCaps(1, sizeof(char *), MALLOC_CAP_SPIRAM);
    s_fifo = xQueueCreateWithCaps(4, sizeof(char *), MALLOC_CAP_SPIRAM);   // 仕様の queue は 3 まで
    // CPU1 で合成する。Mosaico は接続中の ml_wg_mgr（7）より上にして読み上げを先に進める。
#if CONFIG_SC_BOARD_MOSAICO
    constexpr UBaseType_t kPrio = 8;
#else
    constexpr UBaseType_t kPrio = 5;
#endif
    s_ok = s_q && s_fifo && open_all() &&
           xTaskCreatePinnedToCoreWithCaps(task, "tts", 16384, nullptr, kPrio, nullptr, 1, MALLOC_CAP_SPIRAM) == pdPASS &&
           xTaskCreatePinnedToCoreWithCaps(player, "speaker", 4096, nullptr, 6, nullptr, 0, MALLOC_CAP_SPIRAM) == pdPASS;
}

bool voice_ready() { return s_ok; }
void voice_body(bool on) { s_body = on; }
bool voice_busy() { return s_busy; }

bool voice_push(const char *text) {
    if (!s_ok) return false;
    size_t n = strlen(text) + 1;
    char *copy = (char *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);   // 返事ごとに 1 回。喋り終えたら合成のタスクが放す
    if (!copy) return false;
    memcpy(copy, text, n);
    if (xQueueSend(s_fifo, &copy, 0) == pdTRUE) return true;
    free(copy);
    return false;
}

// 仕様が tts を立てたら、積んだ文の先頭を喋り始める。下ろしたら、合成が作業領域を使い終えて、鳴らしていない音を捨てるまで待つ
// （次に作業領域を使うものは、このあとで始まる。mode.cpp の sync が止めてから始める）
void voice_tts(bool on) {
    ESP_LOGI(TAG, "tts=%d", on);
    char *text;
    if (on) {
        s_stop = false;
        if (!arena_free()) {   // 仕様では起きない（arenaOneOwner）。起きたら、合成で借り手の領域を壊さないよう喋らない
            ESP_LOGE(TAG, "作業領域がまだ貸してあるので喋らない");
            return;
        }
        if (!s_ok || xQueueReceive(s_fifo, &text, 0) != pdTRUE) return;
        s_busy = xQueueSend(s_q, &text, 0) == pdTRUE;
        if (!s_busy) free(text);
        return;
    }
    s_stop = true;
    while (s_busy) vTaskDelay(1);
}
