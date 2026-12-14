// sanoTTS-jp の音素の番号（token_table.h）ごとの口。10 より前は、区切り（0）と文の初め・終わり・アクセントの印
#include "lips.h"

// 音素ごとの口。子音は、次の母音の口から shape へ mix だけ寄せる。口の開け閉めは、ほとんど声の大きさ（lips_loud）がするので、
// 子音の形は控えめでよい（強く寄せると、声が出ているのに口が閉じて見える時間が長くなる）。唇を合わせる音だけは閉じきる
static constexpr LipPhone kPhone[] = {
    {MOUTH_A, 1}, {MOUTH_I, 1}, {MOUTH_U, 1}, {MOUTH_E, 1}, {MOUTH_O, 1},                             // a i u e o
    {MOUTH_A, 0.5f}, {MOUTH_I, 0.5f}, {MOUTH_U, 0.5f}, {MOUTH_E, 0.5f}, {MOUTH_O, 0.5f},              // 声にならない母音（です の u など）
    {MOUTH_M, 1}, {MOUTH_N, 0.8f}, {MOUTH_N, 0.8f}, {MOUTH_N, 0.8f}, {MOUTH_N, 0.7f},                 // ん（ま行の前は唇を合わせる）、っ
    {MOUTH_N, 0.3f}, {MOUTH_I, 0.4f}, {MOUTH_W, 0.4f}, {MOUTH_N, 0.3f}, {MOUTH_I, 0.4f}, {MOUTH_W, 0.4f},   // k ky kw g gy gw
    {MOUTH_R, 0.5f}, {MOUTH_R, 0.5f}, {MOUTH_R, 0.5f}, {MOUTH_R, 0.5f},                               // t ty d dy
    {MOUTH_M, 1}, {MOUTH_M, 1}, {MOUTH_M, 1}, {MOUTH_M, 1},                                           // p py b by
    {MOUTH_S, 0.5f}, {MOUTH_S, 0.5f}, {MOUTH_S, 0.5f}, {MOUTH_S, 0.5f}, {MOUTH_S, 0.5f}, {MOUTH_S, 0.5f},   // ch ts s sh z j
    {MOUTH_W, 0.5f}, {MOUTH_N, 0.2f}, {MOUTH_I, 0.4f}, {MOUTH_W, 0.5f},                               // f h hy v
    {MOUTH_R, 0.5f}, {MOUTH_R, 0.5f}, {MOUTH_M, 1}, {MOUTH_M, 1}, {MOUTH_R, 0.45f}, {MOUTH_R, 0.45f},   // n ny m my r ry
    {MOUTH_W, 0.6f}, {MOUTH_I, 0.4f},                                                                 // w y
};
static_assert(sizeof kPhone / sizeof *kPhone == 47);
const LipPhones kSanoTtsPhones = {kPhone, 10, 47, 5, 5};
