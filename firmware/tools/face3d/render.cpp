// PC で顔を描いて PPM に書く。実機と同じ agent/components/face3d を、同じ行数ずつの帯で描く。
//   zig c++ -std=c++17 -O2 -I../../agent/components/face3d/include -I../../agent/components/jscan/include render.cpp ../../agent/components/face3d/*.cpp -o render.exe
//   render . bands   帯の高さ・描画順を変えても絵が一致するか検査
//   render <出力フォルダー> angles   可動範囲の端と途中で輪郭を比べる
//   render . bench   更新と全帯の描画の CPU 時間（液晶転送を除く）
//   render <出力フォルダー> sheet   表情 12 種（普段の姿とフード姿）と、向き・口・まばたき・電池・暗くなるエモートの見本
//   render <出力フォルダー> morph   表情から表情への移り変わり（全部の組み合わせ）と、まばたき・口・暗くなるエモートに飛びがないかの検査
//   render <出力フォルダー> hands   手のしぐさ 9 種と、構え（FISTS）からの突きの 4 こま
//   render <出力フォルダー> marks   漫符 7 種（表情と組み合わせて）と、動きの途中のこま
//   render <出力フォルダー> mouths  口パクの形（表情 12 種 × 音の口 11 種）
//   render <出力フォルダー> charge  電池の目盛りに重ねる充電の印（残量・向き・フードを変えて）
//   render <出力フォルダー> partial face3d_changed_rows の行だけ描き直した絵が、毎回全部描いた絵と同じかの検査
#include <time.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "face3d.h"

static uint16_t s_frame[kFaceW * kFaceH];
static int s_max_verts, s_max_tris;
static const char *kNames[FACE_EMOTIONS] = {"neutral", "happy", "angry", "sad", "doubt", "sleepy",
                                            "smirk_l", "smirk_r", "pout_l", "pout_r", "grin_l", "grin_r"};

static void paint() {
    FaceStats st = face3d_stats();
    if (st.vertices > s_max_verts) s_max_verts = st.vertices;
    if (st.triangles > s_max_tris) s_max_tris = st.triangles;
    if (st.full) { puts("頂点か三角形の入れ物が足りない（kMaxVerts / kMaxTris）"); exit(1); }
    for (int y = 0; y < kFaceH; y += kFaceBandRows) face3d_band(y, kFaceBandRows, s_frame + y * kFaceW);
}

// 表情が移りきるまで待つ。呼吸の 1 周（2π / 2.1 秒）ちょうどを進めるので、上下のずれは 0 になる
static void settle(FaceInput in) {
    face3d_init();
    for (int i = 0; i < 40; i++) face3d_update(in, 2 * 3.14159265f / 2.1f / 40);
    paint();
}

static void write(const char *dir, const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", kFaceW, kFaceH);
    for (uint16_t p : s_frame) {
        unsigned char c[3] = {(unsigned char)((p >> 11) * 255 / 31), (unsigned char)(((p >> 5) & 63) * 255 / 63),
                              (unsigned char)((p & 31) * 255 / 31)};
        fwrite(c, 1, 3, f);
    }
    fclose(f);
    printf("%-14s 頂点 %4d 三角形 %4d\n", name, face3d_stats().vertices, face3d_stats().triangles);
}

static void save(const char *dir, const char *name, FaceInput in) {
    settle(in);
    write(dir, name);
}

static int channel_diff(uint16_t a, uint16_t b) {
    int r = abs((a >> 11) - (b >> 11)), g = abs(((a >> 5) & 63) - ((b >> 5) & 63)) / 2, bl = abs((a & 31) - (b & 31));
    return r > g ? (r > bl ? r : bl) : (g > bl ? g : bl);
}

// 隣り合う絵の差を見る。形や色が連続なら、大きく変わる画素は輪郭の数十個だけ。
// しきい値で急に出たり消えたりする部品があると、その瞬間だけ跳ね上がる
static constexpr int kLimit = 60, kMouthLimit = 80;   // 口は、小さい舌（45 画素）を出さない分の段を許す。60 ms で動く途中なので見えない
struct Worst { int pixels, at; };
// 頭が傾くと、細かい柄だけでも多くの画素が変わる。そこで、多く変わった 1 ms を 16 に刻み直す。
// 続いた動きなら刻むほど減り、本当に飛んでいれば減らない
static constexpr int kSplit = 16, kJump = 30;

