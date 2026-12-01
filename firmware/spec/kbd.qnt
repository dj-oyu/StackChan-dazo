// -*- mode: Bluespec; -*-
// 本体のキーボード（4×4 のフリック + SKK）の中身。stackchan.qnt が読み込む。
//
// 画面に見えないまま持っている状態を、全部ここに書き出す:
//   押しているキーと、なぞっている向き / 長押しの段階（風船がふくらみ中か、覆い終わったか）/
//   選択の起点 / ▽の読み・送りがな・変換中か / かな・英字・数字のどれか
// 指の座標から向き・何字ぶん動いたかを決めるのは C（sc_kbd）の純粋な関数で、ここでは出来事の引数になる。
// SKK の辞書引きは skk_core の仕事なので、ここでは「候補を確定すると CAND（漢字の 2 字）が 1 字ずつの字として入る」と見る。
module kbd {
  type Dir = DC | DL | DU | DR | DD                    // 中央（動いていない）・左・上・右・下
  type KeyT = KChars(int) | KBs | KSpace | KEnter | KMark | KMode
  type Layer = MKana | MAlpha | MDigit
  type HoldPhase = Growing | Armed                     // 風船がふくらみ中 / 覆い終わった（カーソルを動かせる）
  type Press =
    | PNone
    | PKey({ cell: int, dir: Dir })                    // 文字のキー・変換・確定など。離したときに 1 回だけ効く
    | PHold({ cell: int, phase: HoldPhase, anchor: int, base: int })   // ⌫ と空白の長押し
  type Kb = {
    mode: Layer,
    text: List[str], cur: int,                         // 確定した文字と、カーソル（字と字の間。0〜長さ）
    pre: List[str], okuri: bool, conv: bool,           // ▽の読み / 送りがなが始まったか / ▼変換中か
    press: Press,
  }

  pure val CAND = ["漢", "字"]                         // 変換して確定した候補（の代わり）。C では kb.cand に入っている
  pure val KB_TEXT_MAX = 128                           // 1 つの欄に打てる字数（C の配列の大きさ）
  pure val KB_PRE_MAX = 16                             // ▽の読みの字数（skk_core の SKK_READING_MAX に収まる）

