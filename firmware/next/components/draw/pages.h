// 測ったかたまりの列を、ページに分ける。切れ目を全部比べて、空きとちぎれ方がいちばんましな分け方を選ぶ
#pragma once

// かたまりは、ここより細かくは切らない部分。詰めたとき・普通・広げたとき・枠の中まで広げたとき（詰め具合 t が -1、0、1、2）の、上の端と下の端を測っておく
constexpr int kPieces = 800, kFits = 4;
struct Piece {
    float at[kFits], end[kFits];
    float again[kFits];   // ここからページを始めるとき、前に足すもの（表の見出し）の高さ
    float cost;           // この前でページを替えるときの損。小さいほど切れ目に向く
    int bytes;            // IR の見積もり
    bool picture;         // 絵の窓
};
constexpr float kNever = 1e4f;   // ここでは切らない
struct PageFit {
    int first;            // 初めのかたまり
    float t;              // 詰め具合
};
struct PlanWork { float best[kPieces + 1]; int next[kPieces + 1]; };
// height はページの中の使える高さ、bytes は 1 ページの IR の上限、pictures は絵の上限。損の合計を返す（ページより大きなかたまりがあれば kNever 以上）。page は most 個まで書き、pages に全部の数
float plan_pages(const Piece *piece, int n, float height, int bytes, int pictures, PlanWork &w, PageFit *page, int most, int *pages);
