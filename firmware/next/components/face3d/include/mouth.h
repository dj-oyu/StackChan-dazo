// 口パクの変形。表情（face3d_data.cpp の kPoses）が決めた口の形に、どの表情でも同じ 1 つの式で掛ける（face3d.cpp の draw_mouth）。
// 全部 0 なら何も変えない。だから笑った口は笑ったまま、への字はへの字のまま「あいうえお」を言う。音ごとの違いは、下の表の数だけ
#pragma once

struct FaceMouth {
    float open;     // あごの開き 0..1
    float wide;     // 横の幅 -1..1（正で引く = い、負ですぼめる = う）
    float round;    // 丸さ 0..1（上の線も丸くふくらむ = お・う）
    float press;    // 唇を合わせる 0..1（笑って開いている口も閉じる = ま行・ん）
    float teeth;    // 上の歯の見え方 0..1（い・え・さ行）
    float tongue;   // 舌を上げる 0..1（ら行・た行・な行）
};

// 音の口の形。MOUTH_REST は黙っているとき（表情の口のまま）
enum MouthShape { MOUTH_REST, MOUTH_A, MOUTH_I, MOUTH_U, MOUTH_E, MOUTH_O, MOUTH_N, MOUTH_M, MOUTH_S, MOUTH_R, MOUTH_W, MOUTH_SHAPES };
inline constexpr FaceMouth kMouths[MOUTH_SHAPES] = {
    //  open   wide  round  press  teeth tongue
    {0,     0,     0,     0,     0,    0},
    {1,     0.12f, 0,     0,     0.25f, 0},     // あ: 大きく縦に
    {0.3f,  0.8f,  0,     0.45f, 0.9f,  0},     // い: 横に引いて、歯が見える
    {0.45f, -0.65f, 1,    0.8f,  0,     0},      // う: 小さくすぼめる
    {0.58f, 0.45f, 0,     0.2f,  0.6f,  0.2f},  // え: 横に広く、半分開く
    {0.8f,  -0.5f, 0.9f,  0.5f,  0,     0},     // お: 縦長の丸
    {0.06f, 0,     0,     0.85f, 0,     0},     // ん・っ: ほとんど閉じる
    {0,     -0.1f, 0,     1,     0,     0},     // ま・ば・ぱ行: 唇を合わせる
    {0.32f, 0.5f,  0,     0.6f,  1,     0},     // さ・ざ・ちゃ行: 歯を合わせた口
    {0.55f, 0.1f,  0,     0.2f,  0.35f, 1},     // ら・た・な行: 舌が上がる
    {0.3f,  -0.7f, 0.9f,  0.9f,  0,     0},     // わ・ふ: すぼめてから開く
};

inline FaceMouth mouth_mix(const FaceMouth &a, const FaceMouth &b, float t) {   // a から b へ t（0..1）だけ寄せる
    return {a.open + (b.open - a.open) * t, a.wide + (b.wide - a.wide) * t, a.round + (b.round - a.round) * t,
            a.press + (b.press - a.press) * t, a.teeth + (b.teeth - a.teeth) * t, a.tongue + (b.tongue - a.tongue) * t};
}