  // 4×4 の並び（左上から右へ）。右の列は ⌫・空白・確定・モード、左下は ゛小
  pure val LAYOUT: List[KeyT] = [
    KChars(0), KChars(1), KChars(2), KBs,
    KChars(3), KChars(4), KChars(5), KSpace,
    KChars(6), KChars(7), KChars(8), KEnter,
    KMark, KChars(9), KChars(10), KMode,
  ]
  // 文字のキーの 5 方向（中央・左・上・右・下）。"" はその向きに字がない
  pure val KANA: List[List[str]] = [
    ["あ", "い", "う", "え", "お"], ["か", "き", "く", "け", "こ"], ["さ", "し", "す", "せ", "そ"],
    ["た", "ち", "つ", "て", "と"], ["な", "に", "ぬ", "ね", "の"], ["は", "ひ", "ふ", "へ", "ほ"],
    ["ま", "み", "む", "め", "も"], ["や", "「", "ゆ", "」", "よ"], ["ら", "り", "る", "れ", "ろ"],
    ["わ", "を", "ん", "ー", "〜"], ["、", "。", "？", "！", "…"],
  ]
  pure val ALPHA: List[List[str]] = [
    ["@", "#", "/", "&", "_"], ["a", "b", "c", "", ""], ["d", "e", "f", "", ""],
    ["g", "h", "i", "", ""], ["j", "k", "l", "", ""], ["m", "n", "o", "", ""],
    ["p", "q", "r", "s", ""], ["t", "u", "v", "", ""], ["w", "x", "y", "z", ""],
    ["-", ":", ";", "=", "+"], [".", ",", "?", "!", "'"],
  ]
  // 数字のモードの記号 32 種類（どの記号も 1 か所だけ）。@ は左下のキー、. は右下のキーの中央で、どちらもタップ 1 回。
  // 決まり: 下の段（0 と .）はフリックなし。1〜9 は盤の内側に向かう向きが全部うまっていて（30 か所に 30 個）、盤の外へのフリックはない。
  // 対になる記号は同じキーの左右か上下（( ) [ ] { } < > は左右、+ - と / \ は上下、= は + - と同じキー）。, は 9 の下（. のキーの真上に出る）。
  // Quint の文字列には " と \ を書けないので、仕様では <dq> と <bs> と書く（C の出力も同じ書き方にそろえて比べる）
  pure val DIGIT: List[List[str]] = [
    ["1", "", "", "!", "?"], ["2", "#", "", "$", ";"], ["3", "%", "", "&", "*"],
    ["4", "", "+", "=", "-"], ["5", "(", "<dq>", ")", "'"], ["6", "[", "^", "]", "`"],
    ["7", "", "/", "|", "<bs>"], ["8", "<", "~", ">", "_"], ["9", "{", ":", "}", ","],
    ["0", "", "", "", ""], [".", "", "", "", ""],
  ]
  // ゛小 のキー: 直前の 1 字を次の形に変える（か→が→か、は→ば→ぱ→は、つ→っ→づ→つ、a→A→a）
  pure val MARK: str -> str = Map(
    "か" -> "が", "が" -> "か", "き" -> "ぎ", "ぎ" -> "き", "く" -> "ぐ", "ぐ" -> "く",
    "け" -> "げ", "げ" -> "け", "こ" -> "ご", "ご" -> "こ",
    "さ" -> "ざ", "ざ" -> "さ", "し" -> "じ", "じ" -> "し", "す" -> "ず", "ず" -> "す",
    "せ" -> "ぜ", "ぜ" -> "せ", "そ" -> "ぞ", "ぞ" -> "そ",
    "た" -> "だ", "だ" -> "た", "ち" -> "ぢ", "ぢ" -> "ち", "つ" -> "っ", "っ" -> "づ", "づ" -> "つ",
    "て" -> "で", "で" -> "て", "と" -> "ど", "ど" -> "と",
    "は" -> "ば", "ば" -> "ぱ", "ぱ" -> "は", "ひ" -> "び", "び" -> "ぴ", "ぴ" -> "ひ",
    "ふ" -> "ぶ", "ぶ" -> "ぷ", "ぷ" -> "ふ", "へ" -> "べ", "べ" -> "ぺ", "ぺ" -> "へ",
    "ほ" -> "ぼ", "ぼ" -> "ぽ", "ぽ" -> "ほ",
    "あ" -> "ぁ", "ぁ" -> "あ", "い" -> "ぃ", "ぃ" -> "い", "う" -> "ぅ", "ぅ" -> "う",
    "え" -> "ぇ", "ぇ" -> "え", "お" -> "ぉ", "ぉ" -> "お",
    "や" -> "ゃ", "ゃ" -> "や", "ゆ" -> "ゅ", "ゅ" -> "ゆ", "よ" -> "ょ", "ょ" -> "よ", "わ" -> "ゎ", "ゎ" -> "わ",
    "a" -> "A", "A" -> "a", "b" -> "B", "B" -> "b", "c" -> "C", "C" -> "c", "d" -> "D", "D" -> "d",
    "e" -> "E", "E" -> "e", "f" -> "F", "F" -> "f", "g" -> "G", "G" -> "g", "h" -> "H", "H" -> "h",
    "i" -> "I", "I" -> "i", "j" -> "J", "J" -> "j", "k" -> "K", "K" -> "k", "l" -> "L", "L" -> "l",
    "m" -> "M", "M" -> "m", "n" -> "N", "N" -> "n", "o" -> "O", "O" -> "o", "p" -> "P", "P" -> "p",
    "q" -> "Q", "Q" -> "q", "r" -> "R", "R" -> "r", "s" -> "S", "S" -> "s", "t" -> "T", "T" -> "t",
    "u" -> "U", "U" -> "u", "v" -> "V", "V" -> "v", "w" -> "W", "W" -> "w", "x" -> "X", "X" -> "x",
    "y" -> "Y", "Y" -> "y", "z" -> "Z", "Z" -> "z",
  )

  pure def kbStart(m: Layer): Kb = { mode: m, text: [], cur: 0, pre: [], okuri: false, conv: false, press: PNone }

