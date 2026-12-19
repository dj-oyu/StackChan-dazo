// -*- mode: Bluespec; -*-
// StackChan（zclaw 版）の状態遷移の仕様。docs/zclaw-redesign-plan.md §15 と spec/README.md を参照。
//
// 状態は 1 つの記録 w にまとめる。遷移はすべて「条件 canX(w)」と「純粋な関数 fX(w)」の組で、
// C の実装もこの形（入出力なしの関数）に合わせる。
//
//   quint test stackchan_test.qnt
//   quint run stackchan.qnt --invariant=safety --max-steps=60 --max-samples=20000
module stackchan {
  import kbd.* from "./kbd"
  import voice.* from "./voice"

  // ============================================================
  // 型
  // ============================================================
  type Screen = Boot | Onboarding | Avatar | Settings
  // Sentry: セントリーモード（スマホのブラウザから映像を見て首を動かす。止まったら Telegram に知らせる）
  // VChat: 本体だけで聞いて、考えて、喋る会話（spec/voice.qnt）。Talk は Realtime の会話
  type Mode = Idle | Talk | Announce | Sentry | VChat
  // AI プロバイダー: テキストだけ（Claude など。呼びかけると VChat）/ Realtime の音声を持つ（呼びかけると Talk）
  type Provider = PText | PRealtime
  type TalkPhase = TNone | TConnecting | TListening | TResponding
  // 本体での文字入力（4×4 のフリック + SKK）: 閉じている / 設定の項目 / エージェントへの頼みごと
  type Kbd = KOff | KSetting | KAsk
  // ホームに重ねて出すログ: 閉じている / 要点（と警告・エラー） / 全部
  type LogView = LOff | LBrief | LAll
  // 3D の顔の服装: 普段の姿 / ハッカーの服（C は NVS にも保存する）
  type Outfit = Bare | Hacker

  type Res = {
    wakenet: bool,     // AFE + WakeNet（内部 SRAM）
    tracker: bool,     // UHD 人物追跡（カメラの持ち主）
    idleMotion: bool,  // 待機中の首と表情
    beat: bool,        // ビート検出（AFE の上で動く）
    realtime: bool,    // Realtime 音声の WSS
    tts: bool,         // sanoTTS（内部 SRAM の arena）
    stt: bool,         // 文字起こし（VChat で聞いている間）
    display: bool,     // LCD のバックライト
    camera: bool,      // セントリーモードの配信と映像の比べ（カメラの持ち主）
  }

  // 首・表情の取り合い
  type Channel = Head | Face
  type ReqSrc = Remote | Tool | Status | Tracker | IdleAnim | Beat
  type Own = NoOwner | Owner(ReqSrc)

  // エージェント
  type Source = FromTelegram | FromCron | FromVoice | FromDevice   // FromDevice: 本体で打った頼みごと（返事は画面に出す）
  type TgMsg = Chat | CmdStop | CmdResume
  type ToolKind = Motion | Photo | CronSet | WearBare | WearHacker | Draw
  // TOk は「受け付けて始めた」。効いたかどうかは確かめない。ほかは、実行していない
  type ToolOutcome = TOk | TBadArgs | TUnknown | TDenied | TBusy
  type Call = { id: int, kind: ToolKind }
  type Entry =
    | EUser
    | EText
    | EToolUse(Call)
    | EToolResult({ id: int, outcome: ToolOutcome, isError: bool })
  type LlmResp =
    | RText                    // stop_reason = end_turn
    | RTools(List[ToolKind])   // stop_reason = tool_use（1 つ以上）
    | RTruncated               // stop_reason = max_tokens
    | ErrRetryable             // タイムアウト / 5xx / 429 / 529 / 通信断
    | ErrFatal                 // 400 / 401 / 403
    | ErrParse                 // JSON が壊れている / バッファに入らない
    | RRateLimited             // 端末側の回数制限
    | RPaused                  // stop_reason = pause_turn（サーバー側のツールの途中。同じ会話を送って続きを頼む）
  type Phase = Ready | AwaitLlm | Backoff | RunTool | Done
  type FailReason = FTruncated | FRejected | FBadResponse | FRateLimited | FUnreachable | FMaxRounds
  type Result = NoResult | Replied | Failed(FailReason)
  type Mood = Calm | Thinking | Replying | Sorry   // エージェントの様子。待機中の顔と首の動きを選ぶ
  type Pre = Allow | Block(ToolOutcome)

  // 起こった遷移と、その引数（トレースから C で再生するため。C の sc_event_t と同じ形）
  type Event = {
    name: str, ok: bool, how: AnnounceEnd, msg: TgMsg, ran: ToolOutcome, llm: LlmResp,
    arg: int,   // キーボード: kbDown のマス（0〜15）/ kbMove の向き（dirIndex）/ kbSlide の字数 / kbdSetting の項目
  }

  type Agent = {
    phase: Phase,
    source: Source,
    round: int,
    attempt: int,
    pending: List[Call],
    history: List[Entry],
    turnStart: int,
    replies: int,
    result: Result,
    paused: bool,
    inbox: List[Source],
  }

  // ツールを処理した記録（実行したときの状況つき）
  type Exec = { id: int, kind: ToolKind, outcome: ToolOutcome, source: Source, mode: Mode, screen: Screen }

  // 「黙って消えない」を確かめるための数
  type Counters = {
    fired: int, spoken: int, interrupted: int, bannered: int, dropped: int,
    inboxDropped: int, pausedDropped: int, lostTurns: int, talkFailed: int,
    stallAlerts: int,   // セントリーモードで「止まった」と Telegram に知らせた回数
    saves: int,         // 本体で打った設定を保存した回数（保存するのは kbdItem の項目）
  }

  type World = {
    // 画面
    screen: Screen, asleep: bool,
    // 初期設定の画面（Onboarding）に出す、Telegram の準備の手順のページ（0 から）
    guide: int,
    // 本体のキーボードが開いているか、何を打っているか
    kbd: Kbd,
    kb: Kb,      // キーボードの中身（spec/kbd.qnt）。閉じているときは空
    kbdItem: int,   // 打っている設定の項目。閉じたあとも、次に開くまで残る
    // ホームの入力欄が出ているか、頼みごとの下書き（閉じている間だけ持つ。再起動で消える）
    field: bool, draft: Kb,
    // ログと、何ページ前を見ているか（0 がいちばん新しい）。返事の吹き出しの、まだ読んでいないページ数（0 なら出さない）
    log: LogView, logBack: int, bubble: int,
    outfit: Outfit,   // 再起動しても残る
    provider: Provider,   // 再起動しても残る
    stream: bool,   // カメラの映像を隣の画面に流している（docs/video-stream.md。再起動で消える）
    // 設定済みか（起動のときに決まり、再起動まで変わらない）/ 時刻が合ったか / 定期実行の数
    configured: bool, timeSynced: bool, cronCount: int,
    // 通信
    wifi: bool, internet: bool, tailnet: bool, remote: bool,
    // 本体のモードと資源
    mode: Mode, res: Res, talk: TalkPhase, queue: int, person: bool,
    voice: Voice,   // VChat の中身（spec/voice.qnt）
    // セントリーモード: 映像が続けて変わらなかった回数 / 始めてから（前に知らせてから）動きを見たか
    still: int, sawMotion: bool,
    // 首・表情への要求
    req: Set[(Channel, ReqSrc)],
    // エージェント
    ag: Agent,
    execs: List[Exec], nextId: int,
    n: Counters,
  }

  // ============================================================
  // 定数（C の config.h と同じ値）
  // ============================================================
  pure val MAX_QUEUE = 3            // 通知のキュー
  pure val MAX_INBOX = 4            // エージェントの受信キュー
  pure val MAX_CRON = 16            // 定期実行の数（zclaw CRON_MAX_ENTRIES）
  pure val MAX_ROUNDS = 5           // zclaw MAX_TOOL_ROUNDS
  pure val MAX_TOOLS = 4            // 1 つの返事で受けるツールの呼び出し。絵と曲に、動きや着替えが付く
  pure val MAX_HISTORY = 24         // 会話の履歴がこれ以上なら、次のターンの始めに全部忘れる
  pure val MAX_ATTEMPTS = 3         // zclaw LLM_MAX_RETRIES
  pure val STALL_CHECKS = 5         // セントリーモード: 何回続けて変わらなければ「止まった」か（C は 1 分ごとに比べる）
  pure val SETTING_ITEMS = 6        // 本体で打てる設定（Wi-Fi の名前とパスワード、Telegram の token と chat ID、Tailscale の鍵、Claude の鍵）
  pure val LOG_BACK_MAX = 99        // ログをさかのぼれるページ数
  pure val BUBBLE_MAX = 999         // 吹き出しのページ数
  pure val TG_GUIDE_PAGES = 7       // Telegram の準備の手順のページ数（docs/telegram-setup.html と同じ流れ）

  pure val RES_OFF: Res = {
    wakenet: false, tracker: false, idleMotion: false, beat: false,
    realtime: false, tts: false, stt: false, display: false, camera: false,
  }
  pure val KB_CLOSED: Kb = kbStart(MKana)
  pure val RES_SCREEN_ONLY: Res = { ...RES_OFF, display: true }
  pure val ZERO: Counters = {
    fired: 0, spoken: 0, interrupted: 0, bannered: 0, dropped: 0,
    inboxDropped: 0, pausedDropped: 0, lostTurns: 0, talkFailed: 0, stallAlerts: 0, saves: 0,
  }
  pure val AGENT0: Agent = {
    phase: Ready, source: FromTelegram, round: 0, attempt: 0, pending: List(),
    history: List(), turnStart: 0, replies: 0, result: NoResult, paused: false, inbox: List(),
  }

