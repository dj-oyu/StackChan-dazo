// -*- mode: Bluespec; -*-
// 音声チャット（本体だけで聞いて、考えて、喋る）の中身。stackchan.qnt が読み込む（kbd.qnt と同じ形）。
// AI プロバイダーがテキストだけ（Claude など）のときに、呼びかけるとこの会話になる。
//
//   待ち受け（ウェイクワード: esp-sr の WakeNet）
//     → 聞く（文字起こし: Ralomi。かなで出る）
//     → 考える（エージェントのターン。頼みごとの出どころは FromVoice）
//     → 喋る（音声合成: sanoTTS-jp）
//     → 続きを聞く（呼びかけなし）
//
// 決めていること:
//   - ウェイクワード・文字起こし・音声合成は、内蔵 RAM を順番に使う。同時に動くのは 1 つだけ
//   - マイクとスピーカーを同時に使わない。喋っている間は聞かないので、割り込みはタッチだけ
//   - 考えている間は 3 つとも止める（Claude につなぐ TLS に内蔵 RAM を空ける）
//   - 聞き取った頼みごとは、黙って消えない（喋った・黙らせた・吹き出しだけ・捨てた、のどれかに必ず数える）
// 時間（何秒黙ったら終わるか、など）は書かない。「起こった」という出来事として扱う。
// これだけを動かす行動・不変条件・シナリオは voice_test.qnt にある。
module voice {
  type VPhase = VIdle | VListening | VThinking | VSpeaking
  // 読み上げの終わり（通知の読み上げと共通）: 最後まで喋った / タッチで黙らせた / 途中で失敗した
  type AnnounceEnd = EndDone | EndTouch | EndFail
  // 内蔵 RAM を使う 3 つ
  type VRes = { wakenet: bool, stt: bool, tts: bool }
  // 「黙って消えない」を確かめるための数
  type VCount = {
    heard: int,         // 聞き取れた頼みごと
    answered: int,      // 返事を最後まで喋った
    interrupted: int,   // 返事をタッチで黙らせた
    bannered: int,      // 返事を吹き出しだけにした（読み上げを始められない・途中で失敗した）
    abandoned: int,     // 返事の前、または喋っている途中で会話が終わった
  }
  type Voice = { phase: VPhase, n: VCount }

  pure val VCOUNT0: VCount = { heard: 0, answered: 0, interrupted: 0, bannered: 0, abandoned: 0 }
  pure val VOICE0: Voice = { phase: VIdle, n: VCOUNT0 }

  // 資源の表: 段階 → 動かしておくもの。待ち受けの wakenet は「聞いてよい」で、画面や文字入力で止めるのは stackchan.qnt の表
  pure def voiceRes(p: VPhase): VRes = { wakenet: p == VIdle, stt: p == VListening, tts: p == VSpeaking }
  // 返事がまだ届け終わっていない頼みごとがあるか
  pure def inFlight(p: VPhase): bool = p == VThinking or p == VSpeaking
  // 聞き取った頼みごとは、黙って消えない
  pure def voiceNothingLost(v: Voice): bool =
    v.n.heard == v.n.answered + v.n.interrupted + v.n.bannered + v.n.abandoned + (if (inFlight(v.phase)) 1 else 0)

  // ---------- 遷移（条件 vCanX と関数 vX） ----------
  // ウェイクワード / 画面のタッチ。返事を作るのにインターネットが要る
  pure def vCanWake(v: Voice, online: bool): bool = v.phase == VIdle and online
  pure def vWake(v: Voice): Voice = { ...v, phase: VListening }

  // 話し終わりを検出し、1 字以上聞き取れた → エージェントに渡す
  pure def vCanHeard(v: Voice): bool = v.phase == VListening
  pure def vHeard(v: Voice): Voice = { phase: VThinking, n: { ...v.n, heard: v.n.heard + 1 } }

  // エージェントのターンが終わった（返事は成功でも失敗でも必ず 1 つ）。読み上げを始められなければ吹き出しだけにする
  pure def vCanReply(v: Voice): bool = v.phase == VThinking
  pure def vReply(v: Voice, ttsOk: bool): Voice =
    if (ttsOk) { ...v, phase: VSpeaking }
    else { phase: VListening, n: { ...v.n, bannered: v.n.bannered + 1 } }

  // 読み上げの終わり。どの終わり方でも、続きを聞く
  pure def vCanSpeakEnd(v: Voice): bool = v.phase == VSpeaking
  pure def vSpeakEnd(v: Voice, how: AnnounceEnd): Voice = {
    phase: VListening,
    n: match how {
      | EndDone => { ...v.n, answered: v.n.answered + 1 }
      | EndTouch => { ...v.n, interrupted: v.n.interrupted + 1 }
      | EndFail => { ...v.n, bannered: v.n.bannered + 1 }
    },
  }

  // 会話が終わる: 黙ったまま時間が過ぎた・何も聞き取れなかった / 聞いている・考えている間のタッチ /
  // 電池切れ・再起動・画面やモードの切り替え。待ち受けなら何も変わらない
  pure def vEnd(v: Voice): Voice =
    { phase: VIdle, n: { ...v.n, abandoned: v.n.abandoned + (if (inFlight(v.phase)) 1 else 0) } }
}
