// 考え中の背景: 電脳空間の文字の雨（rain.h）。字の並びは jscan の jsample（文を飛び飛びに読む）が作る。
// 字の形は表に持たず、16 個の線の部品（5x5 の点を 25 ビットで）を足すか引くかして作る。列が覚えるのは字の種（16 ビット）だけ。
// 字の場所は動かず、列の先頭（頭）が下へ進みながら字を置き、頭からの距離で明るさ（4 段）が決まる。
// どの列も同じ形の傾きを、頭の位置と尾の長さでずらしただけなので、画面の絵は持たず、描くときに列の状態から作る:
// マスの行に入るときに、その行の字の形と明るさを列ごとに 1 回作り、画素の行では、字の点を明るさごとに 32 画素ずつの
// ビット列に並べて、立っているビットにその明るさの色を置く。雨は 1 秒に kRainSteps 回だけ動かし、そのとき見え方の
// 変わりうる行（頭と、明るさの段の境目が通った行）だけを、描き直す行として覚える
#include "rain.h"
#include "jsample.h"
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR   // PC のテスト
#endif

static constexpr int kRainSteps = 12;          // 1 秒に動かす回数
static constexpr int kFadeSteps = 10;          // 出る・消えるまでの回数（約 0.8 秒）
static constexpr int kRing = kRainRows >= 64 ? 32 : 16;   // 列ごとに覚える字の数（尾の長さの上限。2 のべき）
static constexpr int kQueue = 256, kSource = 128, kWords = (kFaceW + 31) / 32 + 1;
static constexpr int kOx = (kFaceW - kRainCols * kRainPitch + 1) / 2;
// 字の種（16 ビット）: 下の 10 ビットが種、次の 3 ビットが系統（0 空き、1 英数、2 ひらがな、3 カタカナ、4 漢字、5 記号、6 コード、7 役物）、上の 3 ビットが役
static constexpr uint16_t kBreak = 0xFFFF;     // 字の並びの中の、列の切れ目
enum { T_GAP, T_ASCII, T_HIRA, T_KATA, T_KANJI, T_SYMBOL, T_CODE, T_MARK };

// ---------- 字の形: 部品を足す・引く ----------
static constexpr uint32_t D(int x, int y) { return 1u << (y * 5 + x); }
static constexpr uint32_t row(int y, int x0, int x1) { return x0 > x1 ? 0 : D(x0, y) | row(y, x0 + 1, x1); }
static constexpr uint32_t col(int x) { return D(x, 0) | D(x, 1) | D(x, 2) | D(x, 3) | D(x, 4); }
// 部品（どの系統も同じものを使う）。番号は 4 ビット
enum { ROW0, ROW2, ROW4, ROW1, ROW3, CUP, COL2, COL4, COL1, COL3, BACK, SLASH, HOOK, ARC, SWEEP, RING };
static constexpr uint32_t kPart[16] = {
    row(0, 0, 4), row(2, 0, 4), row(4, 0, 4), row(1, 1, 3), row(3, 1, 3),   // 横の線（1・3 行目は内側だけ）
    D(1, 0) | D(2, 0) | D(3, 1) | D(3, 2) | D(3, 3) | D(2, 4) | D(1, 4),   // 右にふくらむ丸み（つ う ら）
    col(2), col(4), col(1), col(3),                                        // 縦の線
    D(0, 0) | D(1, 1) | D(2, 2) | D(3, 3) | D(4, 4), D(4, 0) | D(3, 1) | D(2, 2) | D(1, 3) | D(0, 4),   // 斜め（＼ ／）
    D(4, 1) | D(4, 2) | D(4, 3) | D(3, 4) | D(2, 4),                       // 右下へ曲がるはね
    D(3, 0) | D(2, 0) | D(1, 0) | D(0, 1) | D(0, 2),                       // 左上の丸み
    D(4, 0) | D(3, 1) | D(3, 2) | D(2, 3) | D(1, 4) | D(0, 4),             // はらい（ノ）
    D(2, 2) | D(1, 3) | D(3, 3) | D(2, 4)};                                // 小さな輪
// 系統ごとに使える部品 8 つ（4 ビットずつ、重なりなし）。種の 3 ビットで 1 つ選び、2 つ目からは前のものの 1〜7 先（同じ部品を重ねない）
#define SET(a, b, c, d, e, f, g, h) ((uint32_t)(a) | (b) << 4 | (c) << 8 | (d) << 12 | (e) << 16 | (f) << 20 | (g) << 24 | (uint32_t)(h) << 28)
static constexpr uint32_t kAsciiV = SET(COL1, COL3, COL2, HOOK, ARC, SLASH, BACK, RING);   // 英数: まず縦の線か曲がり
static constexpr uint32_t kAsciiH = SET(ROW0, ROW2, ROW4, ROW1, ROW3, HOOK, BACK, ARC);    // 英数: 横の線など
static constexpr uint32_t kHira = SET(BACK, SLASH, HOOK, ARC, CUP, RING, SWEEP, ROW1);     // ひらがな: 斜め・はね・丸み（縦の線はない）
static constexpr uint32_t kKata = SET(ROW0, ROW2, ROW4, COL4, COL2, SWEEP, ROW1, COL1);    // カタカナ: まっすぐな線とはらい（丸みはない）
static constexpr uint32_t kKanji = SET(COL1, COL3, ROW1, ROW3, BACK, SLASH, SWEEP, ARC);  // 漢字: 密な地から引く部品。COL1・COL3 は偏と旁の切れ目
static constexpr uint32_t kThin = SET(ROW2, ROW1, ROW3, COL2, SWEEP, BACK, ROW0, ROW4);    // 画数の少ない漢字（一 二 十 人）: 足す
static constexpr uint32_t kNarrow = col(1) | col(2) | col(3), kCorners = D(0, 0) | D(4, 0) | D(0, 4) | D(4, 4);
static constexpr uint32_t kAll = (1u << 25) - 1, kBox = row(0, 0, 4) | row(4, 0, 4) | col(0) | col(4);
// 漢字の地: 全部、枠と真ん中の横線、左右に分かれる（偏と旁）、上下に分かれる（冠と脚）
static constexpr uint32_t kKanjiBase[4] = {kAll, kBox | row(2, 0, 4), kAll & ~col(2), kAll & ~row(2, 0, 4)};
// 点 1〜3 つの字（ビットの位置。25 は点なし）: 記号・絵文字は種で選び、役物は JSM_OPEN からの順
static constexpr uint8_t kSpot[6] = {12, 7, 17, 6, 18, 8};
static constexpr uint8_t kMarkDots[8][3] = {{1, 2, 6}, {23, 22, 18}, {12, 25, 25}, {11, 12, 13}, {15, 17, 19}, {1, 3, 25}, {7, 17, 25}, {17, 25, 25}};

