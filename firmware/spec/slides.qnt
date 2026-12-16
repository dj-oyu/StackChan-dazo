// -*- mode: Bluespec; -*-
// 押せるスライド（robot_slides）のページの進み方。本体（CoreS3）だけで進め、AI を呼ぶのは #reply のときだけ。
//
// ページは名前ではなく並び順の番号で持つ。<a href="#name"> と next の name を番号に直すのは、読み込むときの仕事
// （知らない name は、そこで AI に誤りとして返す）。どの部品が押されたかは、描く側（P4）が node の id で返し、
// 本体がそれを行き先の番号か #reply に直す。座標は扱わない。
module slides {
  type Page = {
    links: Set[int],   // <a href="#name"> の行き先（ページの番号）
    reply: bool,       // <a href="#reply"> があるか
    next: int,         // 読み終えたら進むページ。-1 はなし（並び順で次へ）
  }
  type Deck = List[Page]
  type Phase =
    | Reading          // say を読んでいる
    | Waiting          // 押せる所のあるページで、押されるのを待っている
    | Ended            // 最後のページを読み終えた
    | Replied          // #reply が押され、AI に返事を渡した（このスライドは手を離れる）
  type S = { deck: Deck, page: int, phase: Phase, replies: int }

  pure val MAX_PAGES = 12   // robot_slides の pages の上限と同じ

  pure def touchable(p: Page): bool = p.links.size() > 0 or p.reply
  // 読み終えたときに、待たずに進む先。deck.length() は「終わり」
  pure def autoNext(d: Deck, i: int): int = if (d[i].next >= 0) d[i].next else i + 1
  pure def inDeck(d: Deck, i: int): bool = i >= 0 and i < d.length()

  // i から、待たずに進み続けて n 歩のうちに、待つページか終わりに着くか
  pure def settles(d: Deck, i: int): bool = {
    val last = 0.to(d.length()).fold(i, (j, _) =>
      if (j >= d.length() or touchable(d[j])) j else autoNext(d, j))
    last >= d.length() or touchable(d[last])
  }

  // 読み込める組み方
  pure def valid(d: Deck): bool =
    d.length() > 0 and d.length() <= MAX_PAGES and
    d.indices().forall(i =>
      d[i].links.forall(t => inDeck(d, t)) and
      (d[i].next == -1 or inDeck(d, d[i].next)) and
      not(touchable(d[i]) and d[i].next >= 0) and   // 押せる所のあるページは待つので、next は書かない
      settles(d, i))                                // 待たずに回り続ける輪はない

  var s: S

  pure def readAt(st: S, i: int): S = { ...st, page: i, phase: Reading }
  pure def live(st: S): bool = st.phase == Reading or st.phase == Waiting

  action load(d: Deck): bool = all { valid(d), s' = { deck: d, page: 0, phase: Reading, replies: 0 } }

  // say を読み終えた
  action sayDone: bool = all {
    s.phase == Reading,
    val p = s.deck[s.page]
    val n = autoNext(s.deck, s.page)
    s' = if (touchable(p)) { ...s, phase: Waiting }
         else if (n >= s.deck.length()) { ...s, phase: Ended }
         else readAt(s, n),
  }

  // 行き先のある部品が押された（読んでいる途中でもよい。読み上げは止める）
  action pick(t: int): bool = all { live(s), s.deck[s.page].links.contains(t), s' = readAt(s, t) }

  // #reply が押された。中の文字（または <title>）を相手の返事として AI に渡す
  action reply: bool = all { live(s), s.deck[s.page].reply, s' = { ...s, phase: Replied, replies: s.replies + 1 } }

  // フリック: 並び順の 1 つ前（-1）か 1 つ後（+1）。たどってきた道は覚えない
  action flick(dir: int): bool = all {
    s.phase != Replied, dir == -1 or dir == 1, inDeck(s.deck, s.page + dir),
    s' = readAt(s, s.page + dir),
  }

  // ---------- ランダムにたどる用 ----------
  pure val SAMPLE: Deck = [
    { links: Set(), reply: false, next: -1 }, { links: Set(2, 3), reply: false, next: -1 },
    { links: Set(), reply: false, next: 4 }, { links: Set(), reply: false, next: -1 },
    { links: Set(), reply: true, next: -1 },
  ]
  action init = load(SAMPLE)
  action step = any {
    sayDone, reply,
    nondet t = 0.to(MAX_PAGES - 1).oneOf()
    pick(t),
    nondet d = Set(-1, 1).oneOf()
    flick(d),
  }

  // 不変条件: ページはいつも中にある / 待つのは押せる所のあるページだけ / AI を呼ぶのは多くて 1 回
  val safety = inDeck(s.deck, s.page) and (s.phase == Waiting implies touchable(s.deck[s.page])) and s.replies <= 1
}
