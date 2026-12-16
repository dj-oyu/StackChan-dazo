// -*- mode: Bluespec; -*-
// slides.qnt のシナリオテスト。仕様より先に書く（red → green）。
//   quint test slides_test.qnt
module slides_test {
  import slides.* from "./slides"

  // ページを作る短い書き方: 押せる所の行き先 / #reply があるか / next（-1 はなし）
  pure def pg(links: Set[int], reply: bool, nx: int): Page = { links: links, reply: reply, next: nx }
  pure val PLAIN = pg(Set(), false, -1)

  // 2 問のクイズ。正解のページは next で次の問いへ合流し、不正解のページは並び順で次の問いへ流れ落ちる
  //   0 cover / 1 q1 / 2 q1-right(next q2) / 3 q1-wrong / 4 q2 / 5 q2-right(next end) / 6 q2-wrong / 7 end(#reply)
  pure val QUIZ: Deck = [
    PLAIN, pg(Set(2, 3), false, -1), pg(Set(), false, 4), PLAIN,
    pg(Set(5, 6), false, -1), pg(Set(), false, 7), PLAIN, pg(Set(), true, -1),
  ]

  // ---------- 進み方 ----------

  // 押せる所のないページは、読み終えたら並び順で次へ。押せる所のあるページは、読み終えたら待つ
  run readThenWaitTest =
    load(QUIZ).expect(s.page == 0 and s.phase == Reading)
      .then(sayDone).expect(s.page == 1 and s.phase == Reading)
      .then(sayDone).expect(s.page == 1 and s.phase == Waiting)

  // 正解を押すと、その行き先へ。読み終えたら next の q2 へ合流する（q1-wrong は飛ばす）
  run pickThenNextTest =
    load(QUIZ).then(sayDone).then(sayDone).then(pick(2)).expect(s.page == 2 and s.phase == Reading)
      .then(sayDone).expect(s.page == 4 and s.phase == Reading)

  // 不正解の行き先は、next がなくても並び順で q2 へ流れ落ちる（フォールスルー）
  run pickThenFallthroughTest =
    load(QUIZ).then(sayDone).then(sayDone).then(pick(3)).then(sayDone).expect(s.page == 4 and s.phase == Reading)

  // 読んでいる途中でも押せる。読み上げは止まり、行き先へ移る
  run pickWhileReadingTest =
    load(QUIZ).then(sayDone).expect(s.phase == Reading).then(pick(3)).expect(s.page == 3 and s.phase == Reading)

  // そのページにない行き先は押せない
  run pickOnlyOwnLinksTest =
    load(QUIZ).then(sayDone).then(sayDone).then(pick(5)).fail()

  // ---------- フリック: 並び順の前後。たどってきた道は覚えない ----------

  // q1-right から next で q2 に来ても、前へフリックすると並び順の 1 つ前（q1-wrong）が出る
  run flickIsLiteralTest =
    load(QUIZ).then(sayDone).then(sayDone).then(pick(2)).then(sayDone).expect(s.page == 4)
      .then(flick(-1)).expect(s.page == 3 and s.phase == Reading)

  // 端より先へはめくれない
  run flickStopsAtEdgesTest =
    load(QUIZ).then(flick(-1)).fail()

  // ---------- 終わり方 ----------

  // #reply を押したときだけ、AI が呼ばれる。スライドはそこで手を離れる
  run replyCallsAiTest =
    load(QUIZ).then(sayDone).then(sayDone).then(pick(2)).then(sayDone).then(sayDone).then(pick(5))
      .then(sayDone).expect(s.page == 7 and s.replies == 0)
      .then(sayDone).expect(s.phase == Waiting)
      .then(reply).expect(s.phase == Replied and s.replies == 1)

  // #page を押しても、AI は呼ばれない
  run pickNeverCallsAiTest =
    load(QUIZ).then(sayDone).then(sayDone).then(pick(3)).expect(s.replies == 0)

  // 最後のページを読み終えたら終わり。そのあともフリックで戻って読み直せる
  run endThenFlickBackTest =
    load([PLAIN, PLAIN]).then(sayDone).then(sayDone).expect(s.phase == Ended and s.page == 1)
      .then(flick(-1)).expect(s.page == 0 and s.phase == Reading)

  // ---------- 受け付けない組み方（AI に誤りとして返す） ----------

  run rejectDanglingLinkTest = load([pg(Set(5), false, -1), PLAIN]).fail()
  run rejectDanglingNextTest = load([pg(Set(), false, 9), PLAIN]).fail()
  // 押せる所のあるページは待つので、next は意味がない
  run rejectNextOnTouchableTest = load([pg(Set(1), false, 1), PLAIN]).fail()
  // 押されるのを待たないまま回り続ける組み方
  run rejectAutoLoopTest = load([pg(Set(), false, 1), pg(Set(), false, 0)]).fail()
  // 押されるのを待つページを挟む輪は、回り続けないのでよい
  run allowLoopThroughWaitTest = load([pg(Set(1), false, -1), pg(Set(), false, 0)]).expect(s.phase == Reading)
  run rejectEmptyTest = load([]).fail()
}
