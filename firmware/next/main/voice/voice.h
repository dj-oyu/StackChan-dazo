// マイク・スピーカー、WakeNet、Realtime、TTS（§15.1 voice/）。いまは QEMU 用の空実装。
#pragma once

void voice_wakenet(bool on);
void voice_realtime(bool on);
void voice_tts(bool on);