// 種の 3 ビットで部品を 1 つ（last は前に選んだ番号。-1 ははじめ）。次の 3 ビットが 4〜7 なら、1 点だけ左・右・上・下にずらす（はみ出た点は捨てる。全部はみ出るならずらさない）
__attribute__((noinline)) static uint32_t pick(uint32_t set, uint32_t &h, int &last) {   // 1 か所にまとめて小さく
    const int i = last < 0 ? (int)(h & 7) : (last + 1 + (int)((h & 7) * 7 >> 3)) & 7, s = h >> 3 & 7;
    const uint32_t p = kPart[set >> 4 * i & 15];
    const uint32_t q = s == 4 ? p >> 1 & ~col(4) : s == 5 ? p << 1 & ~col(0) & kAll : s == 6 ? p >> 5 : p << 5 & kAll;
    last = i, h >>= 6;
    return s < 4 || !q ? p : q;
}
static uint32_t more(uint32_t set, uint32_t &h, int &last) { const bool add = h & 1; h >>= 1; return add ? pick(set, h, last) : 0; }   // 種の 1 ビットで、もう 1 つ選ぶか

// 字の種から形（25 ビット）。同じ種は同じ形
static uint32_t shape(uint16_t t) {
    const int fam = t >> 10 & 7, seed = t & 1023;
    if (fam == T_MARK) {
        const uint8_t *s = kMarkDots[seed < 8 ? seed : 7];
        return (s[0] < 25 ? 1u << s[0] : 0) | (s[1] < 25 ? 1u << s[1] : 0) | (s[2] < 25 ? 1u << s[2] : 0);
    }
    uint32_t h = ((uint32_t)(fam << 10 | seed) + 1) * 0x9E3779B1u, m;   // 掛け算 1 回でかき混ぜる
    h ^= h >> 15;
    int a = -1, b = -1;   // 部品の集まりごとの、前に選んだ番号
    switch (fam) {
    case T_ASCII: m = pick(kAsciiV, h, a); m |= pick(kAsciiH, h, b); m = (m | more(kAsciiH, h, b)) & kNarrow; return m ? m : col(2);   // 足す: 縦か曲がり 1 つと、1〜2 つ。幅 3（空なら縦棒）
    case T_CODE: return seed == '.' ? D(2, 4) : row(2, 1, 3) | row(3, 1, 3);   // コード（ふつうは板で描く）: 印は 1 点、字は小さな棒
    case T_HIRA: m = pick(kHira, h, a); m ^= pick(kHira, h, a); return (m ^ more(kHira, h, a)) & ~kCorners;   // 重ね（XOR。交わる所は穴）: 2〜3 つ、四隅を欠く
    case T_KATA: m = pick(kKata, h, a); return m | more(kKata, h, a);                                          // 足す: 1〜2 つ
    case T_KANJI: {   // 6 つに 1 つは画数の少ない字（1〜3 つ足す）。ほかは 4 つの地のどれかから、XOR で重ねた部品を引く（全部の地は 3〜4 つ、ほかは 1〜2 つ）
        if (h % 6 == 0) return h /= 6, m = pick(kThin, h, a), m |= more(kThin, h, a), m | more(kThin, h, a);
        const int base = h & 3;
        h >>= 2;
        m = pick(kKanji, h, a);
        m ^= more(kKanji, h, a);
        m ^= base ? 0 : pick(kKanji, h, a) ^ more(kKanji, h, a);
        return kKanjiBase[base] & ~m;
    }
    case T_SYMBOL:    // 点が 1〜3 つ
        m = 1u << kSpot[h % 6];
        if (h >> 8 & 1) m |= 1u << kSpot[(h >> 9) % 6];
        if (h >> 12 & 1) m |= 1u << kSpot[(h >> 13) % 6];
        return m;
    default: return 0;
    }
}

static uint16_t pack(const jsg &g) {
    if (g.kind == JSG_BREAK) return kBreak;
    const int cls = (g.cls & 7) << 13;
    if (g.kind == JSG_MARK) return (uint16_t)(cls | T_MARK << 10 | (g.mark >= JSM_OPEN && g.mark <= JSM_OTHER ? g.mark - JSM_OPEN : 7));
    if (g.kind != JSG_CHAR) return (uint16_t)cls;
    static constexpr uint8_t kFam[6] = {T_ASCII, T_HIRA, T_KATA, T_KANJI, T_SYMBOL, T_CODE};
    const int fam = g.family <= JSF_CODE ? kFam[g.family] : T_SYMBOL;
    return (uint16_t)(cls | fam << 10 | (g.seed & 1023));
}
uint32_t rain_mask(const jsg &g) { return shape(pack(g)); }