static void step(Worst &w, int at, const FaceInput &in, float dt) {
    static uint16_t prev[kFaceW * kFaceH];
    memcpy(prev, s_frame, sizeof prev);
    face3d_update(in, dt);
    paint();
    int n = 0;
    for (int i = 0; i < kFaceW * kFaceH; i++) n += channel_diff(prev[i], s_frame[i]) >= 8;   // 4 分の 1 以上
    if (n > w.pixels) w = {n, at};
}

static int morph(FaceInput in) {
    int bad = 0, pairs = 0;
    Worst all = {}, fine = {}, other = {};
    for (int hood = 0; hood < 2; hood++) {
        in.hood = hood;
        const char *wear = hood ? "フード" : "普段";
        for (int from = 0; from < FACE_EMOTIONS; from++)
            for (int to = 0; to < FACE_EMOTIONS; to++) {
                if (from == to) continue;
                in.emotion = (FaceEmotion)from;
                settle(in);
                in.emotion = (FaceEmotion)to;
                bool hot[601] = {};
                for (int ms = 1; ms <= 600; ms++) {
                    Worst w = {};
                    step(w, ms, in, 0.001f);
                    hot[ms] = w.pixels > kJump;
                    if (w.pixels > all.pixels) all = w;
                }
                in.emotion = (FaceEmotion)from;
                settle(in);
                in.emotion = (FaceEmotion)to;
                Worst w = {};
                for (int ms = 1; ms <= 600; ms++) {
                    if (!hot[ms]) { face3d_update(in, 0.001f); continue; }
                    paint();
                    for (int i = 0; i < kSplit; i++) step(w, ms, in, 0.001f / kSplit);
                }
                if (w.pixels > fine.pixels) fine = w;
                if (w.pixels > kJump) printf("%s %s -> %s: 1/16 ms で %d 画素（%d ms）飛んでいる\n", wear, kNames[from], kNames[to], w.pixels, w.at);
                bad += w.pixels > kJump;
                pairs++;
            }
        // まばたき・暗くなるエモートを 0 から 1 まで 1000 段階で動かす。時間は止める
        for (int e = 0; e < FACE_EMOTIONS; e++)
            for (int what = 0; what < 2; what++) {
                FaceInput k = in;
                k.emotion = (FaceEmotion)e;
                settle(k);
                Worst w = {};
                for (int i = 1; i <= 1000; i++) {
                    (what ? k.shadow : k.blink) = i / 1000.0f;
                    step(w, i, k, 0);
                }
                if (w.pixels > other.pixels) other = w;
                if (w.pixels > kLimit) printf("%s %s の%s: %d 画素（%d / 1000）飛んでいる\n", wear, kNames[e], what ? "暗転" : "まばたき", w.pixels, w.at);
                bad += w.pixels > kLimit;
            }
        // 口パク: どの表情でも、音から音へ 60 ms で移る
        for (int e = 0; e < FACE_EMOTIONS; e++) {
            FaceInput k = in;
            k.emotion = (FaceEmotion)e;
            settle(k);
            Worst w = {};
            for (int i = 0; i < MOUTH_SHAPES * MOUTH_SHAPES; i++)
                for (int j = 0; j <= 240; j++) {
                    Worst start = {};   // 組の初めは、前の組の終わりとつながっていないので数えない
                    k.mouth = mouth_mix(kMouths[i / MOUTH_SHAPES], kMouths[i % MOUTH_SHAPES], j / 240.0f);
                    step(j ? w : start, i * 1000 + j, k, 0);
                }
            if (w.pixels > other.pixels) other = w;
            if (w.pixels > kMouthLimit) printf("%s %s の口: %d 画素（%d）飛んでいる\n", wear, kNames[e], w.pixels, w.at);
            bad += w.pixels > kMouthLimit;
        }
    }
    printf("表情の組み合わせ %d 通り。大きく変わった画素は、1 ms で最大 %d、1/16 ms で最大 %d（上限 %d）\n", pairs, all.pixels, fine.pixels, kJump);
    printf("まばたき・暗転・口は最大 %d（上限 %d、口は %d）。飛び %d 件\n", other.pixels, kLimit, kMouthLimit, bad);
    return bad ? 1 : 0;
}

