// 絵の道具（robot_draw・robot_slides・robot_doc）。SVG を変換して隣の画面に送り、動きの表があれば、部品の位置を送り続ける。
//   送り先は、UART の線で svglink が来ていれば線、なければ USB の口（PC が中継する）。どちらも同じバイナリーで、IR のパケットを COBS にして 0 で区切る（drawing.h の frame_pack）。下の {…} の命令も、同じ形のパケットに入れる。相手からは文字の行が来る
//   相手（Guition。中継なら agent/svg_bridge.py）は 1 秒ごとに「svglink <映している絵の番号> <横> <縦>」を送る（曲を鳴らせるなら「 music」、文を話せるなら「 speech」を、後ろに付ける）。大きさは相手の画面の画素の数で、こちらには書かない。番号は SCENE_FULL のパケットの crc32（まだなければ 0）。
//   番号が今の絵と違えば、絵を初めから送り直す（あとからつないだとき、途中で欠けたとき）。3 秒来なければ、つながっていないとみなす。
//   {"shot":<何文字目から>} と頼むと、画面の写真（JPEG を base64 にした文字）の一部を「svgshot …」の行（drawing.h の picture_take）で返す。0 で撮り直す
//   動く絵は {"shot":0,"at":[<ms>,<ms>,<ms>,<ms>]} と頼む。相手は、映ってからその時刻の 4 つの絵を半分の大きさにして、左上から順に並べた 1 枚を撮る
//   画面をフリックすると、相手は「svgflick <-1 か 1>」を送る。スライドか文書を映していれば、並び順の前か後ろのページにする。
//   触ると「svgpick <映している絵の番号> <触った所を含む部品の node の id>…」を送る。スライドの <a href="#..."> なら、行き先のページから読み直すか、
//   #reply なら中の文字を返事として渡す（draw_tapped・draw_answer。進み方は spec/slides.qnt）。座標は送らない
//   押されたのが <a> なら、次のページより先に {"hit":<node の id>} を返す。相手はその部品を一瞬光らせ、押せたことを見せる
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "jscan.h"

enum DrawResult { DRAW_OK, DRAW_BAD, DRAW_NO_SCREEN };   // 出し始めた / 引数がおかしい / 画面がつながっていない
// input は robot_draw・robot_slides・robot_doc の引数。why に、Claude に返す文を書く
DrawResult draw_show(js_val input, char *why, size_t n);
// 最後の draw_show が新しいスライドなら、まだ話していないページの話す文（ページの頭に印がある。source.h の deck_fresh）。違えば ""
const char *draw_script();
// 読み上げがスライド deck（印の番号）の page ページ目に来た。違うページを映していれば、めくる。読み上げていなければ deck は 0（読み終えたら、待つか終わる）
void draw_turn(int deck, int page);
// 押されたかフリックされたので話し直すなら、1 回だけ、話す文（そのページから、押されるのを待つページまで）。なければ nullptr。主のタスクから呼ぶ
//   can は、いま話し直してよいか（replay_tap）。だめなら、画面もそのまま。#reply は can によらず、draw_answer で渡す
const char *draw_tapped(bool can);
// #reply が押されたら、1 回だけ、中の文字（返事として Claude に渡す）。なければ nullptr。主のタスクから呼ぶ
const char *draw_answer();
// 最後に出した絵が画面に映ったところの写真。WAIT の間は、毎回呼んで待つ（呼ぶと進む）。OK なら jpeg に base64 の文字（次の draw_show まで読める）。主のタスクから呼ぶ
enum DrawShot { SHOT_WAIT, SHOT_OK, SHOT_NONE, SHOT_MOMENTS };   // 待っている / 撮れた / 撮れなかった / 0.3、1.6、3.1、5.3 秒の 4 つの瞬間を 1 枚にして撮れた
DrawShot draw_shot(const char **jpeg, size_t *n);
// つながっている画面の大きさ。つながっていなければ 0
void draw_screen(int *w, int *h);
// 画面と直につなぐ UART を始める。2 Mbps。poll は主のタスクから、くり返し呼ぶ
void draw_wire_start(int tx, int rx);
void draw_wire_poll();
// 曲を画面のスピーカーで鳴らす（song.h）。start・put・end は 1 つのタスクから呼ぶ。止めるのと音量は主のタスクから
bool draw_song_ready();                         // 曲を鳴らせる画面がつながっている
bool draw_song_start();                         // 新しい曲。相手は、初めの put が届いたところで、前の曲と替える
bool draw_song_put(const void *data, size_t n); // 曲の続き（x-opus-frames）。置き場が空くまで待つ。false なら、止められたか、相手が受け取らない
void draw_song_end();                           // 曲はここまで
bool song_lyrics_forgotten(js_val input);   // robot_music の引数に、歌詞がなく、歌がないとも書いていない（caption の instrumental）
bool draw_song_playing();                       // 曲が流れている（鳴り始める少し前から、鳴り終わるまで）
// 曲を話し声と取り違えないように、続きを聞くのをやめるか。called: 顔を触って話しかけた。stage: voice_listen_stage（0 は、まだ話していない）
bool song_hushes_mic(bool playing, bool called, int stage);
bool draw_song_stop();                          // 鳴っている曲を止める。なければ false
void draw_song_volume(int percent);             // 0〜100。画面の電源を切るまで残る
// 文を画面のスピーカーで話させる（speech.h）。読み上げのタスク（voice/tts.cpp）だけが呼ぶ。1 度に 1 文
enum DrawSpeech { SPEECH_NONE, SPEECH_ASKED, SPEECH_SOUNDING, SPEECH_SAID, SPEECH_REFUSED, SPEECH_LOST };   // ない / 頼んだ / 受け取って話している / 話し終えた / 受け取らなかった（何も話していない）/ 話している途中で答えなくなった
constexpr size_t kDrawSpeech = 512;                 // 1 文の長さの上限（バイト）
bool draw_speech_ready();                           // 文を話せる画面がつながっている
bool draw_speech_start(const char *text, size_t n);  // text は、話し終えるまで残しておく。false なら、長すぎる
DrawSpeech draw_speech_wait();                      // 要るなら送り直し、10 ms 待って、いまの状態を返す。くり返し呼ぶ
int64_t draw_speech_heard();                        // 画面が、いまの文を受け取ったと答えた時刻（us）
void draw_speech_stop();                            // いまの文をやめさせる
// USB の口の 1 行が、ここの命令なら true: svglink・svgshot・svgpick・svgflick・svgmusic・svgspeech（上のとおり）/ draw <道具の引数の JSON>・drawshot（手で試す）。主のタスクから呼ぶ
constexpr size_t kDrawLine = 16 * 1024;   // 1 行の長さの上限
bool draw_command(const char *line);
// ir_packet_type_t にない種類（0x40 の命令、0x43 のストリーム）のパケットを、送る形（COBS、前に 0）にして out に書く。長さを返す。中身は 1032 バイトまで
size_t draw_frame(uint8_t type, const void *data, size_t n, uint8_t *out, size_t cap);