  pure def dirIndex(d: Dir): int = match d { | DC => 0 | DL => 1 | DU => 2 | DR => 3 | DD => 4 }
  pure def table(m: Layer): List[List[str]] = match m { | MKana => KANA | MAlpha => ALPHA | MDigit => DIGIT }
  pure def charAt(m: Layer, group: int, d: Dir): str = table(m)[group][dirIndex(d)]
  pure def nextMode(m: Layer): Layer = match m { | MKana => MAlpha | MAlpha => MDigit | MDigit => MKana }
  pure def isHoldKey(k: KeyT): bool = k == KBs or k == KSpace
  pure def isChars(k: KeyT): bool = match k { | KChars(_) => true | _ => false }
  pure def group(k: KeyT): int = match k { | KChars(g) => g | _ => -1 }
  pure def reading(kb: Kb): bool = kb.pre.length() > 0
  pure def space(m: Layer): str = if (m == MKana) "　" else " "      // かなでは全角、英字・数字では半角

  // ---------- 文字列の小さな道具 ----------
  pure def insertAt(l: List[str], i: int, add: List[str]): List[str] = l.slice(0, i).concat(add).concat(l.slice(i, l.length()))
  pure def removeRange(l: List[str], a: int, b: int): List[str] = l.slice(0, a).concat(l.slice(b, l.length()))
  pure def clamp(x: int, lo: int, hi: int): int = if (x < lo) lo else if (x > hi) hi else x
  pure def setLast(l: List[str], c: str): List[str] = l.replaceAt(l.length() - 1, c)

  // ---------- 文字を打つ ----------
  // かなは ▽の読みに足す（スマホと同じに、打った字は最初から読み）。英字・数字はカーソルの位置に入れる
  pure def typeChar(kb: Kb, c: str): Kb =
    if (c == "") kb
    else if (kb.mode != MKana) (if (kb.text.length() >= KB_TEXT_MAX) kb else { ...kb, text: insertAt(kb.text, kb.cur, [c]), cur: kb.cur + 1 })
    else if (kb.conv and kb.text.length() + CAND.length() > KB_TEXT_MAX) kb   // 確定できない（あふれる）ので打たない
    else if (kb.conv) { ...commit(kb), pre: [c] }                     // 変換中に打つと、候補を確定してから次の読み
    else if (kb.pre.length() >= KB_PRE_MAX) kb
    else { ...kb, pre: kb.pre.append(c), conv: kb.okuri }            // 送りがなの 1 字目で変換が始まる

  // ▽の読み（変換中なら候補）をカーソルの位置に確定する。あふれるときは確定しない（読みは残る）
  pure def commit(kb: Kb): Kb = {
    val add = if (kb.conv) CAND else kb.pre
    if (kb.text.length() + add.length() > KB_TEXT_MAX) kb else { ...kb, text: insertAt(kb.text, kb.cur, add), cur: kb.cur + add.length(), pre: [], okuri: false, conv: false }
  }

  // ⌫ のタップ: 変換中なら変換をやめて読みに戻す / 読みの最後の 1 字 / カーソルの前の 1 字
  pure def backspace(kb: Kb): Kb =
    if (kb.conv) { ...kb, conv: false, okuri: false }
    else if (reading(kb)) { ...kb, pre: kb.pre.slice(0, kb.pre.length() - 1), okuri: false }
    else if (kb.cur > 0) { ...kb, text: removeRange(kb.text, kb.cur - 1, kb.cur), cur: kb.cur - 1 }
    else kb

  // ゛小: 読みの最後の字か、カーソルの前の字を変える（変えられない字はそのまま）
  pure def mark(kb: Kb): Kb =
    if (kb.conv) kb
    else if (reading(kb)) {
      val c = kb.pre[kb.pre.length() - 1]
      if (MARK.keys().contains(c)) { ...kb, pre: setLast(kb.pre, MARK.get(c)) } else kb
    } else if (kb.cur > 0) {
      val c = kb.text[kb.cur - 1]
      if (MARK.keys().contains(c)) { ...kb, text: kb.text.replaceAt(kb.cur - 1, MARK.get(c)) } else kb
    } else kb

  // 空白のキー（読みがあるとき）: そのまま離すと変換（次の候補）、上へなぞって離すと送りがなの始まり
  pure def spaceKey(kb: Kb, d: Dir): Kb =
    if (d == DU and not(kb.conv)) { ...kb, okuri: true }
    else if (d == DC) { ...kb, conv: true }
    else kb