static void sheet(const char *dir, FaceInput base) {
    char name[48];
    for (int hood = 0; hood < 2; hood++)
        for (int e = 0; e < FACE_EMOTIONS; e++) {
            FaceInput in = base;
            in.hood = hood;
            in.emotion = (FaceEmotion)e;
            snprintf(name, sizeof name, "%s_%s", hood ? "hood" : "bare", kNames[e]);
            save(dir, name, in);
        }
    FaceInput in = base; in.yaw = -0.45f; in.gaze_x = -0.8f; save(dir, "left", in);
    in = base; in.yaw = 0.45f; in.pitch = 0.2f; in.gaze_x = 0.8f; in.gaze_y = 0.6f; save(dir, "right", in);
    in = base; in.pitch = -0.3f; in.gaze_y = -0.8f; save(dir, "up", in);
    in = base; in.mouth.open = 1; save(dir, "talk", in);
    in = base; in.mouth.open = 0.4f; save(dir, "talk_half", in);
    in = base; in.blink = 0.6f; save(dir, "blink_half", in);
    in = base; in.blink = 1; save(dir, "blink", in);
    in = base; in.battery = 0.3f; in.roll = 0.2f; save(dir, "battery_low", in);
    in = base; in.hood = true; in.emotion = FACE_SMIRK_R;
    for (int i = 1; i <= 4; i++) {
        in.shadow = i / 4.0f;
        snprintf(name, sizeof name, "shadow_%d", i);
        save(dir, name, in);
    }
    in.shadow = 0;
    in.pitch = 0.1f;    // lod の front / left / right と比べる向き
    for (int i = -1; i <= 1; i++) {
        in.yaw = 0.45f * i;
        in.pitch = i ? 0.1f : 0;
        snprintf(name, sizeof name, "cmp_%s", i < 0 ? "left" : i ? "right" : "front");
        save(dir, name, in);
    }
}

// 手のしぐさ。secs 秒ぶん 60 fps で動かしてから描く（手の姿勢は、ばねで 1 秒ほどかけて移る）
static void hands(const char *dir, FaceInput base) {
    static const char *kGestureNames[GESTURES] = {"none", "rest", "wave", "cheeks", "banzai", "fists", "chin", "cover_mouth",
                                                  "cover_eyes", "thumbs_up"};
    static const FaceEmotion kMood[GESTURES] = {FACE_NEUTRAL, FACE_NEUTRAL, FACE_HAPPY, FACE_HAPPY, FACE_HAPPY, FACE_ANGRY,
                                                FACE_DOUBT, FACE_SLEEPY, FACE_SAD, FACE_GRIN_R};
    auto run = [&](const char *name, FaceInput in, float secs) {
        face3d_init();
        for (int i = 0, n = (int)(secs * 60); i < n; i++) face3d_update(in, 1 / 60.0f);
        paint();
        write(dir, name);
    };
    char name[48];
    for (int g = GESTURE_REST; g < GESTURES; g++) {
        FaceInput in = base;
        in.gesture = (FaceGesture)g;
        in.emotion = kMood[g];
        snprintf(name, sizeof name, "hands_%d_%s", g, kGestureNames[g]);
        run(name, in, 2);
    }
    // 突きは 2.2 秒ごと: 構え 1.3 秒 → 突く 0.12 秒 → 止める 0.28 秒 → 戻す 0.5 秒（hands.cpp）
    FaceInput in = base;
    in.gesture = GESTURE_FISTS;
    in.emotion = FACE_ANGRY;
    run("punch_1_guard", in, 2.2f * 2 + 0.6f);
    run("punch_2_strike", in, 2.2f * 2 + 1.36f);
    run("punch_3_out", in, 2.2f * 2 + 1.55f);
    run("punch_4_back", in, 2.2f * 2 + 1.95f);
}

// 漫符。表情と合わせ、1.2 秒たったところ（出きったあと）を描く。0.6 秒後のこまと、フード姿も
static void marks(const char *dir, FaceInput base) {
    static const char *kMarkNames[MARKS] = {"none", "sweat", "anger", "heart", "shy", "dizzy", "sleep", "note"};
    static const FaceEmotion kMood[MARKS] = {FACE_NEUTRAL, FACE_SAD, FACE_ANGRY, FACE_HAPPY, FACE_HAPPY, FACE_DOUBT, FACE_SLEEPY, FACE_HAPPY};
    char name[48];
    for (int m = MARK_SWEAT; m < MARKS; m++)
        for (int f = 0; f < 3; f++) {   // 2 こまと、フード姿
            FaceInput in = base;
            in.hood = f == 2;
            in.mark = (FaceMark)m;
            in.emotion = kMood[m];
            in.blush = m == MARK_SHY ? 0.8f : 0;
            face3d_init();
            for (int i = 0, n = 72 + (f == 1) * 36; i < n; i++) face3d_update(in, 1 / 60.0f);
            paint();
            snprintf(name, sizeof name, "mark_%d_%s_%s", m, kMarkNames[m], f == 2 ? "hood" : f ? "b" : "a");
            write(dir, name);
        }
}