  // ============================================================
  // 方針（純粋な関数。C では sc_core.c の「方針」に 1 対 1 で置く）
  // ============================================================
  // ==== policy ====
  // 資源の表: (画面, モード, 画面が消えているか) → 動かしておくもの
  // 本体で文字を打っている間は首を止め、ウェイクワードも聞かない（画面だけ）
  pure def wantRes(s: Screen, m: Mode, asleep: bool, k: Kbd, vp: VPhase): Res = {
    val home = s == Avatar
    val typing = k != KOff
    val idleAwake = home and m == Idle and not(asleep) and not(typing)
    {
      wakenet:    home and m == Idle and not(typing),   // 画面が消えていてもウェイクワードは聞く
      tracker:    idleAwake,
      idleMotion: idleAwake,
      beat:       idleAwake,
      realtime:   home and m == Talk,
      tts:        home and (m == Announce or (m == VChat and vp == VSpeaking)),
      stt:        home and m == VChat and vp == VListening,
      display:    not(asleep),
      camera:     home and m == Sentry,
    }
  }

  // 内蔵 RAM の作業領域（アリーナ）を使っているものの数: 音声合成 / 文字起こし / 待ち受け（WakeNet と追跡）/ カメラ / Realtime。
  // どれも重いので、同時には動かさない（arenaOneOwner）。実際の受け渡しは devices/arena.cpp と、止めてから始める mode.cpp
  pure def arenaUsers(r: Res): int =
    [r.tts, r.stt, r.wakenet or r.tracker, r.camera, r.realtime].select(b => b).length()

  // 優先度: 遠隔操作 > ツール > モードの表示 > 追跡・ビート > 待機の動き
  pure def prio(s: ReqSrc): int = match s {
    | Remote => 5
    | Tool => 4
    | Status => 3
    | Tracker => 2
    | Beat => 2
    | IdleAnim => 1
  }

  // どの要求元がどれを動かせるか
  pure def mayDrive(s: ReqSrc, ch: Channel): bool = match s {
    | Remote => ch == Head     // スマホからは首だけ
    | Tool => true
    | Status => ch == Face
    | Tracker => ch == Head
    | IdleAnim => true
    | Beat => ch == Face
  }

  // 1 つの出力を動かすのは、優先度が一番高い要求だけ（同じ出力で同じ優先度にはならない）
  pure def ownerOf(req: Set[(Channel, ReqSrc)], ch: Channel): Own =
    req.filter(r => r._1 == ch).fold(NoOwner, (o, r) => match o {
      | NoOwner => Owner(r._2)
      | Owner(cur) => if (prio(r._2) > prio(cur)) Owner(r._2) else o
    })

  // 写真を撮ってよいとき: 声の会話（VChat）からは会話の間、ほかからは待機中か見張りの間のホーム
  pure def photoOk(src: Source, m: Mode, s: Screen): bool =
    if (src == FromVoice) m == VChat else (m == Idle or m == Sentry) and s == Avatar

  // 実行の前の検査（Allow なら実行してよい）
  pure def precheck(w: World, k: ToolKind, src: Source): Pre =
    if (k == CronSet and src == FromCron) Block(TDenied)
    else if (k == CronSet and w.cronCount >= MAX_CRON) Block(TDenied)
    else if (k == Photo) (if (photoOk(src, w.mode, w.screen)) Allow else Block(TBusy))
    else if (k == Motion) (if (w.screen == Avatar and w.kbd == KOff and w.mode != Sentry) Allow else Block(TBusy))   // Settings・文字入力中・見張りの間は首を動かさない
    else Allow

  // 喋っている（音声合成は重いので、この間は画面と音のほかは何も進めない。エージェントも止める）
  pure def speaking(w: World): bool = w.res.tts

  // エージェントが動いてよい画面（起動中・初期設定の画面では動かさない）
  pure def agentActive(w: World): bool =
    w.configured and (w.screen == Avatar or w.screen == Settings)
  // ==== end policy ====

  // ============================================================
  // 状態と初期状態
  // ============================================================
  var w: World
  var ev: Event   // 直前の遷移とその引数
  var obs: Obs    // 状態から計算できる値（C の公開関数の答え合わせに使う）

  // 首・表情を今どれが動かしているか / エージェントの様子
  type Obs = {
    head: Own, face: Own, mood: Mood,
    // キーボードの画面に見えるもの: 16 のマスの字 / 押したキーの中の 5 方向の字 / 光っている所 / ⌫ の長押しで選んだ範囲
    kbCells: List[str], kbInner: List[str], kbLitCell: int, kbLitInner: int, kbSel: (int, int), kbCand: List[str],
    kbHints: List[List[str]],   // 英字・数字のモードで、押す前のキーに小さく出す 4 方向の字
    can: Set[(str, int)],       // 許される遷移と引数（canList）
  }
  pure def moodOf(a: Agent): Mood = match a.phase {
    | Ready => Calm
    | Done => if (a.result == Replied) Replying else Sorry
    | _ => Thinking
  }
  pure def observe(w: World): Obs = {
    head: ownerOf(w.req, Head), face: ownerOf(w.req, Face), mood: moodOf(w.ag),
    kbCells: 0.to(15).fold([], (l, c) => l.append(shown(w.kb, c))),
    kbInner: DIRS.foldl([], (l, d) => l.append(inner(w.kb, d))),
    kbLitCell: litCell(w.kb), kbLitInner: litInner(w.kb), kbSel: selection(w.kb), kbCand: cand(w.kb),
    kbHints: 0.to(15).fold([], (l, c) => l.append([DL, DU, DR, DD].foldl([], (h, d) => h.append(hint(w.kb, c, d))))),
    can: canList(w),
  }

  // 許される遷移と引数の一覧（C の sc_can の答え合わせに使う）。引数のない遷移は 0。
  // 列挙型の引数は C の表の番号。範囲の外の引数も試し、断られることを確かめる
  pure val DIR_AT = [DC, DL, DU, DR, DD]
  pure val RAN_AT = [TOk, TBadArgs, TUnknown, TDenied, TBusy]
  pure val LLM_AT = [RText, RText, RTruncated, ErrRetryable, ErrFatal, ErrParse, RRateLimited, RPaused]   // 1 番の RTools は道具の数で試す
  pure def canList(w: World): Set[(str, int)] = {
    val plain = Set(
      ("bootDone", canBootDone(w)), ("onboardSkip", canOnboardSkip(w)), ("guideNext", canGuideNext(w)), ("guidePrev", canGuidePrev(w)),
      ("settingsOpen", canSettingsOpen(w)), ("settingsClose", canSettingsClose(w)),
      ("settingsReboot", canSettingsReboot(w)), ("outfitNext", canOutfitNext(w)), ("providerNext", canProviderNext(w)), ("logOpen", canLogOpen(w)),
      ("streamToggle", canStreamToggle(w)), ("streamEnd", canStreamEnd(w)),
      ("logSwitch", canLogSwitch(w)), ("logClose", canLogClose(w)), ("sleep", canSleep(w)),
      ("touch", canTouch(w)), ("kbdAsk", canKbdAsk(w)), ("kbdCancel", canKbdCancel(w)), ("kbHold", canKbHold(w)), ("kbUp", canKbUp(w)), ("slideReply", canSlideReply(w)),
      ("wifiUp", canWifiUp(w)), ("wifiDown", canWifiDown(w)), ("internetUp", canInternetUp(w)),
      ("tailnetUp", canTailnetUp(w)), ("tailnetDown", canTailnetDown(w)), ("remoteConnect", canRemoteConnect(w)),
      ("remoteDisconnect", canRemoteDisconnect(w)), ("remoteCmd", canRemoteCmd(w)), ("sentryStart", canSentryStart(w)),
      ("sentryStop", canSentryStop(w)), ("remoteRelease", canRemoteRelease(w)), ("ntpSync", canNtpSync(w)), ("wake", canWake(w)),
      ("heard", canHeard(w)), ("heardNothing", canHeardNothing(w)), ("chatReply", canChatReply(w)), ("speakEnd", canSpeakEnd(w)),
      ("talkConnected", canTalkConnected(w)), ("talkConnectFail", canTalkConnectFail(w)), ("userSpoke", canUserSpoke(w)),
      ("responseDone", canResponseDone(w)), ("bargeIn", canBargeIn(w)), ("talkEnd", canTalkEnd(w)), ("talkDrop", canTalkDrop(w)),
      ("noticeIn", true), ("drainQueue", canDrainQueue(w)), ("announceEnd", canAnnounceEnd(w)), ("personFound", canPersonFound(w)), ("personLost", canPersonLost(w)),
      ("beatOn", canBeatOn(w)), ("beatOff", canBeatOff(w)), ("toolLeaseExpire", canToolLeaseExpire(w)), ("bubbleExpire", canBubbleExpire(w)), ("cronFire", canCronFire(w)),
      ("agentStart", canAgentStart(w)), ("backoffElapsed", canBackoffElapsed(w)), ("finish", canFinish(w)), ("sentryFrame", canSentryFrame(w)),
    ).filter(p => p._2).map(p => (p._1, 0))
    def args(name: str, xs: Set[int], ok: int => bool): Set[(str, int)] = xs.filter(ok).map(x => (name, x))
    plain
      .union(args("logScroll", (-2).to(2), d => canLogScroll(w, d)))
      .union(args("bubbleShow", Set(0, 1, BUBBLE_MAX, BUBBLE_MAX + 1), n => canBubbleShow(w, n)))
      .union(args("kbdSetting", (-1).to(SETTING_ITEMS), i => canKbdSetting(w, i)))
      .union(args("kbDown", (-1).to(16), c => canKbDown(w, c)))
      .union(args("kbMove", 0.to(4), i => canKbMove(w, DIR_AT[i])))
      .union(args("kbSlide", (-3).to(3), n => canKbSlide(w, n)))
      .union(args("runTool", 0.to(4), i => canRunTool(w, RAN_AT[i])))
      .union(args("tgArrive", 0.to(2), i => canTgArrive(w, [Chat, CmdStop, CmdResume][i])))
      .union(args("llm", Set(0, 2, 3, 4, 5, 6, 7), i => canLlm(w, LLM_AT[i])))
      .union(args("llm", 10.to(11 + MAX_TOOLS), i => canLlm(w, RTools([Motion, Motion, Motion, Motion, Motion].slice(0, i - 10)))))
  }

