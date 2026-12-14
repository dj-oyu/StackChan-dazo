// 本体の画面（§15.1 apps/）。状態 w を見て、今の画面を描く。
// 初期設定の画面（Telegram の準備の手順）、設定画面、キーボードと、ほかの画面の見出し
#pragma once
#include <string.h>
#include "apps/text.h"
#include "sc_core.h"

// 状態が変わるたびに呼ぶ。出すページが変わったら "ui: guide=<ページ|none>" をログに出す（QEMU のテストが見る）
// 画面を描き直すとき（ホームで顔に重ねる物が変わったときも）は true を返す。そのときは、画面の全部の帯を ui_band で描く
bool ui_show(const sc_world_t *w);
void ui_band(const Band &b);
void ui_home(const Band &b);    // ホームで、顔の上に重ねて描く（ログのマークと、出ていれば入力欄か吹き出し）
int ui_set_reply(const char *text);   // 吹き出しに出す返事を写し、ページ数を返す（出すものがなければ 0）
// 声の会話の間、顔の下の帯に出す今の段。聞いている間の細かい段は仕様にないので、main が文字起こしから写す（voice_listen_stage と同じ並び）
enum UiListen { UI_WAITING, UI_HEARING, UI_WRITING };   // 声を待っている / 声が来ている / 文字にしている
// 声の会話の画面（voiceui.cpp）。字幕のコメントは顔の上に重ね、返事の窓より先に描く。
// 声の会話なら、段の札を bottom の上（返事の窓が出ていれば、その上）に、窓のあとで描く
void voiceui_comments(const Band &b);
void voiceui_tag(const Band &b, const sc_world_t *w, int bottom);
void ui_set_listen(UiListen stage);
void ui_set_heard(const char *kana);   // 聞き取ったかな（考えている間に出す）
// 返事の窓（顔の下。ユーザー: 3 行では顔が隠れるので 2 行まで）
static constexpr int kWindowRows = 2, kWindowTop = kScreenH - kWindowRows * kLineH - 14;
// 喋っている間の字幕（docs/caption-design.md）。ニコニコ動画のコメントのように、句ごとに、画面全体の段を右から左へ流す。
// 毎回の描画の前に、読み上げている文（喋っていなければ ""）と、声がその文のどこまで来たか（0..1、0.5 秒先）と、今の時刻を渡す。
// 字幕が流れている間と、流れ切った次の 1 枚は true（画面全部を描き直して、跡を消す）
bool ui_set_caption(const char *text, float at, int64_t now_us);
static constexpr int kLanes = 9;                    // 段の数（画面全体）
static constexpr int64_t kFlowUs = 7000000;         // 1 つのコメントが画面を横切る時間（ユーザー: 6〜8 秒）
// 出てからの時間で、幅 w のコメントの左の端。右の端の外から入り、kFlowUs で左の端の外へ出る
inline int ui_comment_x(int64_t since_us, int w) { return kScreenW - (int)((kScreenW + w) * since_us / kFlowUs); }
inline int ui_comment_y(int lane) { return 4 + lane * kLineH; }
// 句の終わり（読点の後ろ。続く空白も含める）。読点がなければ文の終わり
inline size_t ui_phrase_end(const char *s) {
    for (const char *p = s; *p; p++) {
        size_t n = !strncmp(p, "、", 3) || !strncmp(p, "，", 3) ? 3 : *p == ',' ? 1 : 0;
        if (!n) continue;
        p += n;
        while (*p == ' ') p++;
        return p - s;
    }
    return strlen(s);
}
// 段の最後のコメント B（now - b_t0 前に出た、幅 b_w）がいる段に、幅 a_w のコメント A を now に出してよいか。
// B の尻がもう画面に入りきっていて、B が左の端から出きるときに A がまだ画面の中にいる（追いつかない）こと
inline bool ui_lane_free(int64_t b_t0, int b_w, int64_t now, int a_w) {
    return ui_comment_x(now - b_t0, b_w) + b_w <= kScreenW && ui_comment_x(b_t0 + kFlowUs - now, a_w) >= 0;
}
inline const char *ui_voice_cue(sc_vphase_t phase, UiListen stage) {   // 札の文字。喋っている間は字幕なので nullptr
    if (phase == SC_VLISTENING) return stage == UI_HEARING ? "うんうん" : stage == UI_WRITING ? "もじにしてる" : "きいてるよ";
    return phase == SC_VTHINKING ? "かんがえちゅう" : nullptr;
}
// ログ画面（logview.cpp）。logview_load で見える行を写してから、帯ごとに描く
void logview_load(const sc_world_t *w);
bool logview_stale();   // 新しい行が来て、写し直すとよいか（さかのぼっている間は false）
bool logview_more();    // もっと古い行があるか
void logview_band(const Band &b);
// 見張りの間に QR コードで出す、本体のページの URL（Wi-Fi で IP が取れたら main が渡す。空なら出さない）
void ui_set_url(const char *url);
// 設定画面に出す、項目ごとの様子
enum ItemState { ITEM_EMPTY, ITEM_SET, ITEM_SAVED, ITEM_FAILED };
void ui_set_item(int item, ItemState state);
// 打った秘密の最後の 1 字を隠す時刻になったら、1 回だけ true（描き直す）
bool ui_tick();