// ---------- 色 ----------
// 役ごとの色（jsample.h の JSC_ の順）。地の文は緑。コードはエディターの色を、暗い緑の場に合わせたもの。明るさは 4 段
static constexpr uint8_t kBase[8][3] = {{40, 255, 110}, {120, 225, 205}, {215, 95, 255}, {255, 170, 60}, {70, 215, 255}, {95, 140, 110}, {225, 240, 230}, {40, 255, 110}};
static uint16_t s_pal[8][5], s_bpal[8][5];   // [役][明るさ 1〜4]: 手前と、暗い奥

uint16_t rain_color(int cls, int level) {
    const uint8_t *c = kBase[cls & 7];
    static constexpr int kMul[4] = {0, 70, 140, 256};   // 暗い尾・中ほど・明るい。先頭（4）は白に寄せる
    int k[3];
    for (int i = 0; i < 3; i++) k[i] = level >= 4 ? c[i] + ((255 - c[i]) * 190 >> 8) : c[i] * kMul[level] >> 8;
    return (uint16_t)((k[0] >> 3) << 11 | (k[1] >> 2) << 5 | k[2] >> 3);
}

static inline uint16_t blend(uint32_t d, uint32_t s, uint32_t a) {   // a は 0〜32（raster.cpp と同じ）
    d = (d | d << 16) & 0x07E0F81F, s = (s | s << 16) & 0x07E0F81F, d = (d + (((s - d) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(d | d >> 16);
}

// ---------- 雨 ----------
// 層は 2 枚。奥は 5x5 の字を 6 画素おきに、暗く遅く。手前は点を 2x2 にした 10x10 の字を 12 画素おきに、明るく速く、列は少なく（kFront 本まで）。
// 手前の字（とその縁 1 画素）と手前の板は、下の奥の点を隠す。手前の 1 行は奥の 2 行にあたる
static constexpr int kBig = 2 * kRainPitch, kFrontCols = kFaceW / kBig, kFrontRows = kFaceH / kBig;
static constexpr int kFront = kFaceW >= 480 ? 7 : 5, kRingF = 16, kOxF = (kFaceW - kFrontCols * kBig + 2) / 2;
// 列: 頭の行、尾の長さ、速さ（1/256 行 / 回）、字の出どころ、手前の列の場所。字は ring[行 % 輪の大きさ] に置く（尾より上の字は要らない）
enum { LIVE = 3 };   // flags: 下の 2 ビットが 0 空き・1 字を置いている・2 置き終わった、次の 2 ビットが 0 届いた字・1 くり返す字・2 でたらめ
struct Col { int8_t head; uint8_t trail, frac, flags, left, x; uint16_t speed, src; };
// コードの板: コードの行を、エディターのミニマップのように描いた塊。語は 1 字ずつ描かず、字の数 × kChar 画素の幅の 3 画素の高さの棒にし、
// 縁の欠けで語の形に見せる（名前は 3 つに 1 つが snake_case（下の線でつないだ 2〜3 つの塊）、1 つが camelCase（途中に段）、文字列は両端に
// ひげ）。. は 1 点、= は短い 2 本線、引数は細い 1 画素の帯。新しい行を下に足し（その行は打ち込むように左から伸び、先にカーソル）、
// 古い行ほど暗く、上から消える。板ごと、雨の速さで下へずれる。行は (役 << 5 | 数 - 1) の並び（役 0 は空き。JSC_PUNCT の数は 1 が .、2 が =、
// 3 からは引数の字の数 + 2）で持つ。板の場所・幅・行の数・出る高さ・層（4 つに 1 つ、ほかの板が見えていればその逆の層）は板ごとにでたらめ
static constexpr int kChunks = 3, kChunkMax = kRainCols / 3, kLines = kRainRows >= 64 ? 10 : 7, kRuns = 12, kChar = 2;
enum { B_WORD, B_SNAKE, B_CAMEL, B_STR, B_DOT, B_EQ, B_ARGS, B_CURSOR };   // 塊の形
struct Span { int16_t x0; uint8_t w, info, form, seed; };   // 今のマスの行の、板の塊: 左端、幅、明るさと役、形、欠けの種
struct Chunk { int8_t top; uint8_t n, first, typed, open, idle, frac, speed, c0, id, added, big, w, most; uint8_t line[kLines][kRuns + 1]; };   // line[][0] は並びの数
bool g_rain_on;
// 内蔵 RAM はマイクと通信に回す（PSRAM でも描く時間は変わらない）
EXT_RAM_BSS_ATTR static Col s_col[kRainCols], s_front[kFront];
EXT_RAM_BSS_ATTR static Chunk s_chunk[kChunks];
EXT_RAM_BSS_ATTR static uint16_t s_ring[kRainCols][kRing], s_fring[kFront][kRingF], s_queue[kQueue], s_source[kSource];
static uint32_t s_shape[kRainCols], s_fshape[kFront];   // 今のマスの行の、列ごとの字の形と
static uint8_t s_info[kRainCols], s_finfo[kFront];      // 明るさ（下の 3 ビット）と役
static uint8_t s_seen[kRainCols], s_seen_n, s_fn;       // 見えるマスの列の番号（手前は s_fx の場所に s_fn 個）
static int16_t s_fx[kFront], s_focc[kChunks][2];        // 手前の字の左端と、手前の板の [左, 右)
EXT_RAM_BSS_ATTR static Span s_span[2][kChunks * (kRuns + 1)];           // 今のマスの行の、板の語の棒（奥・手前）
static int s_span_n[2], s_focc_n;
static uint8_t s_vig[kRainRows][6];             // 行ごとに、明るさの上限が 1・2・3 になる列の範囲 [左, 右) を 3 組（頭のまわりを暗くする）
static uint32_t s_dirty[(kRainRows + 31) / 32]; // 前に聞いてから、見え方の変わりうるマスの行
static uint32_t s_qr, s_qw, s_rng = 1, s_fed, s_act, s_amb;
static int s_source_n, s_source_at, s_fade, s_alpha, s_dark, s_pixels, s_rows, s_vig_hood = -1, s_step, s_cached = -1, s_fcached = -1, s_wait, s_chunk_id, s_plate_at;
static bool s_all;
static float s_acc, s_target;
static constexpr uint16_t kDark = 0x0041;       // 暗い背景の色（ほぼ黒の、深い緑）

static uint32_t rnd() { s_rng ^= s_rng << 13, s_rng ^= s_rng >> 17, s_rng ^= s_rng << 5; return s_rng; }
static int rnd(int n) { return (int)((rnd() >> 8) % (uint32_t)n); }

// 入れ物は全部、決まった大きさで最初から持つ（確保しない）
void rain_reset() {
    if (!s_pal[0][1])
        for (int c = 0; c < 8; c++)
            for (int l = 1; l <= 4; l++) s_pal[c][l] = rain_color(c, l), s_bpal[c][l] = blend(s_pal[c][l], 0, 11);   // 奥は 2/3 の明るさ
    memset(s_col, 0, sizeof s_col);
    memset(s_front, 0, sizeof s_front);
    memset(s_chunk, 0, sizeof s_chunk);
    memset(s_dirty, 0, sizeof s_dirty);
    g_rain_on = s_all = false;
    s_qr = s_qw = s_fed = s_act = s_amb = 0, s_rng = 0x2545F491, s_source_n = 0;
    s_fade = s_alpha = s_dark = 0, s_acc = s_target = 0, s_step = s_wait = s_plate_at = 0, s_cached = s_fcached = -1;
}

// 頭のまわりを暗くする（字が顔の輪郭にかからないように）。楕円を 3 段に広げ、内側ほど明るさの上限を下げる
static void vignette(bool hood) {
    s_vig_hood = hood, s_all = true, s_cached = s_fcached = -1;
    const float cx = kFaceCx, cy = kFaceCy + (hood ? -6 : 0) * kFaceScale, rx = (hood ? 118 : 122) * kFaceScale, ry = (hood ? 118 : 96) * kFaceScale;
    static constexpr float kGrow[3] = {1.0f, 1.12f, 1.24f};
    for (int r = 0; r < kRainRows; r++)
        for (int k = 0; k < 3; k++) {
            const float y = (r * kRainPitch + 2 - cy) / (ry * kGrow[k]), w = 1 - y * y;
            int a = 0, b = 0;
            if (w > 0) {
                float x = 1;   // sqrt(w) を、平方根の関数なしで（ニュートン法）
                for (int i = 0; i < 5; i++) x = 0.5f * (x + w / x);
                const float half = rx * kGrow[k] * x;
                a = (int)((cx - half - kOx) / kRainPitch), b = (int)((cx + half - kOx) / kRainPitch) + 1;
                a = a < 0 ? 0 : a, b = b > kRainCols ? kRainCols : b;
            }
            s_vig[r][k * 2] = (uint8_t)a, s_vig[r][k * 2 + 1] = (uint8_t)b;
        }
}
static int cap_at(const uint8_t *v, int c) { return c >= v[0] && c < v[1] ? 1 : c >= v[2] && c < v[3] ? 2 : c >= v[4] && c < v[5] ? 3 : 4; }   // 奥の列 c の明るさの上限

void face3d_think_feed(const jsg *g, int n) {
    if (!g_rain_on) return;
    for (int i = 0; i < n; i++) s_queue[s_qw++ % kQueue] = pack(g[i]);
    if (s_qw - s_qr > kQueue - 64) s_qr = s_qw - (kQueue - 64);   // 速すぎる分は、古いほうから捨てる
    s_fed += n;
}

void face3d_think_source(const jsg *g, int n) {
    s_source_n = n < kSource ? n : kSource, s_source_at = 0;
    for (int i = 0; i < s_source_n; i++) s_source[i] = pack(g[i]);
}

FaceThink face3d_think_stats() { return {s_pixels, s_rows}; }

// 列を 1 本出す（big は手前の層）。手前の列は、ほかの手前の列のとなりには置かない
__attribute__((noinline, noclone)) static void spawn(int from, int big) {
    const int n = big ? kFront : kRainCols, rows = big ? kFrontRows : kRainRows, x = rnd(kFrontCols);
    Col *const cols = big ? s_front : s_col;
    int c = rnd(n), tries = 0;
    while (tries < n && cols[c % n].flags & LIVE) c++, tries++;
    if (tries == n) return;
    for (const Col &o : s_front)
        if (big && o.flags & LIVE && o.x - x < 2 && x - o.x < 2) return;
    c %= n;
    Col &k = cols[c];
    k = {};
    k.flags = (uint8_t)(1 | from << 2), k.x = (uint8_t)x;
    // 届いた字は、切れ目か most 字まで（短く切って、届く速さだけ列が増える）
    const int most = from == 0 ? (big ? 4 + rnd(8) : 8 + rnd(16)) : rows / 3 + rnd(rows / 3);
    if (from == 0) {
        k.src = (uint16_t)s_qr;   // 届いた字の通し番号（下 16 ビット）
        while (s_qr != s_qw && k.left < most) {
            if (s_queue[s_qr++ % kQueue] == kBreak) break;
            k.left++;
        }
    } else if (from == 1 && s_source_n) {
        k.src = (uint16_t)(s_source_at = (s_source_at + rnd(s_source_n)) % s_source_n);   // くり返す字は、毎回違うところから
        while (k.left < most && s_source[(s_source_at + k.left) % s_source_n] != kBreak) k.left++;
    } else k.flags = 1 | 2 << 2, k.left = (uint8_t)most;
    k.head = (int8_t)((rnd(3) ? rnd(rows * 2 / 3) : -rnd(3)) - 1);   // 多くは途中の高さから降り出す
    k.speed = (uint16_t)(big ? 230 + rnd(200) : 150 + rnd(180));     // 手前は画素で約 2.5 倍速い
    k.trail = (uint8_t)(big ? rows / 6 + rnd(4) * (rows / 3 - rows / 6) / 3 : rows / 4 + rnd(4) * (kRing - rows / 4) / 3);
    memset(big ? s_fring[c] : s_ring[c], 0, (big ? kRingF : kRing) * sizeof s_ring[0][0]);
}

__attribute__((noinline)) static uint16_t next_glyph(Col &k) {
    if ((k.flags & LIVE) != 1 || !k.left) return k.flags = (uint8_t)((k.flags & ~LIVE) | 2), 0;
    k.left--;
    const int from = k.flags >> 2 & 3;
    if (from == 0) return (uint16_t)((uint16_t)s_qw - k.src) > kQueue ? k.left = 0, 0 : s_queue[k.src++ % kQueue];   // 輪で上書きされた字は使わない
    if (from == 1) return s_source[k.src++ % s_source_n];
    static constexpr uint8_t kFam[8] = {T_KANJI, T_KANJI, T_KATA, T_KATA, T_HIRA, T_ASCII, T_ASCII, T_SYMBOL};
    return rnd(9) ? (uint16_t)(kFam[rnd(8)] << 10 | rnd(1024)) : 0;
}

// 明るさ（1〜4）。頭からの距離 d と尾の長さの比だけで決まる（どの列も同じ形の傾き）。割り算はしない
static int level(const Col &k, int d) {
    if (d == 0) return (k.flags & LIVE) == 1 ? 4 : 3;
    return d * 4 < k.trail ? 3 : d * 2 < k.trail ? 2 : 1;
}

__attribute__((noinline)) static void mark_rows(int lo, int hi, int big = 0) {   // マスの行 [lo, hi]（big なら手前の行。奥の 2 行ずつ）の見え方が変わりうる
    lo <<= big, hi = (hi << big) + big;
    lo = lo < 0 ? 0 : lo, hi = hi >= kRainRows ? kRainRows - 1 : hi;
    for (int r = lo; r <= hi; r++) s_dirty[r >> 5] |= 1u << (r & 31);
}

// ---------- コードの板 ----------
static bool is_code(uint16_t g) { return g != kBreak && g >> 13; }   // コードの字（空きも役を持つ）。地の文の字は役 0

// 届いた字の頭が、コードの 1 行で、その終わり（切れ目）まで届いていれば、板の行の形にして取り出す
static bool take_line(uint8_t *line) {
    uint32_t at = s_qr;
    while (at != s_qw && s_queue[at % kQueue] == kBreak) at++;
    if (at == s_qw || !is_code(s_queue[at % kQueue])) return false;
    uint32_t end = at;
    while (end != s_qw && end - at < 64 && s_queue[end % kQueue] != kBreak) end++;
    if (end == s_qw && end - at < 64 && s_wait++ < 6) return false;   // 行の続きを少し待つ
    s_wait = 0;
    int n = 0, cells = 0;
    for (uint32_t i = at; i != end && cells < kChunkMax * kRainPitch / kChar; i++, cells++) {
        const uint16_t g = s_queue[i % kQueue];
        const int cls = g & 0x1FFF ? g >> 13 : 0, ch = g & 1023, last = n ? line[n] : 0;
        const int sub = cls == JSC_PUNCT ? (ch == '.' ? 1 : ch == '=' ? 2 : 3) : 0;   // 印: . = 引数
        if (n && last >> 5 == cls && (last & 31) < 31 && (!sub || (sub == 3 && (last & 31) >= 2))) line[n]++;
        else if (n < kRuns) line[++n] = (uint8_t)(cls << 5 | (sub ? sub - 1 : 0));
        else break;
    }
    line[0] = (uint8_t)n, s_qr = end;
    return true;
}

static void chunk_step() {
    uint8_t line[kRuns + 1];
    for (int lines = 0; lines < 2 && take_line(line); lines++) {   // 新しい行を、開いている板の下に足す。なければ（前の板から少し間をあけて）板を出す
        Chunk *k = nullptr;
        for (Chunk &c : s_chunk) k = c.open && c.added < c.most && c.top + c.n < (c.big ? kFrontRows : kRainRows) - 1 ? &c : k;
        int other = -1;   // 見えている板の層
        for (const Chunk &c : s_chunk) other = c.n ? c.big : other;
        for (Chunk &c : s_chunk)
            if (!k && !c.n && s_step >= s_plate_at) {
                const int big = other >= 0 ? !other : !rnd(4), cols = big ? kFrontCols : kRainCols, w = cols / 6 + rnd(cols / 6 + 1), room = (cols - w) * 2 / 5;
                k = &c, *k = {};
                k->open = 1, k->big = (uint8_t)big, k->w = (uint8_t)w, k->most = (uint8_t)(3 + rnd(kLines - 2)), k->id = (uint8_t)++s_chunk_id;
                k->speed = (uint8_t)(big ? 170 + rnd(80) : 100 + rnd(80)), k->top = (int8_t)rnd((big ? kFrontRows : kRainRows) / 3);
                k->c0 = (uint8_t)(rnd(2) ? rnd(room + 1) : cols - w - rnd(room + 1));   // 左か右に寄せる（真ん中の顔に、縁だけかかってよい）
                s_plate_at = s_step + rnd(kRainSteps * 2);
            }
        if (!k) continue;   // 板が足りないか、間をあけている: この行は流さない
        if (k->n == k->most) k->first = (uint8_t)((k->first + 1) % kLines), k->n--, k->top++;   // いっぱいなら、いちばん古い行を消す
        memcpy(k->line[(k->first + k->n++) % kLines], line, sizeof line);
        k->typed = 0, k->idle = 0, k->added++;
        for (Chunk &c : s_chunk) c.open = &c == k ? c.open : 0;   // ほかの板は閉じる
    }
    for (Chunk &k : s_chunk) {
        if (!k.n) continue;
        mark_rows(k.top, k.top + k.n, k.big);
        k.typed = (uint8_t)(k.typed + 5 < 250 ? k.typed + 5 : 250);   // 1 回に 5 字ずつ打ち込む
        if (k.open && ++k.idle > kRainSteps * 2) k.open = 0;      // 2 秒、行が来なければ閉じる
        if (!k.open && !(s_step & 3)) k.first = (uint8_t)((k.first + 1) % kLines), k.n--, k.top++;   // 閉じた板は、上の行から消える
        unsigned f = k.frac + k.speed;
        k.top = (int8_t)(k.top + (f >> 8)), k.frac = (uint8_t)f;
        if (k.top >= (k.big ? kFrontRows : kRainRows)) k.n = 0;
        mark_rows(k.top, k.top + k.n, k.big);
    }
}

// 列の頭を進め、入ったマスにだけ字を置く
__attribute__((noinline, noclone)) static void advance(Col &k, uint16_t *ring, int mask, int big, uint32_t boost) {
    if (!(k.flags & LIVE)) return;
    const int h0 = k.head;
    uint32_t frac = k.frac + (k.speed * boost >> 8);
    for (; frac >= 256; frac -= 256) {
        k.head++;
        const uint16_t g = next_glyph(k);
        ring[k.head & mask] = g == kBreak ? 0 : g;
        if (g == kBreak) k.flags = (uint8_t)((k.flags & ~LIVE) | 2);
    }
    k.frac = (uint8_t)frac;
    const int h1 = k.head, t = k.trail;
    if (h1 != h0) {   // 明るさの段の境目（頭、頭の次、尾の 1/4・1/2、尾の端）が通った行
        const int edge[5] = {0, 1, (t + 3) / 4, (t + 1) / 2, t};
        for (int b : edge) mark_rows(h0 - b + 1, h1 - b, big);
    }
    if (h1 - t >= (big ? kFrontRows : kRainRows)) k.flags = 0;
}

static void step() {
    s_step++;
    const int alpha = s_alpha, dark = s_dark;
    s_fade += s_target > 0 ? (s_fade < kFadeSteps) : -(s_fade > 0);
    const float f = (float)((s_fade * 4 + kFadeSteps - 1) / kFadeSteps) / 4, e = f * f * (3 - 2 * f);   // 出る・消えるは 4 段だけ（全部の行を描き直すのは 4 回）
    s_alpha = (int)(32 * e + 0.5f), s_dark = (int)(27 * e + 0.5f);
    if (s_alpha != alpha || s_dark != dark) s_all = true;   // 背景の暗さが変わると、全部の行が変わる
    if (!s_fade && s_target <= 0) {   // 消えきった。背景を元に戻す
        g_rain_on = false, s_all = true;
        memset(s_col, 0, sizeof s_col);
        memset(s_front, 0, sizeof s_front);
        memset(s_chunk, 0, sizeof s_chunk);
        return;
    }
    s_act = s_act - (s_act >> 3) + s_fed, s_fed = 0;   // 届く速さ（字 / 回）をならしたものの 8 倍
    const uint32_t boost = 256 + (s_act < 256 ? s_act : 256);   // 届くほど速く、最大 2 倍
    if (s_target > 0) {
        chunk_step();
        for (int n = 0, want = 1 + (int)((s_qw - s_qr) / 12); n < want && n < 6; n++) {
            while (s_qr != s_qw && s_queue[s_qr % kQueue] == kBreak) s_qr++;
            if (s_qr == s_qw || is_code(s_queue[s_qr % kQueue])) break;   // コードの行（の続きを待っている間）は、列に取らない
            spawn(0, !rnd(5));   // 5 つに 1 つは手前に
        }
        // 何も届かなくても、くり返す字で静かに降らせる（奥の列の 6 割ほど。届いている間は少なめ）。手前は 3 回に 1 回試す
        const int life = (kRainRows * 2 / 3 + kRainRows / 4 + kRainRows / 6) * 256 / 240;   // 奥の 1 列が消えるまでの回数
        s_amb += (uint32_t)(kRainCols * 256 * 60 / 100 / life) * (512 - (s_act < 256 ? s_act : 256)) >> 9;
        while (s_amb >= 256) s_amb -= 256, spawn(s_source_n ? 1 : 2, 0);
        if (!rnd(3)) spawn(s_source_n ? 1 : 2, 1);
    }
    for (int c = 0; c < kRainCols; c++) advance(s_col[c], s_ring[c], kRing - 1, 0, boost);
    for (int c = 0; c < kFront; c++) advance(s_front[c], s_fring[c], kRingF - 1, 1, boost);
}

void rain_update(float think, bool hood, float dt) {
    s_pixels = 0;
    if (think <= 0 && !g_rain_on) return;   // 使わない間は何もしない
    if (!g_rain_on) g_rain_on = true, s_fade = 0, s_acc = 1.0f / kRainSteps;   // すぐに 1 回動かす
    s_target = think;
    if (hood != s_vig_hood) vignette(hood);
    for (s_acc += dt; s_acc >= 1.0f / kRainSteps && g_rain_on; s_acc -= 1.0f / kRainSteps) step(), s_cached = s_fcached = -1;
}

void rain_changed(int *y0, int *y1) {
    int lo = kFaceH, hi = 0, rows = 0;
    if (s_all) lo = 0, hi = kFaceH, rows = kRainRows;
    else
        for (int r = 0; r < kRainRows; r++)
            if (s_dirty[r >> 5] >> (r & 31) & 1) {
                rows++;
                lo = lo < r * kRainPitch ? lo : r * kRainPitch, hi = r * kRainPitch + 5;
            }
    s_rows = rows * 5;
    s_all = false;
    memset(s_dirty, 0, sizeof s_dirty);
    if (lo >= hi) return;
    if (*y0 >= *y1) *y0 = lo, *y1 = hi;
    else *y0 = *y0 < lo ? *y0 : lo, *y1 = *y1 > hi ? *y1 : hi;
}

uint16_t rain_bg(uint16_t c) { return blend(c, kDark, s_dark); }

static inline void put(uint16_t *px, uint16_t k) { *px = s_alpha >= 32 ? k : blend(*px, k, (uint32_t)s_alpha); }

// 板の i 行目の語の棒を、その層の s_span に足す（手前の板は、幅も字も 2 倍）
static void plate_spans(const Chunk &k, int i, const uint8_t *v) {
    const int big = k.big, d = k.n - 1 - i, slot = (k.first + i) % kLines, lv = d == 0 ? 3 + k.open : d * 2 < kLines ? 3 : d < kLines - 2 ? 2 : 1;
    const int ch = kChar << big, left = (big ? kOxF : kOx) + k.c0 * (kRainPitch << big), x1 = left + k.w * (kRainPitch << big);
    const int typed = d == 0 && left + k.typed * ch < x1 ? left + k.typed * ch : x1, cap = cap_at(v, (left - kOx) / kRainPitch);
    const uint8_t *line = k.line[slot];
    Span *const out = s_span[big];
    int &n = s_span_n[big], x = left;
    for (int q = 1; q <= line[0] && x < typed; q++) {
        const int c = (line[q] & 31) + 1, cls = line[q] >> 5, mark = cls == JSC_PUNCT;
        uint32_t h = ((uint32_t)k.id << 16 | slot << 8 | q) * 0x9E3779B1u;
        h ^= h >> 15;
        const int form = mark ? (c == 1 ? B_DOT : c == 2 ? B_EQ : B_ARGS) : cls == JSC_IDENT ? (int)(h % 3) : cls == JSC_STRING ? B_STR : B_WORD;
        const int pre = (form == B_DOT || form == B_ARGS) << big;   // . と引数の前は 1 点あける
        const int w = (!cls ? (q == 1 ? c * 2 * kChar : kChar) : form == B_DOT ? 1 : form == B_EQ ? 3 : form == B_ARGS ? (c - 2) * kChar : c * kChar) << big;
        const int x0 = x + pre, end = x0 + w < typed ? x0 + w : typed;   // 行頭の空きは字下げ（広く）
        if (cls && end > x0) out[n++] = {(int16_t)x0, (uint8_t)(end - x0), (uint8_t)((lv < cap ? lv : cap) | cls << 3), (uint8_t)form, (uint8_t)(h >> 8)};
        x = x0 + w + ((form == B_DOT) << big);
    }
    if (d == 0 && k.open && x < x1) out[n++] = {(int16_t)(x < typed ? x : typed), (uint8_t)ch, 4, B_CURSOR, 0};   // 打ち込んでいる場所
}

// 奥のマスの行 r の、列ごとの字の形と明るさ（字の種から、ここで作る）と、奥の板の棒
static void cache_row(int r) {
    s_cached = r;
    const uint8_t *v = s_vig[r];
    memset(s_info, 0, sizeof s_info);
    for (int c = 0; c < kRainCols; c++) {
        const Col &k = s_col[c];
        const int d = k.head - r;
        if (!(k.flags & LIVE) || d < 0 || d >= k.trail) continue;
        const uint16_t t = s_ring[c][r & (kRing - 1)];
        if (!(t & 0x1FFF) || !(s_shape[c] = shape(t))) continue;
        const int cap = cap_at(v, c), lv = level(k, d);
        s_info[c] = (uint8_t)((lv < cap ? lv : cap) | (t >> 13) << 3);
    }
    s_span_n[0] = 0;
    for (const Chunk &k : s_chunk) {   // 奥の板の行: 板の幅の列の字を消し、語の棒を並べる
        const int i = r - k.top;
        if (!k.n || k.big || i < 0 || i >= k.n) continue;
        memset(s_info + k.c0, 0, k.w);
        plate_spans(k, i, v);
    }
    s_seen_n = 0;
    for (int c = 0; c < kRainCols; c++)
        if (s_info[c]) s_seen[s_seen_n++] = (uint8_t)c;
}

// 手前のマスの行 rf の字と、手前の板（その下の手前の字は描かない）
static void cache_front(int rf) {
    s_fcached = rf, s_fn = 0, s_span_n[1] = 0, s_focc_n = 0;
    const uint8_t *v = s_vig[rf * 2];
    for (const Chunk &k : s_chunk) {
        const int i = rf - k.top, x0 = kOxF + k.c0 * kBig;
        if (!k.n || !k.big || i < 0 || i >= k.n) continue;
        s_focc[s_focc_n][0] = (int16_t)x0, s_focc[s_focc_n++][1] = (int16_t)(x0 + k.w * kBig);
        plate_spans(k, i, v);
    }
    for (int i = 0; i < kFront; i++) {
        const Col &k = s_front[i];
        const int d = k.head - rf, x = kOxF + k.x * kBig;
        if (!(k.flags & LIVE) || d < 0 || d >= k.trail) continue;
        bool under = false;
        for (int j = 0; j < s_focc_n; j++) under |= x + kBig > s_focc[j][0] && x < s_focc[j][1];
        const uint16_t t = s_fring[i][rf & (kRingF - 1)];
        if (under || !(t & 0x1FFF) || !(s_fshape[s_fn] = shape(t))) continue;
        const int cap = cap_at(v, (x + 5 - kOx) / kRainPitch), l = level(k, d), lv = l + (l < 3);   // 手前は、いちばん暗い段を使わない
        s_fx[s_fn] = (int16_t)x, s_finfo[s_fn++] = (uint8_t)((lv < cap ? lv : cap) | (t >> 13) << 3);
    }
}

static inline uint32_t wide(uint32_t d) {   // 5 点を 10 画素に（点 i を 2i と 2i + 1 に）
    d = (d | d << 4) & 0x0F0F, d = (d | d << 2) & 0x3333, d = (d | d << 1) & 0x5555;
    return d | d << 1;
}
static inline void add(uint32_t *w, uint32_t &used, int x, uint32_t dots) {   // x からの点を、32 画素ずつのビット列に
    const int s = x & 31;
    w[x >> 5] |= dots << s, used |= 1u << (x >> 5);
    if (s && dots >> (32 - s)) w[(x >> 5) + 1] |= dots >> (32 - s), used |= 2u << (x >> 5);
}
static void hide(uint32_t *m, int a, int b) {   // 画素 [a, b) のビットを立てる
    a = a < 0 ? 0 : a, b = b > kFaceW ? kFaceW : b;
    for (int e; a < b; a = e) {
        e = (a | 31) + 1 < b ? (a | 31) + 1 : b;
        m[a >> 5] |= (e - a >= 32 ? ~0u : (1u << (e - a)) - 1) << (a & 31);
    }
}

// 板の棒の、マスの中の sub 行目（1〜3）。hid の画素は塗らない
__attribute__((noinline, noclone)) static void draw_spans(int big, int sub, uint16_t *row, const uint32_t *hid) {
    for (int i = 0; i < s_span_n[big]; i++) {
        const Span &p = s_span[big][i];
        const uint32_t h = (p.seed + 1u) * 0x9E3779B1u, top = sub == 1, mid = sub == 2, bot = sub == 3, w = p.w >> big;
        uint32_t skip;   // 塗らない点（ビット x & 31）
        switch (p.form) {
        case B_WORD: skip = top ? h & h >> 5 : bot ? h >> 3 & h >> 11 & h >> 17 : 0; break;   // ふつうの語: 上と下の縁にまばらな欠け
        case B_SNAKE: skip = bot ? 0 : 1u << (w / 3 & 31) | 1u << (w * 2 / 3 & 31) | (top ? h & h >> 5 : 0); break;   // 下の線だけでつなぐ
        case B_CAMEL: skip = top ? (1u << (w / 2 & 31)) - 1 : 0; break;   // 前半を低く
        case B_STR: skip = top ? ~(1u | 1u << ((w - 1) & 31)) : 0; break;    // 両端のひげ
        case B_DOT: skip = bot ? 0 : ~0u; break;
        case B_EQ: skip = mid ? ~0u : 0; break;
        case B_ARGS: skip = mid ? 0 : ~0u; break;
        default: skip = 0;
        }
        const uint16_t k = (big ? s_pal : s_bpal)[p.info >> 3][p.info & 7];
        for (int x = 0; x < p.w; x++) {
            const int at = p.x0 + x;
            if (!(skip >> (x >> big & 31) & 1) && !(hid[at >> 5] >> (at & 31) & 1)) put(row + at, k), s_pixels++;
        }
    }
}

void rain_row(int y, uint16_t *row) {
    if (!s_alpha) return;
    const int r = y / kRainPitch, gy = y - r * kRainPitch, rf = r >> 1, gf = y - rf * kBig;   // 行ごとに 1 回（画素ごとの割り算はしない）
    static uint32_t bits[8][kWords], hid[kWords];   // 奥と手前の明るさ 1〜4 ごとの、この行の字の点（32 画素ずつ）と、手前に隠れる奥の画素
    static constexpr uint32_t kNone[kWords] = {};
    uint32_t used[8] = {};             // 使った語の印（使った語だけ、塗ったあとで 0 に戻す）
    const bool front = rf < kFrontRows, back = gy < 5 && r < kRainRows;
    if (front) {
        if (rf != s_fcached) cache_front(rf);
        for (int j = 0; j < s_focc_n; j++) hide(hid, s_focc[j][0], s_focc[j][1]);
        for (int i = 0; i < s_fn; i++) {
            const int x = s_fx[i], lv = s_finfo[i] & 7, cls = s_finfo[i] >> 3;
            hide(hid, x - 1, x + kBig - 1);
            const uint32_t dots = gf < 10 ? wide(s_fshape[i] >> (gf >> 1) * 5 & 31) : 0;
            if (cls)   // コードの字は、役の色（少ないので、点ごとに置く）
                for (uint32_t b = dots; b; b &= b - 1) put(row + x + __builtin_ctz(b), s_pal[cls][lv]), s_pixels++;
            else if (dots) add(bits[3 + lv], used[3 + lv], x, dots);
        }
    }
    if (back) {
        if (r != s_cached) cache_row(r);
        for (int i = 0; i < s_seen_n; i++) {
            const int c = s_seen[i], info = s_info[c], x = kOx + c * kRainPitch;
            const uint32_t dots = s_shape[c] >> (gy * 5) & 31;
            if (!dots) continue;
            if (info >> 3)
                for (uint32_t b = dots; b; b &= b - 1) {
                    const int at = x + __builtin_ctz(b);
                    if (!(hid[at >> 5] >> (at & 31) & 1)) put(row + at, s_bpal[info >> 3][info & 7]), s_pixels++;
                }
            else add(bits[(info & 7) - 1], used[(info & 7) - 1], x, dots);
        }
    }
    for (int g = 0; g < 8; g++) {   // 奥（隠れる画素を除く）、奥の板、手前の順に塗る
        const uint32_t *const mask = g < 4 ? hid : kNone;
        const uint16_t k = (g < 4 ? s_bpal : s_pal)[0][(g & 3) + 1];
        for (uint32_t u = used[g]; u; u &= u - 1) {
            const int i = __builtin_ctz(u);
            for (uint32_t b = bits[g][i] & ~mask[i]; b; b &= b - 1) put(row + i * 32 + __builtin_ctz(b), k), s_pixels++;
            bits[g][i] = 0;
        }
        if (g == 3 && back && gy >= 1 && gy <= 3) draw_spans(0, gy, row, hid);   // 板の塊は、マスの中の 1〜3 行目
    }
    if (front && gf >= 2 && gf < 8) draw_spans(1, gf >> 1, row, kNone);
    memset(hid, 0, sizeof hid);
}