  // ---------- 指の出来事 ----------
  // 指を置いた。⌫ と空白は、読みがないときだけ長押しになる（読みの間はカーソルを読みの外に出さない）
  pure def kbDownTo(kb: Kb, cell: int): Kb =
    if (isHoldKey(LAYOUT[cell]) and not(reading(kb)))
      { ...kb, press: PHold({ cell: cell, phase: Growing, anchor: kb.cur, base: kb.cur }) }
    else { ...kb, press: PKey({ cell: cell, dir: DC }) }

  // なぞる向きが変わった（文字のキーと、読みがあるときの空白だけ）
  pure def canMoveDir(kb: Kb): bool = match kb.press {
    | PKey(p) => isChars(LAYOUT[p.cell]) or LAYOUT[p.cell] == KSpace
    | _ => false
  }
  pure def kbMoveTo(kb: Kb, d: Dir): Kb = match kb.press {
    | PKey(p) => { ...kb, press: PKey({ ...p, dir: d }) }
    | _ => kb
  }

  // 風船がキーを覆った: ここからカーソル（⌫ なら選択の端）を動かせる。起点は今のカーソル
  pure def canHold(kb: Kb): bool = match kb.press { | PHold(h) => h.phase == Growing | _ => false }
  pure def kbHoldTo(kb: Kb): Kb = match kb.press {
    | PHold(h) => { ...kb, press: PHold({ ...h, phase: Armed, anchor: kb.cur, base: kb.cur }) }
    | _ => kb
  }

  // 覆ったあと左右になぞった（n は覆った位置から何字ぶんか）。文字列の端で止まる
  pure def canSlide(kb: Kb): bool = match kb.press { | PHold(h) => h.phase == Armed | _ => false }
  pure def kbSlideTo(kb: Kb, n: int): Kb = match kb.press {
    | PHold(h) => { ...kb, cur: clamp(h.base + n, 0, kb.text.length()) }
    | _ => kb
  }

  // ⌫ の長押しで選んでいる範囲（なければ (0, 0)）
  pure def selection(kb: Kb): (int, int) = match kb.press {
    | PHold(h) =>
        if (h.phase == Armed and LAYOUT[h.cell] == KBs)
          (if (h.anchor < kb.cur) (h.anchor, kb.cur) else (kb.cur, h.anchor))
        else (0, 0)
    | _ => (0, 0)
  }

  // 指を離した。押したキーの仕事を 1 回だけする。確定のキーで読みがなければ「決定」（呼ぶ側が処理する）
  pure def kbUpTo(kb: Kb): Kb = {
    val k0 = { ...kb, press: PNone }
    match kb.press {
      | PNone => kb
      | PHold(h) =>
          if (h.phase == Growing) (if (LAYOUT[h.cell] == KBs) backspace(k0)
                                   else if (kb.text.length() >= KB_TEXT_MAX) k0
                                   else { ...k0, text: insertAt(kb.text, kb.cur, [space(kb.mode)]), cur: kb.cur + 1 })
          else if (LAYOUT[h.cell] == KBs) {
            val s = selection(kb)
            { ...k0, text: removeRange(kb.text, s._1, s._2), cur: s._1 }
          } else k0
      | PKey(p) => match LAYOUT[p.cell] {
          | KChars(g) => typeChar(k0, charAt(kb.mode, g, p.dir))
          | KBs => backspace(k0)
          | KSpace => spaceKey(k0, p.dir)
          | KEnter => if (reading(kb)) commit(k0) else k0
          | KMark => if (kb.mode == MDigit) typeChar(k0, "@") else mark(k0)
          | KMode => if (reading(kb)) k0 else { ...k0, mode: nextMode(kb.mode) }
        }
    }
  }
  // 確定のキーを、読みがない状態で離した（＝この欄の入力を決める）
  pure def isSubmit(kb: Kb): bool = match kb.press {
    | PKey(p) => LAYOUT[p.cell] == KEnter and not(reading(kb))
    | _ => false
  }