static void charge(const char *dir, FaceInput base) {
    static const char *kIcon[CHARGES] = {"none", "on", "full"};
    char name[48];
    for (int c = 0; c < CHARGES; c++)
        for (int v = 0; v < 4; v++) {   // 正面・左を見上げる・右を見下ろす・フード姿
            FaceInput in = base;
            in.charge = (FaceCharge)c;
            in.battery = c == CHARGE_ON ? 0.25f * (v + 1) : c == CHARGE_FULL ? 1 : 0.3f;
            in.yaw = v == 1 ? -0.43f : v == 2 ? 0.43f : 0, in.pitch = v == 1 ? -0.3f : v == 2 ? 0.3f : 0, in.hood = v == 3;
            snprintf(name, sizeof name, "charge_%s_%d", kIcon[c], v);
            save(dir, name, in);
        }
}

// 実機の mu のように、変わった行だけを偶数の行から 8 行ずつ描き直して液晶の代わりに重ね、毎回全部描いた絵と比べる。
// 10 fps で、しぐさ・表情・漫符・向き・暗くなるエモート・フードを順に変える
static int partial(FaceInput base) {
    static uint16_t panel[kFaceW * kFaceH];
    face3d_init();
    long mouth_rows = 0, mouths = 0;
    long rows = 0, frames = 0, bad = 0, bare_rows = 0, bare = 0;   // bare: 手を出していないこま
    for (int f = 0; f < 900; f++) {
        FaceInput in = base;
        in.gesture = (FaceGesture)(f / 60 % GESTURES);
        in.emotion = (FaceEmotion)(f / 45 % FACE_EMOTIONS);
        in.mark = (FaceMark)(f / 50 % MARKS);
        in.charge = (FaceCharge)(f / 70 % CHARGES);
        in.yaw = 0.4f * sinf(f * 0.05f), in.pitch = 0.15f * sinf(f * 0.031f), in.roll = 0.1f * sinf(f * 0.023f);
        in.mouth = kMouths[f / 3 % MOUTH_SHAPES], in.blink = f % 40 == 0 ? 1 : 0;
        in.shadow = f >= 600 && f < 660 ? (f - 600) / 60.0f : 0, in.hood = f >= 700 && f < 800;
        face3d_update(in, 0.1f);
        int y0, y1;
        face3d_changed_rows(&y0, &y1);
        paint();
        y0 -= y0 % 2;
        for (int y = y0; y < y1; y += 8) {   // ESP-Mosaico の mu の帯
            const int n = y1 - y < 8 ? y1 - y : 8;
            face3d_band(y, n, panel + y * kFaceW);
        }
        rows += y1 - y0, frames++;
        if (in.gesture == GESTURE_NONE) bare_rows += y1 - y0, bare++;
        int diff = 0;
        for (int i = 0; i < kFaceW * kFaceH; i++) diff += panel[i] != s_frame[i];
        if (diff && bad++ < 5) printf("こま %d: 違う画素 %d（描き直した行 %d〜%d）\n", f, diff, y0, y1);
        for (int k = 1; k < 3; k++) {   // 間のこまは、口だけを替える（話す間）
            face3d_mouth(mouth_mix(in.mouth, kMouths[(f / 3 + k) % MOUTH_SHAPES], 0.5f), &y0, &y1);
            for (int y = y0 -= y0 % 2; y < y1; y += 8) face3d_band(y, y1 - y < 8 ? y1 - y : 8, panel + y * kFaceW);
            mouth_rows += y1 - y0, mouths++;
            int diff = 0;
            paint();
            for (int i = 0; i < kFaceW * kFaceH; i++) diff += panel[i] != s_frame[i];
            if (diff && bad++ < 5) printf("こま %d の口 %d: 違う画素 %d（描き直した行 %d〜%d）\n", f, k, diff, y0, y1);
        }
    }
    printf("partial: %ld こま、描き直した行は平均 %.0f / %d（%.0f%%。手なしの %ld こまでは %.0f%%）、違ったこま %ld\n", frames,
           (double)rows / frames, kFaceH, 100.0 * rows / frames / kFaceH, bare, 100.0 * bare_rows / bare / kFaceH, bad);
    printf("口だけ: %ld こま、描き直した行は平均 %.0f\n", mouths, (double)mouth_rows / mouths);
    return bad ? 1 : 0;
}