  // 遷移はすべてこれで次の状態にする
  action moveTo(w2: World, e: Event): bool = all { w' = w2, ev' = e, obs' = observe(w2) }

  pure val EV0: Event = {
    name: "init", ok: false, how: EndDone, msg: Chat, ran: TOk, llm: RText, arg: 0,
  }

  pure def world0(configured: bool, outfit: Outfit, provider: Provider): World = {
    screen: Boot, asleep: false, guide: 0, kbd: KOff, kb: KB_CLOSED, kbdItem: 0,
    field: false, draft: KB_CLOSED, log: LOff, logBack: 0, bubble: 0, outfit: outfit, provider: provider, stream: false,
    configured: configured, timeSynced: false, cronCount: 0,
    wifi: false, internet: false, tailnet: false, remote: false,
    mode: Idle, res: wantRes(Boot, Idle, false, KOff, VIdle), talk: TNone, queue: 0, person: false,
    voice: VOICE0,
    still: 0, sawMotion: false,
    req: Set(),
    ag: AGENT0, execs: List(), nextId: 0, n: ZERO,
  }

  action initAs(configured: bool, outfit: Outfit, provider: Provider): bool = moveTo(world0(configured, outfit, provider), EV0)
  action initWorn(configured: bool, outfit: Outfit): bool = initAs(configured, outfit, PText)
  action initWith(configured: bool): bool = initWorn(configured, Bare)

  action init = {
    nondet c = Set(true, false).oneOf()
    nondet o = Set(Bare, Hacker).oneOf()
    nondet p = Set(PText, PRealtime).oneOf()
    initAs(c, o, p)
  }

  // ============================================================
  // 遷移（条件 canX と関数 fX）
  // ============================================================
  // ==== core ====
  // 画面とモードを変えるときは必ずここを通す（exit → enter）。
  // 表 wantRes に合わせて資源を切り替え、止まった側の要求を消し、始まった側の要求を出す。
  // キーボードもここで開け閉めする（k）。画面やモードを変える go は、いつもキーボードを閉じる
  pure def go(w: World, s: Screen, m: Mode, asleep: bool): World = goK(w, s, m, asleep, KOff)
  pure def goK(w: World, s: Screen, m: Mode, asleep: bool, k: Kbd): World = {
    val vo = if (m == VChat) w.voice else vEnd(w.voice)   // VChat を出たら、音声チャットは終わる
    val r = wantRes(s, m, asleep, k, vo.phase)
    val keepTracker = r.tracker and w.res.tracker
    val keepBeat = r.beat and w.res.beat
    val base = w.req.filter(x => and {
      x._2 != IdleAnim, x._2 != Status,
      ((k != KOff or m == Sentry) and x._1 == Head) implies x._2 == Remote,   // 打ち始めたら・見張りの間は、首はスマホだけ
      x._2 == Tracker implies keepTracker,
      x._2 == Beat implies keepBeat,
    })
    val withIdle = if (r.idleMotion) base.union(Set((Head, IdleAnim), (Face, IdleAnim))) else base
    val withStatus = if (m != Idle) withIdle.union(Set((Face, Status))) else withIdle
    {
      ...w,
      screen: s, mode: m, asleep: asleep, res: r, voice: vo, kbd: k, kb: if (k == KOff) KB_CLOSED else w.kb, field: false, log: LOff, logBack: 0,
      req: if (s == Avatar) withStatus else Set(),
      person: w.person and keepTracker,
      talk: if (m == Talk) TConnecting else TNone,   // Talk と Sentry には Idle からしか入らないので、入るたびに最初から
      still: 0, sawMotion: false,
    }
  }
  // ==== end core ====

  // ==== boot ====
  pure def canBootDone(w: World): bool = w.screen == Boot
  pure def fBootDone(w: World): World = go(w, if (w.configured) Avatar else Onboarding, Idle, false)

  // 初期設定の画面: 設定は PC から書く（agent/provision.ps1）か、長押しで飛ばして（onboardSkip）設定画面のキーボードで打つ。
  // どちらも、保存した設定は再起動のあとで効く。待つ間は Telegram の準備の手順を出す
  pure def canOnboardSkip(w: World): bool = w.screen == Onboarding
  pure def fOnboardSkip(w: World): World = { ...go(w, Avatar, Idle, false), guide: 0 }
  // 手順のページを送る・戻す（画面の右・左をタッチ）
  pure def canGuideNext(w: World): bool = w.screen == Onboarding and w.guide < TG_GUIDE_PAGES - 1
  pure def fGuideNext(w: World): World = { ...w, guide: w.guide + 1 }
  pure def canGuidePrev(w: World): bool = w.screen == Onboarding and w.guide > 0
  pure def fGuidePrev(w: World): World = { ...w, guide: w.guide - 1 }

  pure def canSettingsOpen(w: World): bool = w.screen == Avatar and w.mode == Idle and not(w.asleep) and w.kbd == KOff
  pure def fSettingsOpen(w: World): World = go(w, Settings, Idle, false)
  pure def canSettingsClose(w: World): bool = w.screen == Settings and w.kbd == KOff
  pure def fSettingsClose(w: World): World = go(w, Avatar, Idle, false)
  pure def canSettingsReboot(w: World): bool = w.screen == Settings and w.kbd == KOff
  // 再起動: RAM の状態はすべて消える。消えたもの（積んだ通知・途中のターン・受信キュー）は数に残す。
  // 残るのは、保存されているもの（設定済みか・服・プロバイダー・定期実行）と、確かめるための記録
  pure def fSettingsReboot(w: World): World = {
    ...world0(w.configured, w.outfit, w.provider),
    cronCount: w.cronCount, voice: w.voice, execs: w.execs, nextId: w.nextId,
    n: {
      ...w.n,
      dropped: w.n.dropped + w.queue,
      lostTurns: w.n.lostTurns + (if (w.ag.phase != Ready) 1 else 0),
      inboxDropped: w.n.inboxDropped + w.ag.inbox.length(),
    },
  }

  // 設定画面で次の服に替える（最後の次は普段の姿）
  pure def canOutfitNext(w: World): bool = w.screen == Settings and w.kbd == KOff
  pure def fOutfitNext(w: World): World = { ...w, outfit: if (w.outfit == Bare) Hacker else Bare }
  // 設定画面で AI プロバイダーを替える
  pure def canProviderNext(w: World): bool = w.screen == Settings and w.kbd == KOff
  pure def fProviderNext(w: World): World = { ...w, provider: if (w.provider == PText) PRealtime else PText }
  // 設定画面のボタンで、カメラの映像を隣の画面に流す / 止める。隣の画面が触られたら終わる（どの画面でも受ける）
  pure def canStreamToggle(w: World): bool = w.screen == Settings and w.kbd == KOff
  pure def canStreamEnd(w: World): bool = w.stream

  // 無操作で画面を消す（Idle のときだけ。本体には、まだ消すきっかけがない）。タッチでつける / 吹き出しを次のページに進める / ホームの入力欄を出す
  pure def canSleep(w: World): bool = w.screen == Avatar and w.mode == Idle and not(w.asleep) and w.kbd == KOff
  pure def fSleep(w: World): World = go(w, Avatar, Idle, true)
  pure def canTouch(w: World): bool = w.screen == Avatar and
    (w.asleep or (w.mode == Idle and w.kbd == KOff and w.log == LOff and w.configured and not(w.field)))
  pure def fTouch(w: World): World =
    if (w.asleep) go(w, Avatar, Idle, false)   // 消えているのは Idle の間だけ
    else if (w.bubble > 0) { ...w, bubble: w.bubble - 1 } else { ...w, field: true }

  // ログ。隅のマークの長押しで開く。重ねて出すだけなので、エージェントはそのまま進む
  pure def canLogOpen(w: World): bool =
    w.screen == Avatar and w.mode == Idle and not(w.asleep) and w.kbd == KOff and w.log == LOff
  pure def fLogOpen(w: World): World = { ...w, log: LBrief, field: false }
  pure def canLogSwitch(w: World): bool = w.log != LOff
  pure def fLogSwitch(w: World): World = { ...w, log: if (w.log == LBrief) LAll else LBrief, logBack: 0 }
  // d は、1 で 1 ページ古いほうへ、-1 で新しいほうへ
  pure def canLogScroll(w: World, d: int): bool =
    w.log != LOff and (d == 1 or d == -1) and w.logBack + d >= 0 and w.logBack + d <= LOG_BACK_MAX
  pure def fLogScroll(w: World, d: int): World = { ...w, logBack: w.logBack + d }
  pure def canLogClose(w: World): bool = w.log != LOff
  pure def fLogClose(w: World): World = { ...w, log: LOff, logBack: 0 }

  // 本体への返事が届いた。ホームに戻るまで残る
  pure def canBubbleShow(w: World, n: int): bool = agentActive(w) and n >= 1 and n <= BUBBLE_MAX
  pure def fBubbleShow(w: World, n: int): World = { ...w, bubble: n, field: false }
  // 見えるようになってから 30 秒さわらなければ消える（時間は本体が数える）
  pure def canBubbleExpire(w: World): bool = w.bubble > 0
  pure def fBubbleExpire(w: World): World = { ...w, bubble: 0 }

  // 本体のキーボード。設定の項目は設定画面で、頼みごとはホームの入力欄から打つ。
  // 打っている途中の字を消さないように、打っている間は通知・消灯・画面の切り替えを待たせる
  pure def canKbdSetting(w: World, idx: int): bool =
    idx >= 0 and idx < SETTING_ITEMS and w.kbd == KOff and w.screen == Settings
  pure def fKbdSetting(w: World, idx: int): World = { ...w, kbd: KSetting, kbdItem: idx, kb: kbStart(MAlpha) }   // 鍵や token は英字から
  pure def canKbdAsk(w: World): bool = w.field
  pure def fKbdAsk(w: World): World = { ...goK(w, Avatar, Idle, false, KAsk), kb: w.draft, draft: KB_CLOSED }   // 下書きの続きから
  // 閉じると、打った字も押している途中の操作も捨てる
  pure def closeKbd(w: World): World =
    if (w.kbd == KAsk) go(w, Avatar, Idle, false) else { ...w, kbd: KOff, kb: KB_CLOSED }
  // 送らずに閉じる（▽。キーボードに 1 分さわらないとき）。頼みごとは、押している途中の操作のほかを下書きに残して入力欄に戻る。
  // キーボードが開いていなければ、入力欄を消す（5 秒さわらないとき）
  pure def canKbdCancel(w: World): bool = w.kbd != KOff or w.field
  pure def fKbdCancel(w: World): World =
    if (w.kbd == KAsk) { ...closeKbd(w), field: w.bubble == 0, draft: { ...w.kb, press: PNone } }
    else if (w.kbd == KSetting) closeKbd(w) else { ...w, field: false }
  // 決定（読みがないときに確定のキーを離す）。頼みごとは受信キューに入れる。設定は、空でなければ保存する。
  // 空の頼みごと・受信キューがいっぱい・止められているときは決定しない（字は残る）
  // Guition の Producer 表示も既存の Draw の一種。USB のタップは Touch → KbdAsk に写す。
  // 拍・音声と表示素材は PC 側で管理し、首と本体スピーカーの所有者は変えない。
  // 写真は KAsk の本体タッチでのみ扱う一時データ。プレビューと破棄は World を変えず、
  // 確定時だけ FromDevice の本文に添える。ToolKind からカメラを呼ばない。
  pure def canKbdSubmit(w: World): bool =
    w.kbd == KSetting or
    (w.kbd == KAsk and w.kb.text.length() > 0 and not(w.ag.paused) and w.ag.inbox.length() < MAX_INBOX)
  pure def fKbdSubmit(w: World): World =
    if (w.kbd == KAsk) { ...closeKbd(w), ag: { ...w.ag, inbox: w.ag.inbox.append(FromDevice) } }
    else { ...closeKbd(w), n: { ...w.n, saves: w.n.saves + (if (w.kb.text.length() > 0) 1 else 0) } }

  // 指の出来事（キーボードが開いているときだけ。指は 1 本だけ見る）
  pure def canKbDown(w: World, cell: int): bool = w.kbd != KOff and w.kb.press == PNone and cell >= 0 and cell < 16
  pure def fKbDown(w: World, cell: int): World = { ...w, kb: kbDownTo(w.kb, cell) }
  pure def canKbMove(w: World, d: Dir): bool = w.kbd != KOff and canMoveDir(w.kb)
  pure def fKbMove(w: World, d: Dir): World = { ...w, kb: kbMoveTo(w.kb, d) }
  pure def canKbHold(w: World): bool = w.kbd != KOff and canHold(w.kb)
  pure def fKbHold(w: World): World = { ...w, kb: kbHoldTo(w.kb) }
  pure def canKbSlide(w: World, n: int): bool = w.kbd != KOff and canSlide(w.kb)
  pure def fKbSlide(w: World, n: int): World = { ...w, kb: kbSlideTo(w.kb, n) }
  // スライドの返事: 隣の画面で <a href="#reply"> が押された。中の文字を、本体で打った文として渡す（spec/slides.qnt の reply）
  pure def canSlideReply(w: World): bool = not(w.ag.paused) and w.ag.inbox.length() < MAX_INBOX
  pure def fSlideReply(w: World): World = { ...w, ag: { ...w.ag, inbox: w.ag.inbox.append(FromDevice) } }
  pure def canKbUp(w: World): bool = w.kbd != KOff and w.kb.press != PNone
  pure def fKbUp(w: World): World =
    if (isSubmit(w.kb)) (if (canKbdSubmit(w)) fKbdSubmit(w) else { ...w, kb: kbUpTo(w.kb) })
    else { ...w, kb: kbUpTo(w.kb) }
  // ==== end boot ====

  // ==== net ====
  // 遠隔操作の要求を消す
  pure def dropRemote(w: World): World = { ...w, remote: false, req: w.req.filter(x => x._2 != Remote) }

  // 会話が続けられなくなった: Idle に戻して失敗を数える
  pure def failTalk(w: World): World =
    if (w.mode == Talk) {
      val g = go(w, w.screen, Idle, false)
      { ...g, n: { ...g.n, talkFailed: g.n.talkFailed + 1 } }
    } else w

  // 通信は Wi-Fi の上にインターネット、その上に tailnet（netLayered）。落ちるのを本体が知るのは Wi-Fi だけで、上もまとめて落ちる。
  // 遠隔操作（スマホのブラウザ）も Wi-Fi が落ちたら切れる
  pure def canWifiUp(w: World): bool = w.configured and not(w.wifi) and (w.screen == Avatar or w.screen == Settings)
  pure def fWifiUp(w: World): World = { ...w, wifi: true }
  pure def canWifiDown(w: World): bool = w.wifi
  pure def fWifiDown(w: World): World = failTalk(dropRemote({ ...w, wifi: false, internet: false, tailnet: false }))
  // IP が取れたら、インターネットにも出られるとみなす
  pure def canInternetUp(w: World): bool = w.wifi and not(w.internet)
  pure def fInternetUp(w: World): World = { ...w, internet: true }

  // Tailscale（microlink）。調整サーバーにつなぐのでインターネットが要る。tailnet だけが落ちても、つながっている遠隔操作はそのまま
  // （口が閉じたら remoteDisconnect）
  pure def canTailnetUp(w: World): bool = w.internet and not(w.tailnet)
  pure def fTailnetUp(w: World): World = { ...w, tailnet: true }
  pure def canTailnetDown(w: World): bool = w.tailnet
  pure def fTailnetDown(w: World): World = { ...w, tailnet: false }

  // スマホのブラウザが、家の Wi-Fi（LAN）か tailnet 越しに本体のページを開いた。どちらも Wi-Fi の上なので、条件は Wi-Fi だけ
  pure def canRemoteConnect(w: World): bool = w.wifi and not(w.remote)
  pure def fRemoteConnect(w: World): World = { ...w, remote: true }
  pure def canRemoteDisconnect(w: World): bool = w.remote
  pure def fRemoteDisconnect(w: World): World = dropRemote(w)

  // 遠隔操作のコマンド: 首を一番強い優先度で持つ（表情はそのまま動く）。画面が消えていればつける
  pure def canRemoteCmd(w: World): bool = w.remote and w.screen == Avatar
  // 見張りの間に首を動かしたら、映像を比べ直す（動いた分を「動き」とも「止まり」とも数えない）
  pure def fRemoteCmd(w: World): World = {
    val w1 = if (w.asleep) go(w, Avatar, Idle, false) else w
    { ...w1, req: w1.req.union(Set((Head, Remote))), still: 0 }
  }
  // 最後のコマンドから一定時間たった
  pure def canRemoteRelease(w: World): bool = w.req.exists(x => x._2 == Remote)
  pure def fRemoteRelease(w: World): World = { ...w, req: w.req.filter(x => x._2 != Remote) }

  // ---------- セントリーモード ----------
  // スマホのブラウザ（遠隔操作でつないでいる。LAN でも tailnet 越しでもよい）から始める。画面が消えていればつける
  pure def canSentryStart(w: World): bool = and {
    w.remote, w.screen == Avatar, w.mode == Idle, w.kbd == KOff,
  }
  pure def fSentryStart(w: World): World = go(w, Avatar, Sentry, false)
  // ブラウザの「終える」か、本体の画面の長押しで終える
  pure def canSentryStop(w: World): bool = w.mode == Sentry
  pure def fSentryStop(w: World): World = go(w, Avatar, Idle, false)
  // 映像を前と比べた（C は 1 分ごと）。動いていたものが STALL_CHECKS 回続けて変わらなければ、写真つきで Telegram に 1 回知らせる。
  // 知らせられない（インターネットがない）間は数えたまま待ち、つながってから最初の比べで知らせる
  pure def canSentryFrame(w: World): bool = w.mode == Sentry
  pure def fSentryFrame(w: World, changed: bool): World =
    if (changed) { ...w, still: 0, sawMotion: true }
    else {
      val st = if (w.still < STALL_CHECKS) w.still + 1 else STALL_CHECKS
      if (st == STALL_CHECKS and w.sawMotion and w.internet)
        { ...w, still: st, sawMotion: false, n: { ...w.n, stallAlerts: w.n.stallAlerts + 1 } }
      else { ...w, still: st }
    }

  // 時刻合わせ（cron の前提）
  pure def canNtpSync(w: World): bool = w.internet and not(w.timeSynced)
  pure def fNtpSync(w: World): World = { ...w, timeSynced: true }
  // ==== end net ====

  // ==== mode ====
  // ---------- 通知 ----------
  // 通知が 1 つ届いた（AI の返事、コンソールの say。将来は cron の知らせなど）。積んでおき、読み上げは
  // エージェントが手すきになってから（drainQueue）。Realtime の会話中（Talk）といっぱいのときは、積まずに捨てて数える
  // （返事の文字は宛先に届いている。say には busy と答える）
  pure def noticeArrive(w: World): World = {
    val n1 = { ...w.n, fired: w.n.fired + 1 }
    if (w.mode != Talk and w.queue < MAX_QUEUE) { ...w, queue: w.queue + 1, n: n1 }
    else { ...w, n: { ...n1, dropped: n1.dropped + 1 } }
  }

  // 読み上げを始めるのは、エージェントが手すきのときだけ（喋っている間はエージェントを止めるので）
  pure def canDrainQueue(w: World): bool =
    w.screen == Avatar and w.mode == Idle and w.kbd == KOff and w.queue > 0 and w.ag.phase == Ready
  pure def fDrainQueue(w: World, ttsOk: bool): World = {
    val w1 = { ...w, queue: w.queue - 1 }
    if (ttsOk) go(w1, Avatar, Announce, false) else { ...w1, n: { ...w1.n, bannered: w1.n.bannered + 1 } }
  }

  // 読み上げの終わり: 音が止まった / タッチで黙らせた（本体は、読み上げ中のタッチをまだ拾わない。touch.cpp）
  pure def canAnnounceEnd(w: World): bool = w.mode == Announce
  pure def fAnnounceEnd(w: World, how: AnnounceEnd): World = {
    val g = go(w, Avatar, Idle, false)
    val n = g.n
    { ...g, n: match how {
      | EndDone => { ...n, spoken: n.spoken + 1 }
      | EndTouch => { ...n, interrupted: n.interrupted + 1 }
    } }
  }

  // ---------- ツール（Telegram・本体・声・cron のターンで共通） ----------
  pure def finalOutcome(w: World, k: ToolKind, src: Source, ran: ToolOutcome): ToolOutcome =
    match precheck(w, k, src) {
      | Block(o) => o
      | Allow => ran
    }

  // 受け付けたツールが本体に残すもの
  pure def toolEffect(w: World, k: ToolKind, o: ToolOutcome): World =
    if (o != TOk) w
    else match k {
      | Motion => { ...w, req: w.req.union(Set((Head, Tool), (Face, Tool))) }
      | Photo => w
      | CronSet => { ...w, cronCount: w.cronCount + 1 }
      | WearBare => { ...w, outfit: Bare }
      | WearHacker => { ...w, outfit: Hacker }
      | Draw => w   // 絵と曲は、ほかの画面（Guition）に出す
    }

  pure def logExec(w: World, c: Call, o: ToolOutcome, src: Source): World =
    { ...w, execs: w.execs.append({ id: c.id, kind: c.kind, outcome: o, source: src, mode: w.mode, screen: w.screen }) }

  // 呼ぶ側が渡してよい結果（事前の検査の結果は含めない）: 受け付けた / 引数が違う / ないツール
  pure def ranOk(ran: ToolOutcome): bool = ran == TOk or ran == TBadArgs or ran == TUnknown

  // ---------- 会話 ----------
  // 声からの頼みごとが、受信キューにもターンにも残っていない（前の会話の返事を、次の会話で喋らないため）
  pure def voiceFree(w: World): bool =
    w.ag.inbox.select(x => x == FromVoice) == List() and not(w.ag.phase != Ready and w.ag.source == FromVoice)
  // 呼びかけ。今は、画面がついているときの顔のタップだけ（touch.cpp）。ウェイクワード（WakeNet）は、まだつないでいない
  // （つなげば、画面が消えていても入れる）。
  // AI プロバイダーが Realtime の音声を持つなら Talk、テキストだけなら VChat（本体だけで聞いて喋る）
  pure def canWake(w: World): bool = and {
    w.screen == Avatar, w.mode == Idle, w.kbd == KOff, w.configured,
    if (w.provider == PRealtime) w.internet else (vCanWake(w.voice, w.internet) and voiceFree(w)),
  }
  pure def fWake(w: World): World =
    if (w.provider == PRealtime) go(w, Avatar, Talk, false)
    else go({ ...w, voice: vWake(w.voice) }, Avatar, VChat, false)

  // ---------- VChat（spec/voice.qnt の段階を進め、資源を表に合わせる） ----------
  pure def chatTo(w: World, v2: Voice): World =
    { ...w, voice: v2, res: wantRes(w.screen, w.mode, w.asleep, w.kbd, v2.phase) }
  // 聞き取れた頼みごとを、エージェントの受信キューに入れる。入れられない（満杯・止められている）ときは起こらない
  pure def canHeard(w: World): bool = and {
    w.mode == VChat, vCanHeard(w.voice), not(w.ag.paused), w.ag.inbox.length() < MAX_INBOX,
  }
  pure def fHeard(w: World): World =
    chatTo({ ...w, ag: { ...w.ag, inbox: w.ag.inbox.append(FromVoice) } }, vHeard(w.voice))
  // 黙ったまま時間が過ぎた / 何も聞き取れなかった / 頼みごとを渡せなかった / 返事の続きを聞いている間に曲が鳴り始めた（draw.h の song_hushes_mic）
  pure def canHeardNothing(w: World): bool = w.mode == VChat and w.voice.phase == VListening
  pure def fHeardNothing(w: World): World = go(w, Avatar, Idle, false)
  // 声からのターンが終わった。返事（失敗の知らせも）を読み上げる。ターンを片づける（finish）のはこのあと
  pure def canChatReply(w: World): bool = and {
    w.mode == VChat, vCanReply(w.voice), w.ag.phase == Done, w.ag.source == FromVoice,
  }
  pure def fChatReply(w: World, ttsOk: bool): World = chatTo(w, vReply(w.voice, ttsOk))
  pure def canSpeakEnd(w: World): bool = w.mode == VChat and vCanSpeakEnd(w.voice)
  pure def fSpeakEnd(w: World, how: AnnounceEnd): World = chatTo(w, vSpeakEnd(w.voice, how))

  // ---------- Talk（Realtime） ----------

  pure def canTalkConnected(w: World): bool = w.talk == TConnecting
  pure def fTalkConnected(w: World): World = { ...w, talk: TListening }
  pure def canTalkConnectFail(w: World): bool = w.talk == TConnecting
  pure def fTalkConnectFail(w: World): World = failTalk(w)

  // サーバー側の VAD が発話の終わりを検出した → 応答が始まる
  pure def canUserSpoke(w: World): bool = w.talk == TListening
  pure def fUserSpoke(w: World): World = { ...w, talk: TResponding }
  // 応答が終わった
  pure def canResponseDone(w: World): bool = w.talk == TResponding
  pure def fResponseDone(w: World): World = { ...w, talk: TListening }
  // 喋っている途中で顔をタッチされた: 応答を止めて、聞く。マイクの音を送るのは聞いている間だけ（半二重。voice/realtime.cpp）なので、
  // 声では割り込めない
  pure def canBargeIn(w: World): bool = w.talk == TResponding
  pure def fBargeIn(w: World): World = { ...w, talk: TListening }
  // 終わる: 喋っていないときのタップ。Realtime は、無音が 30 秒続いたときも（voice/realtime.cpp）
  pure def canTalkEnd(w: World): bool = w.mode == Talk or w.mode == VChat
  pure def fTalkEnd(w: World): World = go(w, Avatar, Idle, false)
  // WSS が切れた
  pure def canTalkDrop(w: World): bool = w.mode == Talk and w.talk != TConnecting
  pure def fTalkDrop(w: World): World = failTalk(w)

  // ---------- 追跡・ビート・ツールの期限（追跡とビートは、まだ本体につないでいない） ----------
  pure def canPersonFound(w: World): bool = w.res.tracker and not(w.person)
  pure def fPersonFound(w: World): World = { ...w, person: true, req: w.req.union(Set((Head, Tracker))) }
  pure def canPersonLost(w: World): bool = w.person
  pure def fPersonLost(w: World): World = { ...w, person: false, req: w.req.exclude(Set((Head, Tracker))) }
  // ビートに合わせて表情を動かす
  pure def canBeatOn(w: World): bool = w.res.beat and not(w.req.contains((Face, Beat)))
  pure def fBeatOn(w: World): World = { ...w, req: w.req.union(Set((Face, Beat))) }
  pure def canBeatOff(w: World): bool = w.req.contains((Face, Beat))
  pure def fBeatOff(w: World): World = { ...w, req: w.req.exclude(Set((Face, Beat))) }
  pure def canToolLeaseExpire(w: World): bool = w.req.exists(x => x._2 == Tool)
  pure def fToolLeaseExpire(w: World): World = { ...w, req: w.req.filter(x => x._2 != Tool) }
  // ==== end mode ====

  // ==== agent ====
  // Telegram の受信。ターンの間と喋っている間は受信を止めている（zclaw と同じ）ので、手すきのときだけ届く
  pure def canTgArrive(w: World, m: TgMsg): bool = and {
    agentActive(w), w.internet, w.ag.phase == Ready, not(speaking(w)),
    m == Chat implies w.ag.inbox.length() < MAX_INBOX,
  }
  pure def fTgArrive(w: World, m: TgMsg): World = match m {
    | CmdStop => { ...w, ag: { ...w.ag, paused: true } }
    | CmdResume => { ...w, ag: { ...w.ag, paused: false } }
    | Chat =>
        if (w.ag.paused) { ...w, n: { ...w.n, pausedDropped: w.n.pausedDropped + 1 } }
        else { ...w, ag: { ...w.ag, inbox: w.ag.inbox.append(FromTelegram) } }
  }

  // 定期実行の発火（まだ本体につないでいない）。時刻が合っていること。止めている間・あふれたときは捨てて数える
  pure def canCronFire(w: World): bool = agentActive(w) and w.timeSynced and w.cronCount > 0
  pure def fCronFire(w: World): World =
    if (w.ag.paused) { ...w, n: { ...w.n, pausedDropped: w.n.pausedDropped + 1 } }
    else if (w.ag.inbox.length() >= MAX_INBOX) { ...w, n: { ...w.n, inboxDropped: w.n.inboxDropped + 1 } }
    else { ...w, ag: { ...w.ag, inbox: w.ag.inbox.append(FromCron) } }

  // 喋っている間はターンを始めない（Claude につなぐ TLS と Wi-Fi の送受信を、合成と重ねない）
  pure def canAgentStart(w: World): bool =
    agentActive(w) and w.ag.phase == Ready and w.ag.inbox.length() > 0 and not(speaking(w))
  pure def fAgentStart(w: World): World = {
    val a = w.ag
    val h = if (a.history.length() >= MAX_HISTORY) List() else a.history
    { ...w, ag: {
      ...a,
      phase: AwaitLlm, source: a.inbox.head(), inbox: a.inbox.tail(),
      round: 1, attempt: 1, pending: List(),
      turnStart: h.length(), history: h.append(EUser),
      replies: 0, result: NoResult,
    } }
  }

  // 失敗で終える: 履歴をターンの前まで戻し、理由を 1 回だけ返す
  pure def failTurn(a: Agent, r: FailReason): Agent =
    { ...a, phase: Done, history: a.history.slice(0, a.turnStart), pending: List(),
            replies: a.replies + 1, result: Failed(r) }

  // オフラインのときに返ってくるのは「送り直せる誤り」だけ
  pure def canLlm(w: World, r: LlmResp): bool = and {
    w.ag.phase == AwaitLlm,
    w.internet or r == ErrRetryable,
    match r { | RTools(ks) => ks.length() >= 1 and ks.length() <= MAX_TOOLS | _ => true },
  }
  pure def fLlm(w: World, r: LlmResp): World = {
    val a = w.ag
    val a2 = match r {
      | RText => { ...a, phase: Done, history: a.history.append(EText), replies: a.replies + 1, result: Replied }
      | RTools(ks) => {
          val calls = ks.foldl(List(), (acc, k) => acc.append({ id: w.nextId + acc.length(), kind: k }))
          { ...a, phase: RunTool, pending: calls,
                  history: a.history.concat(calls.foldl(List(), (acc, c) => acc.append(EToolUse(c)))) }
        }
      | RTruncated => failTurn(a, FTruncated)
      | ErrFatal => failTurn(a, FRejected)
      | ErrParse => failTurn(a, FBadResponse)
      | RRateLimited => failTurn(a, FRateLimited)
      | RPaused =>   // 途中までの返事を会話に足す。回はツールと同じに数える
          if (a.round < MAX_ROUNDS) { ...a, history: a.history.append(EText), round: a.round + 1, attempt: 1 }
          else failTurn(a, FMaxRounds)
      | ErrRetryable =>
          if (a.attempt < MAX_ATTEMPTS) { ...a, phase: Backoff, attempt: a.attempt + 1 }
          else failTurn(a, FUnreachable)
    }
    val used = match r { | RTools(ks) => ks.length() | _ => 0 }
    { ...w, ag: a2, nextId: w.nextId + used }
  }

  // 待ち時間が過ぎたら同じ要求を送り直す（ツールは実行し直さない）
  pure def canBackoffElapsed(w: World): bool = w.ag.phase == Backoff
  pure def fBackoffElapsed(w: World): World = { ...w, ag: { ...w.ag, phase: AwaitLlm } }

  // pending の先頭を 1 つ処理する: 事前の検査 → 呼ぶ側の結果（ran）→ 本体への効果
  pure def canRunTool(w: World, ran: ToolOutcome): bool =
    w.ag.phase == RunTool and w.ag.pending.length() > 0 and ranOk(ran)
  pure def fRunTool(w: World, ran: ToolOutcome): World = {
    val a = w.ag
    val c = a.pending.head()
    val o = finalOutcome(w, c.kind, a.source, ran)
    val w1 = toolEffect(logExec(w, c, o, a.source), c.kind, o)
    val h = a.history.append(EToolResult({ id: c.id, outcome: o, isError: o != TOk }))
    val rest = a.pending.tail()
    val a2 =
      if (rest.length() > 0) { ...a, pending: rest, history: h }
      else if (a.round < MAX_ROUNDS) { ...a, phase: AwaitLlm, pending: List(), history: h, round: a.round + 1, attempt: 1 }
      else failTurn({ ...a, pending: List(), history: h }, FMaxRounds)
    { ...w1, ag: a2 }
  }

  // 声からのターンは、返事を読み上げに渡して（chatReply）から片づける
  pure def canFinish(w: World): bool = w.ag.phase == Done and not(canChatReply(w))
  // 返事（文字）は宛先に届け、読み上げにも積む。声の会話の返事は、もう喋ったので積まない
  pure def fFinish(w: World): World = {
    val w1 = { ...w, ag: { ...w.ag, phase: Ready } }
    if (w.ag.result == Replied and w.ag.source != FromVoice) noticeArrive(w1) else w1
  }
  // ==== end agent ====

  // ============================================================
  // 行動（テストとシミュレーターが使う）
  // ============================================================
  action bootDone = all { canBootDone(w), moveTo(fBootDone(w), { ...EV0, name: "bootDone" }) }
  action onboardSkip = all { canOnboardSkip(w), moveTo(fOnboardSkip(w), { ...EV0, name: "onboardSkip" }) }
  action guideNext = all { canGuideNext(w), moveTo(fGuideNext(w), { ...EV0, name: "guideNext" }) }
  action guidePrev = all { canGuidePrev(w), moveTo(fGuidePrev(w), { ...EV0, name: "guidePrev" }) }
  action settingsOpen = all { canSettingsOpen(w), moveTo(fSettingsOpen(w), { ...EV0, name: "settingsOpen" }) }
  action settingsClose = all { canSettingsClose(w), moveTo(fSettingsClose(w), { ...EV0, name: "settingsClose" }) }
  action settingsReboot = all { canSettingsReboot(w), moveTo(fSettingsReboot(w), { ...EV0, name: "settingsReboot" }) }
  action outfitNext = all { canOutfitNext(w), moveTo(fOutfitNext(w), { ...EV0, name: "outfitNext" }) }
  action providerNext = all { canProviderNext(w), moveTo(fProviderNext(w), { ...EV0, name: "providerNext" }) }
  action streamToggle = all { canStreamToggle(w), moveTo({ ...w, stream: not(w.stream) }, { ...EV0, name: "streamToggle" }) }
  action streamEnd = all { canStreamEnd(w), moveTo({ ...w, stream: false }, { ...EV0, name: "streamEnd" }) }
  action logOpen = all { canLogOpen(w), moveTo(fLogOpen(w), { ...EV0, name: "logOpen" }) }
  action logSwitch = all { canLogSwitch(w), moveTo(fLogSwitch(w), { ...EV0, name: "logSwitch" }) }
  action logScroll(d: int): bool = all { canLogScroll(w, d), moveTo(fLogScroll(w, d), { ...EV0, name: "logScroll", arg: d }) }
  action logClose = all { canLogClose(w), moveTo(fLogClose(w), { ...EV0, name: "logClose" }) }
  action bubbleShow(n: int): bool = all { canBubbleShow(w, n), moveTo(fBubbleShow(w, n), { ...EV0, name: "bubbleShow", arg: n }) }
  action bubbleExpire = all { canBubbleExpire(w), moveTo(fBubbleExpire(w), { ...EV0, name: "bubbleExpire" }) }
  action sleep = all { canSleep(w), moveTo(fSleep(w), { ...EV0, name: "sleep" }) }
  action touch = all { canTouch(w), moveTo(fTouch(w), { ...EV0, name: "touch" }) }
  action kbdSetting(idx: int): bool = all { canKbdSetting(w, idx), moveTo(fKbdSetting(w, idx), { ...EV0, name: "kbdSetting", arg: idx }) }
  action kbdAsk = all { canKbdAsk(w), moveTo(fKbdAsk(w), { ...EV0, name: "kbdAsk" }) }
  action kbdCancel = all { canKbdCancel(w), moveTo(fKbdCancel(w), { ...EV0, name: "kbdCancel" }) }
  action kbDown(cell: int): bool = all { canKbDown(w, cell), moveTo(fKbDown(w, cell), { ...EV0, name: "kbDown", arg: cell }) }
  action kbMove(d: Dir): bool = all { canKbMove(w, d), moveTo(fKbMove(w, d), { ...EV0, name: "kbMove", arg: dirIndex(d) }) }
  action kbHold = all { canKbHold(w), moveTo(fKbHold(w), { ...EV0, name: "kbHold" }) }
  action kbSlide(n: int): bool = all { canKbSlide(w, n), moveTo(fKbSlide(w, n), { ...EV0, name: "kbSlide", arg: n }) }
  action kbUp = all { canKbUp(w), moveTo(fKbUp(w), { ...EV0, name: "kbUp" }) }
  action slideReply = all { canSlideReply(w), moveTo(fSlideReply(w), { ...EV0, name: "slideReply" }) }

  action wifiUp = all { canWifiUp(w), moveTo(fWifiUp(w), { ...EV0, name: "wifiUp" }) }
  action wifiDown = all { canWifiDown(w), moveTo(fWifiDown(w), { ...EV0, name: "wifiDown" }) }
  action internetUp = all { canInternetUp(w), moveTo(fInternetUp(w), { ...EV0, name: "internetUp" }) }
  action tailnetUp = all { canTailnetUp(w), moveTo(fTailnetUp(w), { ...EV0, name: "tailnetUp" }) }
  action tailnetDown = all { canTailnetDown(w), moveTo(fTailnetDown(w), { ...EV0, name: "tailnetDown" }) }
  action remoteConnect = all { canRemoteConnect(w), moveTo(fRemoteConnect(w), { ...EV0, name: "remoteConnect" }) }
  action remoteDisconnect = all { canRemoteDisconnect(w), moveTo(fRemoteDisconnect(w), { ...EV0, name: "remoteDisconnect" }) }
  action remoteCmd = all { canRemoteCmd(w), moveTo(fRemoteCmd(w), { ...EV0, name: "remoteCmd" }) }
  action sentryStart = all { canSentryStart(w), moveTo(fSentryStart(w), { ...EV0, name: "sentryStart" }) }
  action sentryStop = all { canSentryStop(w), moveTo(fSentryStop(w), { ...EV0, name: "sentryStop" }) }
  action sentryFrame(changed: bool): bool =
    all { canSentryFrame(w), moveTo(fSentryFrame(w, changed), { ...EV0, name: "sentryFrame", ok: changed }) }
  action remoteRelease = all { canRemoteRelease(w), moveTo(fRemoteRelease(w), { ...EV0, name: "remoteRelease" }) }
  action ntpSync = all { canNtpSync(w), moveTo(fNtpSync(w), { ...EV0, name: "ntpSync" }) }

  action wake = all { canWake(w), moveTo(fWake(w), { ...EV0, name: "wake" }) }
  action heard = all { canHeard(w), moveTo(fHeard(w), { ...EV0, name: "heard" }) }
  action heardNothing = all { canHeardNothing(w), moveTo(fHeardNothing(w), { ...EV0, name: "heardNothing" }) }
  action chatReply(ttsOk: bool): bool = all { canChatReply(w), moveTo(fChatReply(w, ttsOk), { ...EV0, name: "chatReply", ok: ttsOk }) }
  action speakEnd(how: AnnounceEnd): bool = all { canSpeakEnd(w), moveTo(fSpeakEnd(w, how), { ...EV0, name: "speakEnd", how: how }) }
  action talkConnected = all { canTalkConnected(w), moveTo(fTalkConnected(w), { ...EV0, name: "talkConnected" }) }
  action talkConnectFail = all { canTalkConnectFail(w), moveTo(fTalkConnectFail(w), { ...EV0, name: "talkConnectFail" }) }
  action userSpoke = all { canUserSpoke(w), moveTo(fUserSpoke(w), { ...EV0, name: "userSpoke" }) }
  action responseDone = all { canResponseDone(w), moveTo(fResponseDone(w), { ...EV0, name: "responseDone" }) }
  action bargeIn = all { canBargeIn(w), moveTo(fBargeIn(w), { ...EV0, name: "bargeIn" }) }
  action talkEnd = all { canTalkEnd(w), moveTo(fTalkEnd(w), { ...EV0, name: "talkEnd" }) }
  action talkDrop = all { canTalkDrop(w), moveTo(fTalkDrop(w), { ...EV0, name: "talkDrop" }) }
  action noticeIn = moveTo(noticeArrive(w), { ...EV0, name: "noticeIn" })
  action drainQueue(ttsOk: bool): bool = all { canDrainQueue(w), moveTo(fDrainQueue(w, ttsOk), { ...EV0, name: "drainQueue", ok: ttsOk }) }
  action announceEnd(how: AnnounceEnd): bool = all { canAnnounceEnd(w), moveTo(fAnnounceEnd(w, how), { ...EV0, name: "announceEnd", how: how }) }
  action personFound = all { canPersonFound(w), moveTo(fPersonFound(w), { ...EV0, name: "personFound" }) }
  action personLost = all { canPersonLost(w), moveTo(fPersonLost(w), { ...EV0, name: "personLost" }) }
  action beatOn = all { canBeatOn(w), moveTo(fBeatOn(w), { ...EV0, name: "beatOn" }) }
  action beatOff = all { canBeatOff(w), moveTo(fBeatOff(w), { ...EV0, name: "beatOff" }) }
  action toolLeaseExpire = all { canToolLeaseExpire(w), moveTo(fToolLeaseExpire(w), { ...EV0, name: "toolLeaseExpire" }) }

  action tgArrive(m: TgMsg): bool = all { canTgArrive(w, m), moveTo(fTgArrive(w, m), { ...EV0, name: "tgArrive", msg: m }) }
  action cronFire = all { canCronFire(w), moveTo(fCronFire(w), { ...EV0, name: "cronFire" }) }
  action agentStart = all { canAgentStart(w), moveTo(fAgentStart(w), { ...EV0, name: "agentStart" }) }
  action llm(r: LlmResp): bool = all { canLlm(w, r), moveTo(fLlm(w, r), { ...EV0, name: "llm", llm: r }) }
  action backoffElapsed = all { canBackoffElapsed(w), moveTo(fBackoffElapsed(w), { ...EV0, name: "backoffElapsed" }) }
  action runTool(ran: ToolOutcome): bool = all { canRunTool(w, ran), moveTo(fRunTool(w, ran), { ...EV0, name: "runTool", ran: ran }) }
  action finish = all { canFinish(w), moveTo(fFinish(w), { ...EV0, name: "finish" }) }

  // ---------- シミュレーターの 1 歩（どれか 1 つ） ----------
  pure val KINDS = Set(Motion, Photo, CronSet, WearBare, WearHacker, Draw)
  pure val RAN = Set(TOk, TBadArgs, TUnknown)

  // 引数を選ぶ値（nondet）は、使う動作ごとの塊に分ける。1 つの塊に全部まとめると、
  // シミュレーター（rust）が 1 本のトレースに何分もかかる（40 歩で 100 秒超え → 分けると約 10 秒）
  action stepKb = {
    nondet cell = 0.to(15).oneOf()
    nondet d = Set(DC, DL, DU, DR, DD).oneOf()
    nondet slide = (-3).to(3).oneOf()
    any { kbDown(cell), kbMove(d), kbSlide(slide) }
  }
  action stepLog = { nondet d = Set(-1, 1).oneOf() logScroll(d) }
  action stepBubble = { nondet n = 1.to(3).oneOf() bubbleShow(n) }
  action stepItem = { nondet idx = 0.to(SETTING_ITEMS - 1).oneOf() kbdSetting(idx) }
  action stepParam = {
    nondet ok = Set(true, false).oneOf()
    nondet how = Set(EndDone, EndTouch).oneOf()
    nondet m = Set(Chat, CmdStop, CmdResume).oneOf()
    nondet k1 = KINDS.oneOf()
    nondet k2 = KINDS.oneOf()
    nondet many = 1.to(MAX_TOOLS).oneOf()
    nondet simple = Set(RText, RTruncated, ErrRetryable, ErrFatal, ErrParse, RRateLimited, RPaused).oneOf()
    nondet useTools = Set(true, false).oneOf()
    nondet ran = RAN.oneOf()
    any {
      drainQueue(ok), announceEnd(how), sentryFrame(ok), chatReply(ok), speakEnd(how), tgArrive(m),
      llm(if (useTools) RTools([k1, k2, k2, k1].slice(0, many)) else simple),
      runTool(ran),
    }
  }

  action step = any {
    bootDone, onboardSkip, guideNext, guidePrev,
    settingsOpen, settingsClose, settingsReboot, outfitNext, providerNext, streamToggle, streamEnd, sleep, touch,
    kbdAsk, kbdCancel, kbHold, kbUp, slideReply,
    wifiUp, wifiDown, internetUp, tailnetUp, tailnetDown,
    remoteConnect, remoteDisconnect, remoteCmd, remoteRelease, ntpSync, sentryStart, sentryStop,
    wake, talkConnected, talkConnectFail, userSpoke, responseDone, bargeIn, talkEnd, talkDrop, heard, heardNothing,
    personFound, personLost, beatOn, beatOff, toolLeaseExpire, bubbleExpire, noticeIn,
    cronFire, agentStart, backoffElapsed, finish,
    logOpen, logSwitch, logClose, stepKb, stepItem, stepLog, stepBubble, stepParam,
  }

  // ============================================================
  // 不変条件（これも仕様。C の再生テストと実機ログの検査でも同じ条件を使う）
  // ============================================================
  pure def isHome(s: Screen): bool = s == Avatar

  // --- 資源 ---
  val resMatchesTable = w.res == wantRes(w.screen, w.mode, w.asleep, w.kbd, w.voice.phase)
  // 内蔵 RAM のアリーナを使うもの（音声合成・文字起こし・待ち受け・カメラ・Realtime）は、同時に 1 つだけ。
  // カメラは追跡（待ち受けの組）とも取り合わない
  val arenaOneOwner = arenaUsers(w.res) <= 1
  // --- 音声チャット ---
  val chatMatchesMode = (w.mode == VChat) iff (w.voice.phase != VIdle)
  // 返事を待っている頼みごとは、受信キューかターンのどちらかにある（待ったまま止まらない）
  val chatTurnTracked = w.voice.phase == VThinking implies not(voiceFree(w))
  val chatNothingLost = voiceNothingLost(w.voice)
  val modesOnlyOnHome = w.mode != Idle implies isHome(w.screen)
  val talkPhaseMatchesMode = (w.mode == Talk) iff (w.talk != TNone)
  val realtimeNeedsNet = w.res.realtime implies w.internet
  val awakeWhenSpeaking = w.mode != Idle implies not(w.asleep)
  val quietOffHome =
    (w.screen == Boot or w.screen == Onboarding) implies (w.mode == Idle and w.req == Set() and not(w.person))

  // --- 通信 ---
  // Wi-Fi の上にインターネット、その上に tailnet。遠隔操作（スマホのブラウザ）は Wi-Fi があればよく、tailnet は要らない（LAN から開ける）。
  // 設定なしには Wi-Fi につながらない
  val netLayered = and {
    w.internet implies w.wifi,
    w.tailnet implies w.internet,
    w.remote implies w.wifi,
    w.wifi implies w.configured,
  }

  // --- 首・表情 ---
  // 要求は、出している側がまだ生きているときだけ残る
  val reqSourcesAlive = w.req.forall(r => and {
    mayDrive(r._2, r._1),
    r._2 == Tracker implies (w.res.tracker and w.person),
    r._2 == IdleAnim implies w.res.idleMotion,
    r._2 == Beat implies w.res.beat,
    r._2 == Remote implies w.remote,
    r._2 == Status implies w.mode != Idle,
  })
  // 会話・読み上げ・見張りの間は、表情をモードの表示が必ず持っている
  val statusShown = w.mode != Idle implies w.req.contains((Face, Status))
  val personOnlyWhenTracking = w.person implies w.res.tracker
  // 手順のページは、初期設定の画面の間だけ動く
  val guideOnlyOnboarding = w.guide >= 0 and w.guide < TG_GUIDE_PAGES and (w.guide != 0 implies w.screen == Onboarding)
  // キーボードは開いてよい画面でだけ開いている。打っている間、首は遠隔操作のほかは動かない
  val kbdWhereAllowed = and {
    w.kbd == KSetting implies w.screen == Settings,
    w.kbd == KAsk implies (w.screen == Avatar and w.mode == Idle and not(w.asleep) and w.configured),
  }
  val kbConsistent = kbOk(w.kb) and (w.kbd == KOff implies w.kb == KB_CLOSED)
  val fieldOnlyHome = w.field implies and {
    w.screen == Avatar, w.mode == Idle, w.kbd == KOff, w.configured, not(w.asleep),
    w.log == LOff, w.bubble == 0,
  }
  val logOnlyHome = and {
    w.log != LOff implies (w.screen == Avatar and w.mode == Idle and w.kbd == KOff and not(w.asleep)),
    w.logBack >= 0, w.logBack <= LOG_BACK_MAX, w.log == LOff implies w.logBack == 0,
  }
  val bubbleOk = w.bubble >= 0 and w.bubble <= BUBBLE_MAX and (w.bubble > 0 implies w.configured)
  val draftOk = kbOk(w.draft) and w.draft.press == PNone and (w.kbd == KAsk implies w.draft == KB_CLOSED)
  val headStillWhileTyping = w.kbd != KOff implies w.req.forall(r => r._1 == Head implies r._2 == Remote)
  // --- セントリーモード ---
  val sentryHeadOnlyPhone = w.mode == Sentry implies w.req.forall(r => r._1 == Head implies r._2 == Remote)
  val sentryCountOk = w.still >= 0 and w.still <= STALL_CHECKS and (w.mode != Sentry implies (w.still == 0 and not(w.sawMotion)))

  // --- 喋っている間 ---
  // エージェントは進まない（手すきか、声のターンの返事を渡し終えたところ）
  val agentQuietWhileSpeaking =
    speaking(w) implies (w.ag.phase == Ready or (w.ag.phase == Done and w.ag.source == FromVoice))

  // --- 通知 ---
  val noticeConserved =
    w.n.fired == w.n.spoken + w.n.interrupted + w.n.bannered + w.n.dropped
                 + w.queue + (if (w.mode == Announce) 1 else 0)
  val queueBounded = w.queue >= 0 and w.queue <= MAX_QUEUE

  // --- エージェント ---
  pure def useIds(h: List[Entry]): Set[int] =
    h.foldl(Set(), (s, e) => match e { | EToolUse(c) => s.union(Set(c.id)) | _ => s })
  pure def resultIds(h: List[Entry]): Set[int] =
    h.foldl(Set(), (s, e) => match e { | EToolResult(r) => s.union(Set(r.id)) | _ => s })
  pure def callIds(l: List[Call]): Set[int] = l.foldl(Set(), (s, c) => s.union(Set(c.id)))

  val toolUsePaired = w.ag.phase != RunTool implies useIds(w.ag.history) == resultIds(w.ag.history)
  val pendingIsExactlyUnanswered =
    w.ag.phase == RunTool implies
      (w.ag.pending.length() > 0
       and useIds(w.ag.history).exclude(resultIds(w.ag.history)) == callIds(w.ag.pending))
  val resultAfterUse =
    w.ag.history.indices().forall(i => match w.ag.history[i] {
      | EToolResult(r) => w.ag.history.indices().exists(j => j < i and
          (match w.ag.history[j] { | EToolUse(c) => c.id == r.id | _ => false }))
      | _ => true
    })
  val noSilentToolFailure =
    w.ag.history.foldl(true, (ok, e) => ok and (match e {
      | EToolResult(r) => r.isError == (r.outcome != TOk)
      | _ => true
    }))
  val exactlyOneReply =
    (w.ag.phase == Done implies w.ag.replies == 1) and
    ((w.ag.phase == AwaitLlm or w.ag.phase == Backoff or w.ag.phase == RunTool) implies w.ag.replies == 0)
  val failureRollsBack =
    w.ag.phase == Done implies
      (match w.ag.result { | Failed(_) => w.ag.history.length() == w.ag.turnStart | _ => true })
  val successEndsWithText =
    (w.ag.phase == Done and w.ag.result == Replied) implies
      (w.ag.history[w.ag.turnStart] == EUser and w.ag.history[w.ag.history.length() - 1] == EText)
  val agentBounded = and {
    w.ag.round <= MAX_ROUNDS, w.ag.attempt <= MAX_ATTEMPTS,
    w.ag.inbox.length() <= MAX_INBOX, w.cronCount <= MAX_CRON,
  }
  val agentOnlyWhenActive = w.ag.phase != Ready implies agentActive(w)

  // ツールの実行は、方針の表が許したときだけ
  val execsFollowPolicy = w.execs.foldl(true, (ok, x) => ok and and {
    (x.kind == Photo and x.outcome == TOk) implies photoOk(x.source, x.mode, x.screen),
    (x.kind == CronSet and x.source == FromCron) implies x.outcome != TOk,
  })
  // 同じ呼び出しを 2 回処理しない
  val eachCallHandledOnce =
    w.execs.indices().forall(i => w.execs.indices().forall(j => i != j implies w.execs[i].id != w.execs[j].id))
  val cronNeedsConfig = w.cronCount > 0 implies w.configured

  val safety = and {
    resMatchesTable, arenaOneOwner, chatMatchesMode, chatTurnTracked, chatNothingLost,
    modesOnlyOnHome, talkPhaseMatchesMode, realtimeNeedsNet,
    awakeWhenSpeaking, quietOffHome, netLayered,
    reqSourcesAlive, statusShown, personOnlyWhenTracking, guideOnlyOnboarding, kbdWhereAllowed, kbConsistent, fieldOnlyHome, logOnlyHome, bubbleOk, draftOk, headStillWhileTyping,
    sentryHeadOnlyPhone, sentryCountOk,
    agentQuietWhileSpeaking, noticeConserved, queueBounded,
    toolUsePaired, pendingIsExactlyUnanswered, resultAfterUse, noSilentToolFailure,
    exactlyOneReply, failureRollsBack, successEndsWithText, agentBounded, agentOnlyWhenActive,
    execsFollowPolicy, eachCallHandledOnce, cronNeedsConfig,
  }

  // ============================================================
  // 到達できることの確認（quint run --observation=...）
  // ============================================================
  val seenSentryPhoto = w.execs.foldl(false, (b, x) => b or (x.kind == Photo and x.mode == Sentry and x.outcome == TOk))
  val seenMaxRounds = w.ag.result == Failed(FMaxRounds)
  val seenDrop = w.n.dropped > 0
  val seenRemoteOwnsHead = ownerOf(w.req, Head) == Owner(Remote)
  val seenAnnounceFromCron = w.mode == Announce and w.ag.source == FromCron
  val seenLostTurn = w.n.lostTurns > 0
  val seenChatAnswered = w.voice.n.answered > 0
}
