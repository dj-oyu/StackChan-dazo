// -*- mode: Bluespec; -*-
// voice.qnt だけを動かす行動・不変条件・シナリオのテスト。本体全体とのつながりは stackchan_test.qnt で確かめる。
//   quint test voice_test.qnt
//   quint run voice_test.qnt --invariant=safety --max-steps=40 --max-samples=10000
//   quint verify voice_test.qnt --invariant=safety --max-steps=8
module voice_test {
  import voice.* from "./voice"

  var v: Voice

  action init = v' = VOICE0
  action wake(online: bool): bool = all { vCanWake(v, online), v' = vWake(v) }
  action heard = all { vCanHeard(v), v' = vHeard(v) }
  action reply(ttsOk: bool): bool = all { vCanReply(v), v' = vReply(v, ttsOk) }
  action speakEnd(how: AnnounceEnd): bool = all { vCanSpeakEnd(v), v' = vSpeakEnd(v, how) }
  action end = all { v.phase != VIdle, v' = vEnd(v) }

  action step = {
    nondet ok = Set(true, false).oneOf()
    nondet how = Set(EndDone, EndTouch, EndFail).oneOf()
    any { wake(ok), heard, reply(ok), speakEnd(how), end }
  }

  // ---------- 不変条件 ----------
  // 内蔵 RAM を使う 3 つのうち、動くのは 1 つまで（マイクとスピーカーを同時に使わないことも、ここから出る）
  val oneAtATime = {
    val r = voiceRes(v.phase)
    not(r.wakenet and r.stt) and not(r.stt and r.tts) and not(r.wakenet and r.tts)
  }
  // 考えている間は何も持たない
  val thinkingHoldsNothing = v.phase == VThinking implies voiceRes(v.phase) == { wakenet: false, stt: false, tts: false }
  val safety = and { oneAtATime, thinkingHoldsNothing, voiceNothingLost(v) }

  // ---------- 到達できることの確認（quint run --invariant で「破れる」ことを見る） ----------
  val neverAnswered = v.n.answered == 0
  val neverSecondQuestion = v.n.heard < 2
  val neverBannered = v.n.bannered == 0

  // ---------- 共通の前置き ----------
  run listening = init.then(wake(true))
  run thinking = listening.then(heard)
  run speaking = thinking.then(reply(true))

  // ================= 成功の経路 =================

  // 1 往復: 呼びかけ → 聞く → 考える → 喋る → 続きを聞く
  run roundTripTest =
    init.expect(v.phase == VIdle and voiceRes(v.phase) == { wakenet: true, stt: false, tts: false })
      .then(wake(true)).expect(v.phase == VListening and voiceRes(v.phase) == { wakenet: false, stt: true, tts: false })
      .then(heard).expect(v.phase == VThinking and voiceRes(v.phase) == { wakenet: false, stt: false, tts: false })
      .then(reply(true)).expect(v.phase == VSpeaking and voiceRes(v.phase) == { wakenet: false, stt: false, tts: true })
      .then(speakEnd(EndDone)).expect(v.phase == VListening and v.n.heard == 1 and v.n.answered == 1)

  // 喋り終わったら、呼びかけなしで続きを話せる
  run followUpTest =
    speaking.then(speakEnd(EndDone)).then(heard).then(reply(true)).then(speakEnd(EndDone))
      .expect(v.phase == VListening and v.n.heard == 2 and v.n.answered == 2)

  // 続きがなければ（黙っていれば）、待ち受けに戻る
  run silenceEndsTest =
    speaking.then(speakEnd(EndDone)).then(end)
      .expect(v.phase == VIdle and voiceRes(v.phase).wakenet and v.n.answered == 1 and v.n.abandoned == 0)

  // ================= 失敗と中断の経路 =================

  // オフラインでは始めない（返事を作れない）
  run noWakeOfflineTest =
    init.expect(not(vCanWake(v, false)))

  // 呼びかけたのに何も聞き取れなければ、何も数えずに待ち受けに戻る
  run heardNothingTest =
    listening.then(end).expect(v.phase == VIdle and v.n == VCOUNT0)

  // 読み上げを始められなければ、返事は吹き出しだけにして、続きを聞く
  run ttsUnavailableTest =
    thinking.then(reply(false)).expect(v.phase == VListening and v.n.bannered == 1 and v.n.answered == 0)

  // 読み上げが途中で失敗したら、吹き出しに切り替えて、続きを聞く
  run ttsFailsMidwayTest =
    speaking.then(speakEnd(EndFail)).expect(v.phase == VListening and v.n.bannered == 1)

  // 喋っている途中のタッチは、黙らせて次を聞く（マイクとスピーカーを同時に使わないので、声では割り込めない）
  run touchInterruptsSpeechTest =
    speaking.expect(not(vCanHeard(v)))
      .then(speakEnd(EndTouch)).expect(v.phase == VListening and v.n.interrupted == 1)

  // 返事を待っている間にやめたら、その頼みごとは捨てたと数える（あとから届いた返事は喋らない）
  run endWhileThinkingTest =
    thinking.then(end).expect(v.phase == VIdle and v.n.abandoned == 1 and not(vCanReply(v)))

  // 喋っている途中で会話が終わったとき（電池切れ・画面の切り替えなど）も同じ
  run endWhileSpeakingTest =
    speaking.then(end).expect(v.phase == VIdle and v.n.abandoned == 1 and not(vCanSpeakEnd(v)))

  // 待ち受けでは、聞き取りも返事も読み上げの終わりも起こらない。終わらせても何も変わらない
  run idleIsQuietTest =
    init.expect(not(vCanHeard(v)) and not(vCanReply(v)) and not(vCanSpeakEnd(v)) and vEnd(v) == v)
}