// 帯を分けずに比較するための基準は、下から上へ 1 行ずつ描く（帯の続きは使えない）。
// 同じフレームを可変長の帯で描き、さらに途中の帯から描き直して比較する。
static int bands(FaceInput in) {
    alignas(4) static uint16_t reference[kFaceW * kFaceH];
    face3d_init();
    uint32_t hash = 0;
    float open = 0;
    for (int f = 0; f < 120; f++) {
        in.hood = f & 1;
        in.gesture = (FaceGesture)(f / 4 % GESTURES);
        in.emotion = (FaceEmotion)(f / 7 % FACE_EMOTIONS);
        in.mark = (FaceMark)(f / 8 % MARKS);
        in.charge = (FaceCharge)(f / 9 % CHARGES);
        in.yaw = 0.43f * sinf(f * 0.13f);
        in.pitch = 0.4f * cosf(f * 0.19f);
        open += (f % 5 * 0.25f - open) * (1 - expf(-0.05f * 28));
        in.mouth = {open, 0, 0, 0, 0, 0};
        in.shadow = f % 11 * 0.1f;
        face3d_update(in, 0.05f);
        for (int y = kFaceH - 1; y >= 0; --y) face3d_band(y, 1, reference + y * kFaceW);
        paint();
        if (memcmp(reference, s_frame, sizeof reference)) {
            printf("bands: こま %d で全画面の絵が違う\n", f);
            return 1;
        }
        for (int y = f % 13; y < kFaceH;) {
            int n = 1 + (y + f) % kFaceBandRows;
            if (n > kFaceH - y) n = kFaceH - y;
            face3d_band(y, n, s_frame + y * kFaceW);
            y += n;
        }
        if (memcmp(reference, s_frame, sizeof reference)) {
            printf("bands: こま %d で途中からの絵が違う\n", f);
            return 1;
        }
        for (uint16_t v : reference) hash = hash * 33 + v;
    }
    printf("bands: 120 こま一致、RGB565 ハッシュ %08x\n", (unsigned)hash);
    return 0;
}

// 口パク: 全部の表情 × 音の口の形
static void mouths(const char *dir, FaceInput base) {
    static const char *kShape[MOUTH_SHAPES] = {"rest", "a", "i", "u", "e", "o", "n", "m", "s", "r", "w"};
    char name[48];
    for (int e = 0; e < FACE_EMOTIONS; e++)
        for (int i = 0; i < MOUTH_SHAPES; i++) {
            FaceInput in = base;
            in.emotion = (FaceEmotion)e, in.mouth = kMouths[i];
            snprintf(name, sizeof name, "mouth_%s_%s", kNames[e], kShape[i]);
            save(dir, name, in);
        }
}

static void angles(const char *dir, FaceInput in) {
    constexpr float limit = 25 * 3.14159265f / 180;   // robot/motion.h の kFaceMax
    for (int hood = 0; hood < 2; hood++)
        for (int x = -2; x <= 2; x++)
            for (int y = -2; y <= 2; y++) {
                in.hood = hood;
                in.yaw = x * limit / 2;
                in.pitch = y * limit / 2;
                char name[64];
                snprintf(name, sizeof name, "angle_%d_%d_%d", hood, x, y);
                save(dir, name, in);
            }
}

static void bench(FaceInput in) {
    constexpr int frames = 600;
    for (int hood = 0; hood <= 1; hood++) {
        in.hood = hood;
        settle(in);
        const clock_t start = clock();
        for (int i = 0; i < frames; i++) {
            in.yaw = 0.45f * sinf(i * 0.05f);
            in.pitch = 0.2f * sinf(i * 0.031f);
            face3d_update(in, 1.0f / 30);
            paint();
        }
        printf("%dx%d %s %.1f us/frame\n", kFaceW, kFaceH, hood ? "hood" : "bare",
               (clock() - start) * 1e6 / CLOCKS_PER_SEC / frames);
    }
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    FaceInput base = {};
    base.battery = 1;
    int result = 0;
    if (!strcmp(argv[2], "bench")) bench(base);
    else if (!strcmp(argv[2], "bands")) result = bands(base);
    else if (!strcmp(argv[2], "angles")) angles(argv[1], base);
    else if (!strcmp(argv[2], "morph")) result = morph(base);
    else if (!strcmp(argv[2], "hands")) hands(argv[1], base);
    else if (!strcmp(argv[2], "partial")) result = partial(base);
    else if (!strcmp(argv[2], "marks")) marks(argv[1], base);
    else if (!strcmp(argv[2], "mouths")) mouths(argv[1], base);
    else if (!strcmp(argv[2], "charge")) charge(argv[1], base);
    else sheet(argv[1], base);
    printf("最大: 頂点 %d 三角形 %d\n", s_max_verts, s_max_tris);
    return result;
}
