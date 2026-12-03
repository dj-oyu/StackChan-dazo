// マイク・スピーカー、WakeNet、Realtime、TTS、文字起こし（§15.1 voice/）。いまは QEMU 用の空実装。
#pragma once

void voice_wakenet(bool on);
void voice_realtime(bool on);
void voice_tts(bool on);
void voice_stt(bool on);
// 読み上げ（sanoTTS-jp。実機だけ）。text（UTF-8、kSayMax バイトまで）を、読み上げを待つ列に積む。積めなければ false。
// 喋るのは仕様が tts を立てたとき（voice_tts(true)。積んだ順に 1 つ）。鳴り終わるまで voice_busy() が true
static constexpr int kSayMax = 512;
void voice_init();   // 起動の最初に呼ぶ（合成の作業領域を内蔵 RAM に取っておく）
bool voice_ready();   // 読み上げの準備がそろった
bool voice_push(const char *text);
bool voice_busy();
// いま鳴っている声の大きさ（0〜1。喋っていなければ 0）。口の開き具合に使う
float voice_level();