  // ---------- 画面に見えるもの（C の公開関数と答え合わせする） ----------
  // 押していないときのキーの字は、中央の字。英字・数字では行き先の字を hint で小さく添える
  pure def label(kb: Kb, cell: int): str = match LAYOUT[cell] {
    | KChars(g) => charAt(kb.mode, g, DC)
    | KBs => "⌫"
    | KSpace => if (kb.conv) "次候補" else if (reading(kb)) "変換" else "空白"
    | KEnter => "確定"
    | KMark => match kb.mode { | MKana => "゛小" | MAlpha => "a/A" | MDigit => "@" }   // 数字では @（タップ 1 回で打てる）
    | KMode => match kb.mode { | MKana => "あ" | MAlpha => "A" | MDigit => "1" }
  }
  // マス cell の、向き d の隣のマス（盤の外なら -1）
  pure def neighbor(cell: int, d: Dir): int = {
    val x = cell % 4
    val y = cell / 4
    match d {
      | DC => cell
      | DL => if (x == 0) -1 else cell - 1
      | DU => if (y == 0) -1 else cell - 4
      | DR => if (x == 3) -1 else cell + 1
      | DD => if (y == 3) -1 else cell + 4
    }
  }
  pure val DIRS = [DC, DL, DU, DR, DD]
  // 文字のキーを押している間は、そのキーと上下左右のマスを行き先の字で書き換え、ほかのマスは空白にする
  pure def navOn(kb: Kb): bool = match kb.press { | PKey(p) => isChars(LAYOUT[p.cell]) | _ => false }
  pure def pressedCell(kb: Kb): int = match kb.press { | PKey(p) => p.cell | PHold(h) => h.cell | PNone => -1 }
  pure def pressedDir(kb: Kb): Dir = match kb.press { | PKey(p) => p.dir | _ => DC }
  pure def shown(kb: Kb, cell: int): str =
    if (not(navOn(kb))) label(kb, cell)
    else {
      val c = pressedCell(kb)
      val g = group(LAYOUT[c])
      DIRS.foldl("", (acc, d) => if (neighbor(c, d) == cell) charAt(kb.mode, g, d) else acc)
    }
  // 隣のマスがない向きの字は、押したキーのマスの中の、その向きの側に書く
  pure def inner(kb: Kb, d: Dir): str =
    if (navOn(kb) and d != DC and neighbor(pressedCell(kb), d) == -1)
      charAt(kb.mode, group(LAYOUT[pressedCell(kb)]), d)
    else ""
  // 英字・数字のモードでは、押す前のキーにも行き先の字を小さく出す（英字の区切りも記号の場所も推し量りにくい）。
  // かなは五十音の順なので出さない。左・上・右・下の順。ナビが開いている間は出さない
  pure def hint(kb: Kb, cell: int, d: Dir): str =
    if (not(navOn(kb)) and kb.mode != MKana and d != DC)
      (match LAYOUT[cell] { | KChars(g) => charAt(kb.mode, g, d) | _ => "" })
    else ""

  // 光っている所: 行き先のマス（盤の外の向きなら -1）と、押したキーの中の向き（なければ -1）
  pure def litCell(kb: Kb): int = if (navOn(kb)) neighbor(pressedCell(kb), pressedDir(kb)) else -1
  pure def litInner(kb: Kb): int =
    if (navOn(kb) and neighbor(pressedCell(kb), pressedDir(kb)) == -1) dirIndex(pressedDir(kb)) else -1

  // ---------- 不変条件 ----------
  pure def kbOk(kb: Kb): bool = and {
    kb.cur >= 0, kb.cur <= kb.text.length(),
    kb.text.length() <= KB_TEXT_MAX, kb.pre.length() <= KB_PRE_MAX,
    kb.conv implies reading(kb),
    kb.okuri implies reading(kb),
    kb.mode != MKana implies not(reading(kb)),
    match kb.press {
      | PNone => true
      | PKey(p) => p.cell >= 0 and p.cell < 16 and not(isHoldKey(LAYOUT[p.cell]) and not(reading(kb)))
                   and (p.dir != DC implies (isChars(LAYOUT[p.cell]) or LAYOUT[p.cell] == KSpace))
      | PHold(h) => isHoldKey(LAYOUT[h.cell]) and not(reading(kb))
                    and h.anchor >= 0 and h.anchor <= kb.text.length()
                    and h.base >= 0 and h.base <= kb.text.length()
    },
  }
}
