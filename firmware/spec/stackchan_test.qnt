// -*- mode: Bluespec; -*-
// stackchan.qnt のシナリオテスト。仕様より先に書く（red → green）。
//   quint test stackchan_test.qnt
module stackchan_test {
  import stackchan.* from "./stackchan"
  import kbd.* from "./kbd"
  import voice.* from "./voice"

  // ---------- 共通の前置き ----------
  // 設定済みで起動し、ホームでオンラインになるまで（AI プロバイダーは Realtime の音声を持つもの。呼びかけると Talk になる）
  run homeOnline =
    initAs(true, Bare, PRealtime).then(bootDone).then(wifiUp).then(internetUp)

  // 会話して、応答を待っているところまで
  run talking =
    homeOnline.then(wake).then(talkConnected).then(userSpoke)

  // Telegram から 1 通届き、ターンが始まったところまで
  run tgTurn =
    homeOnline.then(tgArrive(Chat)).then(agentStart)

  // ================= 起動・初期設定・セーフモード・更新・電源 =================

  // 初回起動: 初期設定は 1 回で終わり、ホームに来る
  run firstBootOnboardingTest =
    initWith(false).then(bootDone)
      .expect(w.screen == Onboarding and w.onboard == OForm)
      .then(onboardSubmit).expect(w.onboard == OTrying)
      .then(onboardResult(true))
      .expect(w.screen == Avatar and w.configured and w.mode == Idle)

  // 初期設定の失敗は、入力し直せる
  run onboardingFailRetryTest =
    initWith(false).then(bootDone).then(onboardSubmit).then(onboardResult(false))
      .expect(w.screen == Onboarding and w.onboard == OFailed)
      .then(onboardRetry).expect(w.onboard == OForm)

  // 設定せずに使う: ホームには来るが、通信は上がらない
  run onboardingSkipTest =
    initWith(false).then(bootDone).then(onboardSkip)
      .expect(w.screen == Avatar and not(w.configured) and not(canWifiUp(w)))

  // 起動直後の失敗が 4 回続くとセーフモード。やり直すと数え直し
  run safeModeAfterCrashesTest =
    initWith(true)
      .then(bootDone).then(crash).then(bootDone).then(crash)
      .then(bootDone).then(crash).then(bootDone).then(crash)
      .expect(w.bootFailures == 4)
      .then(bootDone).expect(w.screen == SafeMode and w.mode == Idle and w.res == RES_SCREEN_ONLY)
      .then(safeRetry).expect(w.screen == Boot and w.bootFailures == 0)

  // 起動が安定したら失敗の数を 0 に戻す
  run healthyResetsFailuresTest =
    initWith(true).then(bootDone).then(crash).expect(w.bootFailures == 1)
      .then(bootDone).then(markHealthy).expect(w.bootFailures == 0 and w.healthy)

  // 更新: 新しいファームで起動して安定したら確定
  run otaConfirmTest =
    homeOnline.then(settingsOpen).then(otaStart)
      .expect(w.screen == Updating and w.res == RES_SCREEN_ONLY)
      .then(otaDone(true)).expect(w.screen == Boot and w.otaPending and w.runningNew)
      .then(bootDone).then(markHealthy).expect(not(w.otaPending) and w.runningNew)

  // 更新: 新しいファームが安定する前に落ちたら、前のファームに戻す
  run otaRollbackTest =
    homeOnline.then(settingsOpen).then(otaStart).then(otaDone(true))
      .then(bootDone).then(crash)
      .expect(not(w.otaPending) and not(w.runningNew))

  // 更新の失敗は Settings に戻る
  run otaFailTest =
    homeOnline.then(settingsOpen).then(otaStart).then(otaDone(false))
      .expect(w.screen == Settings and not(w.otaPending))

  // 電池が少ないときは更新を始めない
  run otaBlockedLowBatteryTest =
    homeOnline.then(batteryTo(BLow)).then(settingsOpen)
      .expect(not(canOtaStart(w)))

  // 電池が尽きる: 全部止めて電源を切る。会話中のターンは失われた数に入る
  run criticalBatteryPowerOffTest =
    tgTurn.then(batteryTo(BCritical))
      .expect(w.screen == PowerOff and w.res == RES_OFF and w.req == Set()
              and w.ag.phase == Ready and w.n.lostTurns == 1 and not(w.wifi))
      .then(powerOn).expect(w.screen == Boot)

  // ================= モード =================

  // 会話の往復。会話中は追跡と WakeNet が止まり、終われば戻る
  run talkRoundTripTest =
    homeOnline.then(wake)
      .expect(w.mode == Talk and w.talk == TConnecting and w.res.realtime
              and not(w.res.tracker) and not(w.res.wakenet))
      .then(talkConnected).expect(w.talk == TListening)
      .then(userSpoke).expect(w.talk == TResponding)
      .then(responseDone).expect(w.talk == TListening)
      .then(talkEnd)
      .expect(w.mode == Idle and w.talk == TNone and w.res.tracker and w.res.wakenet)

  // 接続できなければ Idle に戻り、失敗を数える
  run talkConnectFailTest =
    homeOnline.then(wake).then(talkConnectFail)
      .expect(w.mode == Idle and w.n.talkFailed == 1)

  // オフラインでは会話に入れない
  run noTalkOfflineTest =
    initWith(true).then(bootDone).expect(not(canWake(w)))

  // 会話中の切断で Idle に戻る
  run netDownEndsTalkTest =
    talking.then(internetDown)
      .expect(w.mode == Idle and not(w.res.realtime) and w.n.talkFailed == 1)

  // 画面が消えている間も WakeNet は聞いている。ウェイクワードで画面がつく
  run sleepAndWakewordTest =
    homeOnline.then(sleep)
      .expect(w.asleep and w.res.wakenet and not(w.res.tracker) and not(w.res.display))
      .then(wake).expect(w.mode == Talk and not(w.asleep))

  // Settings を開いている間は会話に入らない
  run settingsBlocksTalkTest =
    homeOnline.then(settingsOpen)
      .expect(not(canWake(w)) and not(w.res.wakenet) and not(w.res.tracker))

  // ================= エージェント（テキストの 1 ターン） =================

  run textReplyTest =
    tgTurn.then(llm(RText))
      .expect(w.ag.phase == Done and w.ag.result == Replied and w.ag.replies == 1
              and w.ag.history == [EUser, EText])

  run toolSuccessPathTest =
    tgTurn.then(llm(RTools([Memory])))
      .expect(w.ag.phase == RunTool and w.ag.pending.length() == 1)
      .then(runTool(TOk))
      .expect(w.ag.phase == AwaitLlm and w.ag.round == 2)
      .then(llm(RText))
      .expect(w.ag.result == Replied and w.ag.history == [
        EUser,
        EToolUse({ id: 0, kind: Memory }),
        EToolResult({ id: 0, outcome: TOk, isError: false }),
        EText,
      ])

  // ツールの失敗は is_error 付きで LLM に返り、会話は続く
  run toolFailureReportedTest =
    tgTurn.then(llm(RTools([Motion]))).then(runTool(TFail))
      .expect(w.ag.history[2] == EToolResult({ id: 0, outcome: TFail, isError: true }))
      .then(llm(RText)).expect(w.ag.result == Replied)

  // tool_use が 2 つ: 両方の結果を返すまで次を送らない
  run parallelToolsTest =
    tgTurn.then(llm(RTools([Motion, Memory]))).then(runTool(TOk))
      .expect(w.ag.phase == RunTool and w.ag.pending.length() == 1
              and not(canLlm(w, RText)))

  // 送り直しで回復する。ツールは再実行されない
  run retryRecoversTest =
    tgTurn.then(llm(RTools([Memory]))).then(runTool(TOk))
      .then(llm(ErrRetryable)).expect(w.ag.phase == Backoff and w.ag.attempt == 2)
      .then(backoffElapsed).then(llm(RText))
      .expect(w.ag.result == Replied and w.execs.length() == 1)

  // 3 回とも届かない: 失敗を 1 回返し、履歴は元どおり
  run retryExhaustedTest =
    tgTurn
      .then(llm(ErrRetryable)).then(backoffElapsed)
      .then(llm(ErrRetryable)).then(backoffElapsed)
      .then(llm(ErrRetryable))
      .expect(w.ag.result == Failed(FUnreachable) and w.ag.replies == 1 and w.ag.history == List())

  run fatalErrorNoRetryTest =
    tgTurn.then(llm(ErrFatal))
      .expect(w.ag.result == Failed(FRejected) and w.ag.attempt == 1)

  // オフラインでは LLM の応答は「送り直せる誤り」しかない
  run offlineOnlyRetryableTest =
    tgTurn.then(internetDown)
      .expect(not(canLlm(w, RText)) and canLlm(w, ErrRetryable))

  // 5 ラウンドで打ち切り。履歴は戻す
  run maxRoundsTest =
    tgTurn
      .then(llm(RTools([Memory]))).then(runTool(TOk))
      .then(llm(RTools([Memory]))).then(runTool(TOk))
      .then(llm(RTools([Memory]))).then(runTool(TOk))
      .then(llm(RTools([Memory]))).then(runTool(TOk))
      .then(llm(RTools([Memory]))).then(runTool(TOk))
      .expect(w.ag.result == Failed(FMaxRounds) and w.ag.replies == 1 and w.ag.history == List())
      .then(finish).expect(w.ag.phase == Ready)

  // サーバー側のツール（Web の検索など）が途中で止まったら、同じ会話を送って続きを頼む。回はツールと同じに数える
  run pausedTest =
    tgTurn.then(llm(RPaused))
      .expect(w.ag.phase == AwaitLlm and w.ag.round == 2 and w.ag.attempt == 1 and w.ag.replies == 0)
      .then(llm(RText)).expect(w.ag.result == Replied and w.ag.history == [EUser, EText, EText])
      .then(finish).then(tgArrive(Chat)).then(agentStart)
      .then(llm(RPaused)).then(llm(RPaused)).then(llm(RPaused)).then(llm(RPaused)).then(llm(RPaused))
      .expect(w.ag.result == Failed(FMaxRounds) and w.ag.replies == 1 and w.ag.history == [EUser, EText, EText])

  // 会話中に Telegram から写真: 撮らずに Busy
  run photoBusyDuringTalkTest =
    talking.then(tgArrive(Chat)).then(agentStart)
      .then(llm(RTools([Photo]))).then(runTool(TOk))
      .expect(w.ag.history[2] == EToolResult({ id: 0, outcome: TBusy, isError: true }))

  // /stop の間は普通のメッセージを捨てて数える。/resume で戻る
  run pausedDropsChatTest =
    homeOnline.then(tgArrive(CmdStop)).expect(w.ag.paused)
      .then(tgArrive(Chat)).expect(w.n.pausedDropped == 1 and w.ag.inbox == List())
      .then(tgArrive(CmdResume)).expect(not(w.ag.paused))

  // AI の返事（文字）は、宛先に届けたうえで読み上げる。ターンを片づけたときに通知として積み、
  // エージェントが手すきになってから Announce に入る。読み上げは TTS のために WakeNet と追跡を止める
  run replyReadAloudTest =
    tgTurn.then(llm(RText)).expect(w.queue == 0 and not(canDrainQueue(w)))
      .then(finish).expect(w.queue == 1 and w.n.fired == 1 and canDrainQueue(w))
      .then(drainQueue(true))
      .expect(w.mode == Announce and w.res.tts and not(w.res.wakenet) and not(w.res.tracker))
      .then(announceEnd(EndDone)).expect(w.mode == Idle and w.n.spoken == 1)
  run deviceReplyReadAloudTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(enter)
      .then(agentStart).then(llm(RText)).then(finish).expect(w.queue == 1)
  // 失敗したターン（決まった文を宛先に届けるだけ）と、声の会話（返事はもう喋った）は積まない
  run failedTurnNotReadTest =
    tgTurn.then(llm(ErrFatal)).then(finish).expect(w.queue == 0 and w.n.fired == 0)
  run voiceReplyNotQueuedTest =
    chatSpeaking.expect(w.queue == 0 and w.n.fired == 0)

  // 喋っている間（Announce）はエージェントが進まない: ターンを始めず、Telegram も受け取らない。終われば始める
  run announceHoldsAgentTest =
    tgTurn.then(llm(RText)).then(finish)
      .then(tgArrive(Chat)).then(drainQueue(true))
      .expect(w.mode == Announce and w.ag.inbox == [FromTelegram] and not(canAgentStart(w)) and not(canTgArrive(w, Chat)))
      .then(announceEnd(EndTouch)).expect(canAgentStart(w) and canTgArrive(w, Chat))

  // Settings を開いている間の返事は積み、閉じたあとで読み上げる
  run settingsQueuesNoticeTest =
    homeOnline.then(tgArrive(Chat)).then(settingsOpen).then(agentStart)
      .then(llm(RText)).then(finish)
      .expect(w.queue == 1 and w.mode == Idle and not(canDrainQueue(w)))
      .then(settingsClose).then(drainQueue(true))
      .expect(w.mode == Announce and w.queue == 0)

  // 会話中の返事は Realtime に差し込む
  run replyDuringTalkInjectsTest =
    talking.then(tgArrive(Chat)).then(agentStart).then(llm(RText)).then(finish)
      .expect(w.mode == Talk and w.n.injected == 1)

  // 定期実行の登録と発火。時刻が合う前は発火しない
  run cronFiresTurnTest =
    tgTurn.then(llm(RTools([CronSet]))).then(runTool(TOk))
      .expect(w.cronCount == 1)
      .then(llm(RText)).then(finish)
      .expect(not(canCronFire(w)))
      .then(ntpSync).then(cronFire)
      .expect(w.ag.inbox == [FromCron])
      .then(agentStart).expect(w.ag.source == FromCron)

  // cron から起きたターンで cron_set: 拒否
  run cronSetDeniedTest =
    homeOnline.then(tgArrive(Chat)).then(agentStart)
      .then(llm(RTools([CronSet]))).then(runTool(TOk))
      .then(llm(RText)).then(finish).then(ntpSync).then(cronFire).then(agentStart)
      .then(llm(RTools([CronSet]))).then(runTool(TOk))
      .expect(w.execs[1].outcome == TDenied and w.cronCount == 1)

  // 更新中はターンを始めない
  run noTurnWhileUpdatingTest =
    homeOnline.then(tgArrive(Chat)).then(settingsOpen).then(otaStart)
      .expect(not(canAgentStart(w)))

  // ================= エージェントの様子を顔に出す =================

  // 考えている間（送り直しを待つ間・ツールの間も）→ 返事ができた → いつもどおり
  run moodFollowsTurnTest =
    homeOnline.expect(obs.mood == Calm)
      .then(tgArrive(Chat)).expect(obs.mood == Calm)
      .then(agentStart).expect(obs.mood == Thinking)
      .then(llm(ErrRetryable)).expect(obs.mood == Thinking)
      .then(backoffElapsed).then(llm(RTools([Motion]))).expect(obs.mood == Thinking)
      .then(runTool(TOk)).expect(obs.mood == Thinking and ownerOf(w.req, Face) == Owner(Tool))
      .then(llm(RText)).expect(obs.mood == Replying)
      .then(finish).expect(obs.mood == Calm)

  // 失敗で終わったら、しょんぼりする
  run moodSorryOnFailureTest =
    tgTurn.then(llm(ErrFatal)).expect(obs.mood == Sorry)
      .then(finish).expect(obs.mood == Calm)

  // 様子が変わっても、首・LED・表情の持ち主は変わらない
  run moodKeepsOwnersTest =
    homeOnline.then(tailnetUp).then(remoteConnect).then(remoteCmd).then(tgArrive(Chat)).then(agentStart)
      .expect(obs.mood == Thinking and ownerOf(w.req, Face) == Owner(Remote))

  // 会話の履歴がたまったら、次のターンの始めに全部忘れる（途中だけを消すと、残りの thinking が使えなくなる）
  run historyForgetsTest =
    homeOnline
      .then(12.reps(_ => tgArrive(Chat).then(agentStart).then(llm(RText)).then(finish)))
      .expect(w.ag.history.length() == MAX_HISTORY)
      .then(tgArrive(Chat)).then(agentStart)
      .expect(w.ag.history == [EUser] and w.ag.turnStart == 0)

  // ================= 音声会話の中のツール =================

  // 会話中の写真は撮れる（追跡タスクが撮る）。確認パネルが出る
  run voicePhotoInTalkTest =
    talking.then(voiceCall(Photo)).expect(not(canResponseDone(w)))
      .then(voiceToolRun(TOk))
      .expect(w.execs[0].outcome == TOk and w.overlay)
      .then(responseDone).expect(w.talk == TListening)

  // 割り込み: 実行前の呼び出しは取り消す（実行しない）
  run bargeInCancelsCallTest =
    talking.then(voiceCall(Motion)).then(bargeIn)
      .expect(w.talk == TListening and w.n.cancelledCalls == 1 and w.execs == List())

  // 半二重: 返事の途中はマイクの音を送らない。割り込みは顔のタッチ（bargeIn）で、そのあと聞く
  run halfDuplexTest =
    homeOnline.then(wake).then(talkConnected).expect(talkSendsMic(w))
      .then(userSpoke).expect(not(talkSendsMic(w)))
      .then(bargeIn).expect(talkSendsMic(w))
      .then(userSpoke).then(responseDone).expect(talkSendsMic(w))

  // 音声に出していないツールを呼ばれたら Unknown
  run voiceSoundUnknownTest =
    talking.then(voiceCall(Sound)).then(voiceToolRun(TOk))
      .expect(w.execs[0].outcome == TUnknown)

  // 会話が終われば写真の確認パネルも閉じる
  run talkEndClosesOverlayTest =
    talking.then(voiceCall(Photo)).then(voiceToolRun(TOk)).then(responseDone).then(talkEnd)
      .expect(not(w.overlay))

  // ================= 首・LED・表情の持ち主 =================

  // 人を見つけたら首は追跡が持つ。会話に入れば手放す
  run trackerOwnsHeadTest =
    homeOnline.expect(ownerOf(w.req, Head) == Owner(IdleAnim))
      .then(personFound).expect(ownerOf(w.req, Head) == Owner(Tracker))
      .then(wake).expect(ownerOf(w.req, Head) == NoOwner and not(w.person))

  // 遠隔操作は一番強い。切れたら元に戻る
  run remoteOverridesTest =
    homeOnline.then(personFound).then(tailnetUp).then(remoteConnect).then(remoteCmd)
      .expect(ownerOf(w.req, Head) == Owner(Remote))
      .then(remoteDisconnect).expect(ownerOf(w.req, Head) == Owner(Tracker))

  // 遠隔操作のコマンドで画面がつく
  run remoteWakesDisplayTest =
    homeOnline.then(tailnetUp).then(remoteConnect).then(sleep).then(remoteCmd)
      .expect(not(w.asleep))

  // ツールで首を動かすと、期限まではツールが持つ
  run toolMotionLeaseTest =
    homeOnline.then(personFound).then(tgArrive(Chat)).then(agentStart)
      .then(llm(RTools([Motion]))).then(runTool(TOk))
      .expect(ownerOf(w.req, Head) == Owner(Tool))
      .then(toolLeaseExpire).expect(ownerOf(w.req, Head) == Owner(Tracker))

  // 会話中の LED と表情はモードの表示が持ち、Idle ではビートが LED を持てる
  run statusLedTest =
    homeOnline.then(beatOn).expect(ownerOf(w.req, Led) == Owner(Beat))
      .then(wake).expect(ownerOf(w.req, Led) == Owner(Status) and ownerOf(w.req, Face) == Owner(Status))
      .then(talkEnd).expect(ownerOf(w.req, Led) == NoOwner)

  // 切断で遠隔操作の要求は消える
  run wifiDownClearsRemoteTest =
    homeOnline.then(tailnetUp).then(remoteConnect).then(remoteCmd).then(wifiDown)
      .expect(not(w.remote) and not(w.tailnet) and ownerOf(w.req, Head) == Owner(IdleAnim))

  // ================= 残りの遷移 =================

  // ビートが止まれば LED を手放す
  run beatOffTest =
    homeOnline.then(beatOn).then(beatOff).expect(ownerOf(w.req, Led) == NoOwner)

  // 人を見失えば、首は待機の動きに戻る
  run personLostTest =
    homeOnline.then(personFound).then(personLost)
      .expect(not(w.person) and ownerOf(w.req, Head) == Owner(IdleAnim))

  // 遠隔操作のコマンドが途絶えたら手放す（接続はそのまま）
  run remoteReleaseTest =
    homeOnline.then(tailnetUp).then(remoteConnect).then(remoteCmd).then(remoteRelease)
      .expect(w.remote and ownerOf(w.req, Head) == Owner(IdleAnim))

  // 家の Wi-Fi（LAN）のブラウザからも、tailnet なしで遠隔操作できる
  run lanRemoteTest =
    homeOnline.then(remoteConnect).then(remoteCmd)
      .expect(w.remote and not(w.tailnet) and ownerOf(w.req, Head) == Owner(Remote))

  // tailnet が落ちても、つながっている口はそのまま（切れたら端末が remoteDisconnect を出す）
  run tailnetDownTest =
    homeOnline.then(tailnetUp).then(remoteConnect).then(tailnetDown)
      .expect(w.remote and w.internet and not(w.tailnet))

  // Wi-Fi が落ちれば遠隔操作も切れる
  run lanRemoteWifiDownTest =
    homeOnline.then(remoteConnect).then(wifiDown).expect(not(w.remote))

  // 会話中に WSS が切れた
  run talkDropTest =
    talking.then(talkDrop).expect(w.mode == Idle and w.n.talkFailed == 1)

  // タッチで画面がつけば、追跡と待機の動きも戻る
  run touchWakesDisplayTest =
    homeOnline.then(sleep).then(touch)
      .expect(not(w.asleep) and w.res.tracker and w.res.display)

  // タッチで写真の確認パネルを閉じる（会話は続く）
  run touchClosesOverlayTest =
    talking.then(voiceCall(Photo)).then(voiceToolRun(TOk)).then(touch)
      .expect(not(w.overlay) and w.mode == Talk)

  // 設定を変えて再起動: 起動が安定していたので失敗の数は 0 のまま
  run settingsRebootTest =
    homeOnline.then(markHealthy).then(settingsOpen).then(settingsReboot)
      .expect(w.screen == Boot and w.bootFailures == 0 and w.configured)

  // 初期化: 設定と定期実行を消して、初期設定からやり直す
  run factoryResetTest =
    tgTurn.then(llm(RTools([CronSet]))).then(runTool(TOk)).then(llm(RText)).then(finish)
      .then(settingsOpen).then(factoryReset)
      .expect(w.screen == Boot and not(w.configured) and w.cronCount == 0)
      .then(bootDone).expect(w.screen == Onboarding)

  // 音声に見せるツールの一覧（Realtime の session.update に載せるもの）
  run voiceToolsTest =
    initWith(true).expect(obs.voiceTools == Set(Motion, Photo, Memory, CronSet, WearBare, WearHacker))

  // 初期設定の入力待ちの間、本体の画面に Telegram の準備の手順を 1 ページずつ出す。タッチで前後に送る
  run guidePagesTest =
    initWith(false).then(bootDone).expect(w.guide == 0 and not(canGuidePrev(w)))
      .then(guideNext).then(guideNext).expect(w.guide == 2)
      .then(guidePrev).expect(w.guide == 1)

  // 最後のページより先には進まない
  run guideLastPageTest =
    initWith(false).then(bootDone)
      .then(guideNext).then(guideNext).then(guideNext).then(guideNext).then(guideNext).then(guideNext)
      .expect(w.guide == TG_GUIDE_PAGES - 1 and not(canGuideNext(w)))

  // 送信したら手順は閉じる（確認中・失敗の画面には出さない）。入力し直すときは最初のページから
  run guideClosesOnSubmitTest =
    initWith(false).then(bootDone).then(guideNext).then(onboardSubmit)
      .expect(w.guide == 0 and not(canGuideNext(w)))
      .then(onboardResult(false)).then(onboardRetry).expect(w.guide == 0 and canGuideNext(w))

  // ホームでは手順を出さない
  run guideNotOnHomeTest =
    initWith(false).then(bootDone).then(guideNext).then(onboardSkip)
      .expect(w.screen == Avatar and w.guide == 0 and not(canGuideNext(w)))

  // ================= 本体での文字入力（4×4 のフリック + SKK） =================
  // マスの番号（左上から右へ 0〜15）: あ=0 か=1 さ=2 ⌫=3 / た=4 な=5 は=6 空白=7 / ま=8 や=9 ら=10 確定=11 / ゛小=12 わ=13 、。=14 モード=15
  run tap(cell: int): bool = kbDown(cell).then(kbUp)
  run flick(cell: int, d: Dir): bool = kbDown(cell).then(kbMove(d)).then(kbUp)
  run enter = tap(11)

  // 初期設定の項目（Wi-Fi・鍵・token）を本体で打てる。打っている間は送信も手順のページ送りもしない
  run kbdSettingInOnboardingTest =
    initWith(false).then(bootDone).then(kbdSetting(0))
      .expect(w.kbd == KSetting and not(canOnboardSubmit(w)) and not(canGuideNext(w)) and not(canOnboardSkip(w)))
      .then(enter).expect(w.kbd == KOff and canOnboardSubmit(w))

  // 設定画面でも打てる。打っている間は閉じない・更新しない
  run kbdSettingInSettingsTest =
    homeOnline.then(settingsOpen).then(kbdSetting(0))
      .expect(w.kbd == KSetting and not(canSettingsClose(w)) and not(canOtaStart(w)))
      .then(kbdCancel).expect(w.kbd == KOff and canSettingsClose(w))

  // どの項目を打っているかを覚えている。1 字でも打って確定すると、その項目を 1 回だけ保存する
  run kbdSettingSaveTest =
    homeOnline.then(settingsOpen).then(kbdSetting(4)).then(tap(1))
      .expect(w.kbdItem == 4 and w.n.saves == 0)
      .then(enter).expect(w.kbd == KOff and w.kbdItem == 4 and w.n.saves == 1 and w.kb.text == [])
      .then(kbdSetting(5)).expect(w.kbdItem == 5 and w.kb.text == [])

  // 取り消したとき・空のまま確定したときは保存しない（前の値が残る）。電池が切れても保存しない
  run kbdSettingNoSaveTest =
    homeOnline.then(settingsOpen).then(kbdSetting(5)).then(tap(1)).then(kbdCancel)
      .expect(w.kbd == KOff and w.n.saves == 0)
      .then(kbdSetting(5)).then(enter).expect(w.kbd == KOff and w.n.saves == 0)
      .then(kbdSetting(5)).then(tap(1)).then(batteryTo(BCritical))
      .expect(w.kb.text == [] and w.n.saves == 0)

  // 項目は 6 つ（Wi-Fi の名前とパスワード、token、chat ID、Tailscale の鍵、Claude の鍵）。ほかの番号では開かない
  run kbdSettingItemRangeTest =
    homeOnline.then(settingsOpen).expect(canKbdSetting(w, 5) and not(canKbdSetting(w, 6)) and not(canKbdSetting(w, -1)))

  // 頼みごとを送っても、設定は保存しない
  run kbdAskDoesNotSaveTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(enter).expect(w.kbd == KOff and w.n.saves == 0)

  // 空の頼みごとは送らない（確定を押してもキーボードは開いたまま）
  run kbAskEmptyStaysTest =
    homeOnline.then(touch).then(kbdAsk).then(enter).expect(w.kbd == KAsk and w.ag.inbox == [])

  // フリック: 左・上・右・下で い・う・え・お段。かなは ▽の読みに入り、確定で文字になる
  run kbFlickTest =
    homeOnline.then(touch).then(kbdAsk).then(flick(1, DU)).then(flick(5, DL)).then(tap(5))
      .expect(w.kb.pre == ["く", "に", "な"] and w.kb.text == [] and w.kb.press == PNone)
      .then(enter).expect(w.kb.pre == [] and w.kb.text == ["く", "に", "な"] and w.kb.cur == 3)

  // ナビ: 押したキーと上下左右のマスが行き先の字になり、ほかは空白。なぞった向きのマスが光る
  run kbNavTest =
    homeOnline.then(touch).then(kbdAsk).then(kbDown(5))
      .expect(obs.kbCells[5] == "な" and obs.kbCells[4] == "に" and obs.kbCells[1] == "ぬ"
              and obs.kbCells[6] == "ね" and obs.kbCells[9] == "の" and obs.kbCells[0] == "" and obs.kbCells[3] == ""
              and obs.kbLitCell == 5 and obs.kbInner == ["", "", "", "", ""])
      .then(kbMove(DR)).expect(obs.kbLitCell == 6 and obs.kbLitInner == -1)
      .then(kbUp).expect(obs.kbCells[5] == "な" and obs.kbCells[3] == "⌫" and obs.kbLitCell == -1)

  // 端のキー: 隣のマスがない向きの字は、押したキーの中に書く（か の上の く、た の左の ち）
  run kbNavEdgeTest =
    homeOnline.then(touch).then(kbdAsk).then(kbDown(1)).expect(obs.kbInner == ["", "", "く", "", ""])
      .then(kbMove(DU)).expect(obs.kbLitCell == -1 and obs.kbLitInner == 2)
      .then(kbUp).then(kbDown(4)).expect(obs.kbInner == ["", "ち", "", "", ""])

  // 空白のキーの字は、読みがあれば「変換」、変換中は「次候補」
  run kbSpaceLabelTest =
    homeOnline.then(touch).then(kbdAsk).expect(obs.kbCells[7] == "空白")
      .then(tap(0)).expect(obs.kbCells[7] == "変換")
      .then(tap(7)).expect(obs.kbCells[7] == "次候補")

  // 英字のモード: 押す前のキーに中央の字と、行き先の字が小さく出る
  run kbAlphaHintsTest =
    homeOnline.then(settingsOpen).then(kbdSetting(0))
      .expect(obs.kbCells[1] == "a" and obs.kbHints[1] == ["b", "c", "", ""] and obs.kbHints[8] == ["q", "r", "s", ""])

  // 数字のモード: 記号 32 種類を打てる。押す前のキーにも行き先の記号が小さく出る（ナビの間は消える）
  run kbDigitSymbolsTest =
    homeOnline.then(settingsOpen).then(kbdSetting(0)).then(tap(15)).expect(w.kb.mode == MDigit)
      .expect(obs.kbHints[0] == ["", "", "!", "?"] and obs.kbHints[1] == ["#", "", "$", ";"] and obs.kbCells[0] == "1")
      .expect(obs.kbHints[13] == ["", "", "", ""] and obs.kbHints[14] == ["", "", "", ""])   // 下の段はフリックなし
      .then(flick(5, DU)).then(flick(8, DD)).then(flick(8, DR)).expect(w.kb.text == ["<dq>", "<bs>", "|"])
      .expect(obs.kbHints[8] == ["", "/", "|", "<bs>"] and obs.kbHints[4] == ["", "+", "=", "-"])
      .then(tap(12)).then(tap(14)).then(flick(10, DD))   // 左下は @、右下は .、, は 9 の下（. の真上）
      .expect(w.kb.text == ["<dq>", "<bs>", "|", "@", ".", ","] and obs.kbCells[12] == "@")
      .then(kbDown(1)).expect(obs.kbHints[1] == ["", "", "", ""])

  // 数字のモードの字は、どれも盤の内側に出る（押したキーの中に書く字がない）
  run kbDigitInGridTest = assert(0.to(15).forall(c => Set(DL, DU, DR, DD).forall(d =>
    neighbor(c, d) == -1 implies (match LAYOUT[c] { | KChars(g) => DIGIT[g][dirIndex(d)] == "" | _ => true }))))
  // 数字のモードの記号は 32 種類が 1 か所ずつ（@ は左下のキー、. は右下のキーの中央）
  pure val DIGIT_SYMS: List[str] = DIGIT.foldl(["@", "."], (l, g) => l.concat(g.slice(1, 5))).select(c => c != "")
  run kbDigitNoDupTest =
    assert(DIGIT_SYMS.length() == 32 and DIGIT_SYMS.foldl(Set(), (st, c) => st.union(Set(c))).size() == 32)
  // 並びの決まり: 1〜9 は盤の内側への向きが全部うまっている。下の段（0 と .）はフリックなし
  run kbDigitPackedTest = assert(0.to(15).forall(c => Set(DL, DU, DR, DD).forall(d =>
    match LAYOUT[c] { | KChars(g) => (DIGIT[g][dirIndex(d)] != "") == (g < 9 and neighbor(c, d) != -1) | _ => true })))
  // かなのモードでは小さな字は出さない
  run kbNoHintsInKanaTest =
    homeOnline.then(touch).then(kbdAsk).expect(obs.kbHints[0] == ["", "", "", ""])

  // 字がない向き（英字の a の右など）へ離しても何も入らない
  run kbEmptyDirTest =
    homeOnline.then(settingsOpen).then(kbdSetting(0)).then(flick(1, DR)).expect(w.kb.text == [])
      .then(flick(1, DL)).expect(w.kb.text == ["b"])

  // ゛小: か→が、つ→っ→づ、英字は大文字と小文字
  run kbMarkTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(1)).then(tap(12)).expect(w.kb.pre == ["が"])
      .then(flick(4, DU)).then(tap(12)).then(tap(12)).expect(w.kb.pre == ["が", "づ"])

  // 変換: 空白で ▼、確定で候補が 1 つ入る。⌫ で読みに戻る
  run kbConvertTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(1)).then(flick(4, DU)).then(tap(7)).expect(w.kb.conv)
      .then(tap(3)).expect(not(w.kb.conv) and w.kb.pre == ["か", "つ"])
      .then(tap(7)).then(enter).expect(w.kb.text == ["漢", "字"] and w.kb.pre == [] and w.kb.cur == 2)
      .then(tap(3)).expect(w.kb.text == ["漢"])   // 確定した候補は 1 字ずつ消える

  // 送りがな: 空白を上へなぞると始まり、次のかなで変換が始まる
  run kbOkuriTest =
    homeOnline.then(touch).then(kbdAsk).then(flick(0, DU)).then(tap(1)).then(flick(7, DU)).expect(w.kb.okuri == 2 and not(w.kb.conv))
      .then(flick(1, DU)).expect(w.kb.conv and w.kb.pre == ["う", "か", "く"])
      .expect(obs.kbCand == ["書", "く"]).then(enter).expect(w.kb.text == ["書", "く"] and w.kb.okuri == 0)

  // 次候補: 辞書の候補を順に見せ、最後は読みのまま。その次は最初に戻る。見えている候補が確定する
  run kbNextCandTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(1)).then(flick(4, DU)).expect(obs.kbCand == [])
      .then(tap(7)).expect(obs.kbCand == ["漢", "字"])
      .then(tap(7)).expect(obs.kbCand == ["感", "じ"])
      .then(tap(7)).expect(obs.kbCand == ["か", "つ"])
      .then(tap(7)).expect(obs.kbCand == ["漢", "字"])
      .then(tap(7)).then(enter).expect(w.kb.text == ["感", "じ"] and w.kb.sel == 0)

  // 次の読みを打っても、見えている候補が確定する。変換をやめると、次の変換は最初の候補から
  run kbCandTypeTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(1)).then(tap(0)).then(tap(7)).then(tap(7)).then(tap(3))
      .expect(w.kb.sel == 0 and obs.kbCand == []).then(tap(7)).expect(obs.kbCand == ["漢", "字"])
      .then(tap(7)).then(tap(2)).expect(w.kb.text == ["感", "じ"] and w.kb.pre == ["さ"] and w.kb.sel == 0)

  // 辞書に載っていない読み（代わりの辞書では 1 字の読み）は、読みのまま確定できる
  run kbNoCandTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(1)).then(tap(7)).expect(obs.kbCand == ["か"])
      .then(tap(7)).expect(obs.kbCand == ["か"]).then(enter).expect(w.kb.text == ["か"])

  // 送りがなの濁点・小さい字: 変換が始まってから ゛小 で直せる。候補は最初に戻る。送りがなのない変換では何も起きない
  run kbOkuriMarkTest =
    homeOnline.then(touch).then(kbdAsk).then(flick(0, DU)).then(tap(1)).then(flick(7, DU)).then(tap(1))
      .then(tap(7)).expect(obs.kbCand == ["欠", "か"])
      .then(tap(12)).expect(w.kb.pre == ["う", "か", "が"] and w.kb.conv and obs.kbCand == ["書", "が"])
      .then(tap(7)).then(tap(7)).expect(obs.kbCand == ["う", "か", "が"])
      .then(enter).then(tap(1)).then(tap(0)).then(tap(7)).then(tap(12)).expect(w.kb.pre == ["か", "あ"] and obs.kbCand == ["漢", "字"])

  // 送りがなを打たずに変換すると、送りがなのない変換になる
  run kbOkuriNoneTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(1)).then(tap(0)).then(flick(7, DU)).then(tap(7))
      .expect(w.kb.okuri == 0 and obs.kbCand == ["漢", "字"])

  // 候補が入りきらないときは、確定も次の読みもできず、変換中のまま残る
  pure val KB_FULL = { ...kbStart(MKana), text: 1.to(127).fold([], (l, _) => l.append("あ")), cur: 127, pre: ["か", "あ"], conv: true }
  run kbCandOverflowTest = assert(commit(KB_FULL) == KB_FULL and typeChar(KB_FULL, "さ") == KB_FULL)

  // ⌫ の長押し: 覆ったあと左へなぞると、そこからカーソルまでを選ぶ。離すと消える
  run kbBsSelectDeleteTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(tap(1)).then(tap(2)).then(enter)
      .then(kbDown(3)).expect(w.kb.press != PNone and selection(w.kb) == (0, 0))
      .then(kbHold).then(kbSlide(-2)).expect(selection(w.kb) == (1, 3) and w.kb.cur == 1)
      .then(kbUp).expect(w.kb.text == ["あ"] and w.kb.cur == 1)

  // 覆う前に離した ⌫ は、ふつうの 1 字消し
  run kbBsTapTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(tap(1)).then(enter).then(tap(3)).expect(w.kb.text == ["あ"])

  // 空白の長押し: カーソルだけ動き、何も消さない。端より先には行かない。その位置に字が入る
  run kbSpaceCursorTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(tap(1)).then(enter)
      .then(kbDown(7)).then(kbHold).then(kbSlide(-3)).then(kbUp).expect(w.kb.cur == 0 and w.kb.text == ["あ", "か"])
      .then(tap(2)).then(enter).expect(w.kb.text == ["さ", "あ", "か"] and w.kb.cur == 1)

  // ▽の読みの間は長押しにならない（カーソルを読みの外に出さない）
  run kbNoHoldWhileReadingTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(kbDown(7)).expect(not(canKbHold(w)))
      .then(kbUp).expect(w.kb.conv)

  // 押している途中で閉じたら、その操作だけを捨てる（打った字は下書きに残る）
  run kbCloseMidPressTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(kbDown(3)).then(kbHold).then(kbSlide(-1))
      .then(kbdCancel).expect(w.kb == KB_CLOSED and w.kbd == KOff)
      .then(kbdAsk).expect(w.kb.text == ["あ"] and w.kb.cur == 0 and w.kb.press == PNone)

  // モードのキー: かな → 英字 → 数字 → かな。読みの間は変えない
  run kbModeTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(15)).expect(w.kb.mode == MAlpha)
      .then(tap(15)).then(tap(0)).expect(w.kb.mode == MDigit and w.kb.text == ["1"])
      .then(tap(15)).then(tap(0)).then(tap(15)).expect(w.kb.mode == MKana)


  // ホームではエージェントへの頼みごとを打てる。設定の項目は打てない
  run kbdAskOnlyOnHomeTest =
    homeOnline.expect(not(canKbdSetting(w, 0)) and not(canKbdAsk(w)))
      .then(touch).then(kbdAsk).expect(w.kbd == KAsk and not(canKbdSetting(w, 0)))

  // 顔にさわると入力欄が出る。もう一度さわっても変わらない。使わなければ消え、またさわると出る
  run fieldShowHideTest =
    homeOnline.expect(not(canKbdCancel(w)))
      .then(touch).expect(w.field and w.kbd == KOff and w.res.idleMotion and canWake(w) and not(canTouch(w)))
      .then(kbdCancel).expect(not(w.field) and w.res.idleMotion and canTouch(w))

  // 設定が済んでいなければ、入力欄は出ない
  run fieldNeedsConfigTest =
    initWith(false).then(bootDone).then(onboardSkip).expect(w.screen == Avatar and not(canTouch(w)))

  // 会話・消灯・設定画面に移ると、入力欄は消える。画面をつけるときのタッチでは出ない
  run fieldClosesOnLeaveTest =
    homeOnline.then(touch).then(sleep).expect(not(w.field))
      .then(touch).expect(not(w.asleep) and not(w.field))
      .then(touch).then(settingsOpen).expect(not(w.field))
      .then(settingsClose).then(touch).then(wake).expect(not(w.field) and not(canTouch(w)))

  // 頼みごとを閉じると、下書きつきの入力欄に戻る。読みと変換の途中も残り、続きから打てる
  run draftKeptTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(tap(1)).then(tap(0)).then(tap(7)).then(tap(7))
      .then(kbdCancel)
      .expect(w.kbd == KOff and w.kb == KB_CLOSED and w.field and w.draft.text == ["あ"] and w.draft.conv and w.draft.sel == 1)
      .then(kbdCancel).then(touch).then(kbdAsk)
      .expect(w.draft == KB_CLOSED and w.kb.conv and obs.kbCand == ["感", "じ"])
      .then(enter).expect(w.kb.text == ["あ", "感", "じ"])

  // 設定を打っても、頼みごとの下書きは残る。設定の下書きは残さない
  run settingLeavesNoDraftTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(kbdCancel)
      .then(settingsOpen).then(kbdSetting(5)).then(tap(1)).then(kbdCancel)
      .expect(w.kb == KB_CLOSED and w.draft.text == ["あ"] and not(w.field))
      .then(kbdSetting(5)).expect(w.kb.text == [])

  // 送ると下書きは消える。落ちても消える
  run draftClearedTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(enter)
      .expect(w.draft == KB_CLOSED and not(w.field))
      .then(touch).then(kbdAsk).then(tap(0)).then(kbdCancel).then(crash).expect(w.draft == KB_CLOSED and not(w.field))

  // ログはホームで開く。最初は要点。全部に替えると、いちばん新しい所に戻る
  run logOpenSwitchTest =
    homeOnline.then(touch).then(logOpen)
      .expect(w.log == LBrief and w.logBack == 0 and not(w.field) and w.res.idleMotion and not(canTouch(w)) and not(canLogOpen(w)))
      .then(logScroll(1)).then(logScroll(1)).expect(w.logBack == 2)
      .then(logSwitch).expect(w.log == LAll and w.logBack == 0 and not(canLogScroll(w, -1)) and not(canLogScroll(w, 2)))
      .then(logSwitch).expect(w.log == LBrief)
      .then(logScroll(1)).then(logClose).expect(w.log == LOff and w.logBack == 0 and canTouch(w) and not(canLogSwitch(w)))

  // つながらないときこそ見たいので、設定が済んでいなくても、ホームなら開ける。打っている間・設定画面・会話中・消灯中は開けない
  run logOnlyHomeTest =
    initWith(false).then(bootDone).expect(not(canLogOpen(w)))
      .then(onboardSkip).expect(canLogOpen(w))
      .then(sleep).expect(not(canLogOpen(w)))
      .then(touch).then(settingsOpen).expect(not(canLogOpen(w)))
  run logNotWhileBusyTest =
    homeOnline.then(touch).then(kbdAsk).expect(not(canLogOpen(w)))
      .then(kbdCancel).then(wake).expect(not(canLogOpen(w)))

  // ログを見ている間も、エージェントは進む。会話や消灯になったら閉じる
  run logKeepsAgentTest =
    homeOnline.then(tgArrive(Chat)).then(logOpen).then(agentStart).then(llm(RText)).then(finish)
      .expect(w.log == LBrief and w.ag.phase == Ready)
      .then(wake).expect(w.log == LOff and w.logBack == 0)
  run logClosesOnLeaveTest =
    homeOnline.then(logOpen).then(sleep).expect(w.log == LOff)
      .then(touch).then(logOpen).then(crash).expect(w.log == LOff)

  // 返事の吹き出し。さわるたびに次のページに進み、最後のページで閉じる。出ている間は入力欄は出ない
  run bubblePagesTest =
    homeOnline.expect(not(canBubbleShow(w, 0)) and not(canBubbleShow(w, BUBBLE_MAX + 1)))
      .then(touch).then(bubbleShow(2)).expect(w.bubble == 2 and not(w.field) and not(canKbdAsk(w)))
      .then(touch).expect(w.bubble == 1 and not(w.field))
      .then(touch).expect(w.bubble == 0 and not(w.field))
      .then(touch).expect(w.field)

  // 見えないうちに届いた返事は、ホームに戻るまで残る。点けるためのタッチでは進まない。新しい返事は前のものと入れ替わる
  run bubbleWaitsTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(bubbleShow(3)).expect(w.kbd == KAsk and w.bubble == 3)
      .then(kbdCancel).expect(w.bubble == 3 and not(w.field) and w.draft.pre == ["あ"])
      .then(logOpen).then(logClose).then(settingsOpen).expect(w.bubble == 3 and not(canTouch(w)))
      .then(bubbleShow(1)).then(settingsClose).then(sleep).then(touch).expect(w.bubble == 1 and not(w.asleep))
      .then(touch).expect(w.bubble == 0)

  // 落ちると吹き出しは消える。設定が済んでいなければ出ない
  run bubbleClearedTest =
    homeOnline.then(bubbleShow(1)).then(crash).expect(w.bubble == 0)
      .expect(not(canBubbleShow(w, 1)))

  // 打っている間は首を止める（待機の動き・追跡・ビート・ウェイクワードを止め、画面だけ）
  run kbdHeadStillTest =
    homeOnline.then(personFound).then(touch).then(kbdAsk)
      .expect(w.res == RES_SCREEN_ONLY and not(w.person) and ownerOf(w.req, Head) == NoOwner and not(canWake(w)))
      .then(kbdCancel).expect(w.res.idleMotion and w.res.wakenet and canWake(w))

  // 打ち終わったら受信キューに入る。返事の宛先は本体（FromDevice）
  run kbdAskQueuesTurnTest =
    homeOnline.then(touch).then(kbdAsk).then(tap(0)).then(enter).then(enter)
      .expect(w.kbd == KOff and w.ag.inbox == [FromDevice] and w.kb == KB_CLOSED)
      .then(agentStart).expect(w.ag.phase == AwaitLlm and w.ag.source == FromDevice)

  // 受信キューがいっぱい・止められている間は送れない（打った文字は残したまま）
  run kbdAskBlockedWhenFullTest =
    homeOnline.then(touch).then(kbdAsk)
      .then(tgArrive(Chat)).then(tgArrive(Chat)).then(tgArrive(Chat)).then(tgArrive(Chat))
      .expect(w.kbd == KAsk and not(canKbdSubmit(w)))
  run kbdAskBlockedWhenPausedTest =
    homeOnline.then(tgArrive(CmdStop)).then(touch).then(kbdAsk).expect(not(canKbdSubmit(w)))

  // 打っている間に届いた返事は読み上げずに積む。打ち終わってから読み上げる
  run kbdNoticeWaitsTest =
    homeOnline.then(touch).then(kbdAsk).then(tgArrive(Chat)).then(agentStart).then(llm(RText)).then(finish)
      .expect(w.mode == Idle and w.kbd == KAsk and w.queue == 1 and not(canDrainQueue(w)))
      .then(kbdCancel).then(drainQueue(true)).expect(w.mode == Announce)

  // 打っている間はツールでも首を動かさない
  run kbdBlocksMotionTest =
    homeOnline.then(touch).then(kbdAsk).then(tgArrive(Chat)).then(agentStart).then(llm(RTools([Motion]))).then(runTool(TOk))
      .expect(w.execs[0].outcome == TBusy and ownerOf(w.req, Head) == NoOwner)

  // 打っている間は画面を消さない。落ちたら入力も消える
  run kbdNoSleepTest =
    homeOnline.then(touch).then(kbdAsk).expect(not(canSleep(w)))
      .then(crash).expect(w.kbd == KOff)

  // ================= セントリーモード（スマホのブラウザから見張る。3D プリンターの監視など） =================
  // スマホが tailnet 越しにつないで、見張りを始めたところまで
  run sentryOn = homeOnline.then(tailnetUp).then(remoteConnect).then(sentryStart)
  // 映像を比べた結果: 前と変わった / 変わらない
  run moving = sentryFrame(true)
  run still = sentryFrame(false)
  run stillAll = still.then(still).then(still).then(still).then(still)   // STALL_CHECKS 回

  // 見張りの間はカメラを配信に回し、ウェイクワード・追跡・待機の動きは止める。画面は消さない
  run sentryStartTest =
    sentryOn.expect(w.mode == Sentry and w.screen == Avatar and not(w.asleep))
      .expect(w.res == { ...RES_OFF, camera: true, display: true })
      .expect(not(canWake(w)) and not(canSleep(w)) and not(canSettingsOpen(w)) and not(canKbdAsk(w)))

  // 見張りはスマホがつないでいるときだけ始められる
  run sentryNeedsPhoneTest =
    homeOnline.then(tailnetUp).expect(not(canSentryStart(w)))

  // 画面が消えていても、始めると画面がつく
  run sentryWakesScreenTest =
    homeOnline.then(tailnetUp).then(remoteConnect).then(sleep).then(sentryStart)
      .expect(w.mode == Sentry and not(w.asleep))

  // 首はスマホだけが動かす。エージェントの首の動きは Busy。写真は撮れる
  run sentryHeadOnlyPhoneTest =
    sentryOn.then(remoteCmd).expect(obs.head == Owner(Remote))
      .then(remoteRelease).then(tgArrive(Chat)).then(agentStart)
      .then(llm(RTools([Motion]))).then(runTool(TOk))
      .expect(w.ag.history[2] == EToolResult({ id: 0, outcome: TBusy, isError: true }) and obs.head == NoOwner)
      .then(llm(RTools([Photo]))).then(runTool(TOk))
      .expect(w.ag.history[4] == EToolResult({ id: 1, outcome: TOk, isError: false }))

  // 見張りの間に来た返事は読み上げずに積む（終わったら読む）
  run sentryQueuesNoticeTest =
    sentryOn.then(tgArrive(Chat)).then(agentStart).then(llm(RText)).then(finish)
      .expect(w.queue == 1 and w.mode == Sentry and not(canDrainQueue(w)))
      .then(sentryStop).expect(w.mode == Idle and canDrainQueue(w))

  // ================= 外から届く通知（noticeIn。コンソールの say や、将来の cron の知らせ） =================
  // 待機中に届いた通知は積み、drainQueue で読み上げる。読み上げの間は合成だけがアリーナを持つ（カメラ・待ち受けは落ちている）
  run noticeInAnnouncesTest =
    homeOnline.then(noticeIn).expect(w.mode == Idle and w.queue == 1 and w.n.fired == 1 and canDrainQueue(w))
      .then(drainQueue(true))
      .expect(w.mode == Announce and w.res.tts and not(w.res.camera) and not(w.res.wakenet) and not(w.res.tracker) and obs.arena == ATts)
      .then(announceEnd(EndDone)).expect(w.mode == Idle and w.queue == 0 and w.n.spoken == 1)

  // 積めるのは 3 つまで。あふれた分は捨てて数える
  run noticeInOverflowTest =
    homeOnline.then(noticeIn).then(noticeIn).then(noticeIn).then(noticeIn)
      .expect(w.queue == MAX_QUEUE and w.n.dropped == 1 and w.n.fired == 4)

  // Realtime の会話中は差し込む。見張りの間は積むだけ
  run noticeInDuringTalkTest =
    talking.then(noticeIn).expect(w.mode == Talk and w.queue == 0 and w.n.injected == 1)
  run noticeInDuringSentryTest =
    sentryOn.then(noticeIn).expect(w.mode == Sentry and w.queue == 1 and not(canDrainQueue(w)))
      .then(sentryStop).then(drainQueue(true)).expect(w.mode == Announce)

  // ターンの途中に届いた通知は積むだけ。ターンが終わってから読み上げる
  run noticeInDuringTurnTest =
    tgTurn.then(noticeIn).expect(w.mode == Idle and w.queue == 1 and not(canDrainQueue(w)))
      .then(llm(RText)).then(finish).then(drainQueue(true)).expect(w.mode == Announce)

  // 電源が切れている間は届かない
  run noticeInNeedsPowerTest =
    homeOnline.then(batteryTo(BCritical)).expect(w.screen == PowerOff and not(canNoticeIn(w)))

  // スマホを閉じても、tailnet が落ちても見張りは続く（止まったときの通知は Telegram で届く）
  run sentryOutlivesPhoneTest =
    sentryOn.then(remoteDisconnect).expect(w.mode == Sentry)
      .then(tailnetDown).expect(w.mode == Sentry)

  // 終えるとふだんの待機に戻る
  run sentryStopTest =
    sentryOn.then(moving).then(still).then(sentryStop)
      .expect(w.mode == Idle and w.res == wantRes(Avatar, Idle, false, KOff, VIdle) and w.still == 0 and not(w.sawMotion))

  // 動いていたものが STALL_CHECKS 回続けて変わらなかったら、Telegram に 1 回だけ知らせる
  run sentryStallAlertTest =
    sentryOn.then(moving).then(still).then(still).then(still).then(still)
      .expect(w.n.stallAlerts == 0)
      .then(still).expect(w.n.stallAlerts == 1 and not(w.sawMotion))
      .then(stillAll).expect(w.n.stallAlerts == 1)            // 止まったままなら知らせ直さない
      .then(moving).then(stillAll).expect(w.n.stallAlerts == 2)   // また動いて止まったら、もう 1 回

  // 初めから止まっているもの（始める前に印刷が終わっていた）は知らせない
  run sentryNoMotionNoAlertTest =
    sentryOn.then(stillAll).then(stillAll).expect(w.n.stallAlerts == 0)

  // スマホで首を動かした直後の映像の違いは、動きとも止まりとも数えない（比べ直し）
  run sentryHeadMoveRestartsCountTest =
    sentryOn.then(moving).then(still).then(still).then(still).then(remoteCmd).expect(w.still == 0 and w.sawMotion)
      .then(still).then(still).then(still).then(still).expect(w.n.stallAlerts == 0)
      .then(still).expect(w.n.stallAlerts == 1)

  // インターネットが落ちている間は知らせられないので、つながってから最初の比べで知らせる
  run sentryAlertWaitsForNetTest =
    sentryOn.then(moving).then(internetDown).then(stillAll).then(still)
      .expect(w.n.stallAlerts == 0 and w.mode == Sentry and w.sawMotion)
      .then(internetUp).then(still).expect(w.n.stallAlerts == 1)

  // 落ちたら見張りも消える（RAM の状態）
  run sentryCrashTest =
    sentryOn.then(moving).then(crash).expect(w.mode == Idle and w.still == 0 and not(w.sawMotion))

  // ---------- 服装 ----------
  // 設定画面で替える。はじめは普段の姿で、押すたびに次の服になり、最後の次は普段に戻る
  run outfitSettingsTest =
    homeOnline.expect(w.outfit == Bare and not(canOutfitNext(w)))
      .then(settingsOpen).then(outfitNext).expect(w.outfit == Hacker and w.screen == Settings)
      .then(outfitNext).expect(w.outfit == Bare)
      .then(outfitNext).then(settingsClose).expect(w.outfit == Hacker and w.screen == Avatar)

  // 設定の項目を打っている間は替えられない
  run outfitNotWhileTypingTest =
    homeOnline.then(settingsOpen).then(kbdSetting(0)).expect(not(canOutfitNext(w)))
      .then(kbdCancel).expect(canOutfitNext(w))

  // 選んだ服は、再起動・異常終了・電池切れのあとも残る。初期化すると普段の姿に戻る
  run outfitKeptTest =
    initWorn(true, Hacker).expect(w.outfit == Hacker)
      .then(bootDone).then(settingsOpen).then(settingsReboot).expect(w.outfit == Hacker)
      .then(crash).expect(w.outfit == Hacker)
      .then(batteryTo(BCritical)).expect(w.outfit == Hacker)
      .then(powerOn).then(bootDone).then(settingsOpen).expect(w.outfit == Hacker)
      .then(factoryReset).expect(w.outfit == Bare)

  // エージェントに頼むと着替える。首と顔の持ち主は変わらない。もう着ている服を頼んでも成功
  run outfitToolTest =
    tgTurn.then(llm(RTools([WearHacker, WearHacker]))).then(runTool(TOk))
      .expect(w.outfit == Hacker and w.req.forall(r => r._2 != Tool))
      .then(runTool(TOk))
      .expect(w.outfit == Hacker and w.ag.history[4] == EToolResult({ id: 1, outcome: TOk, isError: false }))
      .then(llm(RTools([WearBare]))).then(runTool(TOk)).expect(w.outfit == Bare)

  // 引数がおかしいときは着替えない
  run outfitToolBadArgsTest =
    tgTurn.then(llm(RTools([WearHacker]))).then(runTool(TBadArgs))
      .expect(w.outfit == Bare and w.ag.history[2] == EToolResult({ id: 0, outcome: TBadArgs, isError: true }))

  // 設定画面を開いていても、見張りの間でも、頼めば着替える（顔の画面に戻ると見える）
  run outfitToolInSettingsTest =
    homeOnline.then(tgArrive(Chat)).then(settingsOpen).then(agentStart)
      .then(llm(RTools([WearHacker]))).then(runTool(TOk))
      .expect(w.outfit == Hacker and w.screen == Settings)
  run outfitToolInSentryTest =
    sentryOn.then(tgArrive(Chat)).then(agentStart).then(llm(RTools([WearHacker]))).then(runTool(TOk))
      .expect(w.outfit == Hacker and w.mode == Sentry)

  // ================= 音声チャット（AI プロバイダーがテキストだけのとき。本体だけで聞いて、考えて、喋る） =================
  run homeText = initWith(true).then(bootDone).then(wifiUp).then(internetUp)
  // 聞き取れて、返事を待っているところまで / 返事を読み上げているところまで
  run chatThinking = homeText.then(wake).then(heard)
  run chatSpeaking = chatThinking.then(agentStart).then(llm(RText)).then(chatReply(true)).then(finish)

  // 1 往復。文字起こし・音声合成・ウェイクワードは、同時に 1 つだけ動く。考えている間は何も動かさない
  run chatRoundTripTest =
    homeText.then(wake)
      .expect(w.mode == VChat and w.voice.phase == VListening and w.talk == TNone and w.res.stt
              and not(w.res.wakenet) and not(w.res.tracker) and not(w.res.realtime) and not(w.res.tts))
      .then(heard)
      .expect(w.voice.phase == VThinking and w.ag.inbox == [FromVoice] and not(w.res.stt) and not(w.res.tts))
      .then(agentStart).then(llm(RText)).expect(not(canFinish(w)))   // 返事を声に渡すまで、ターンを片づけない
      .then(chatReply(true)).expect(w.voice.phase == VSpeaking and w.res.tts and not(w.res.stt))
      .then(finish)
      .then(speakEnd(EndDone)).expect(w.voice.phase == VListening and w.res.stt and w.voice.n.answered == 1)
      .then(heardNothing)
      .expect(w.mode == Idle and w.voice.phase == VIdle and w.res.wakenet and w.res.tracker and not(w.res.stt))

  // 会話の間は、LED と表情をモードの表示が持つ
  run chatStatusTest =
    homeText.then(wake).expect(ownerOf(w.req, Led) == Owner(Status) and ownerOf(w.req, Face) == Owner(Status))

  // プロバイダーは設定画面で替える。Realtime の音声を持つものにすると、呼びかけは Talk になる
  run providerSwitchTest =
    homeText.expect(w.provider == PText)
      .then(settingsOpen).then(providerNext).expect(w.provider == PRealtime)
      .then(settingsClose).then(wake).expect(w.mode == Talk and w.voice.phase == VIdle and w.res.realtime)

  // 設定の項目を打っている間は替えられない
  run providerNotWhileTypingTest =
    homeText.then(settingsOpen).then(kbdSetting(0)).expect(not(canProviderNext(w)))

  // 選んだプロバイダーは、再起動・異常終了のあとも残る。初期化するとテキストだけに戻る
  run providerKeptTest =
    initAs(true, Bare, PRealtime).then(bootDone).then(crash).expect(w.provider == PRealtime)
      .then(bootDone).then(settingsOpen).then(settingsReboot).expect(w.provider == PRealtime)
      .then(bootDone).then(settingsOpen).then(providerNext).then(providerNext).then(factoryReset)
      .expect(w.provider == PText)

  // 読み上げを始められなければ、吹き出しだけにして続きを聞く
  run chatTtsUnavailableTest =
    chatThinking.then(agentStart).then(llm(RText)).then(chatReply(false))
      .expect(w.voice.phase == VListening and w.voice.n.bannered == 1 and w.res.stt)

  // 喋っている途中のタッチは、黙らせて次を聞く
  run chatTouchInterruptsTest =
    chatSpeaking.expect(not(canHeard(w)))
      .then(speakEnd(EndTouch)).expect(w.voice.phase == VListening and w.voice.n.interrupted == 1)

  // 声からのツールは Telegram と同じ経路で動く。音は見せない。写真は撮れる（確認パネルは出さない）
  run chatToolsTest =
    chatThinking.then(agentStart).then(llm(RTools([Photo, Sound]))).then(runTool(TOk)).then(runTool(TOk))
      .expect(w.execs[0].outcome == TOk and w.execs[0].mode == VChat and w.execs[1].outcome == TUnknown and not(w.overlay))

  // つながらなくて返事を作れなかったときも、そのことを喋る（返事は必ず 1 つ）
  run chatFailedTurnIsSpokenTest =
    chatThinking.then(internetDown).expect(w.mode == VChat)
      .then(agentStart).then(llm(ErrRetryable)).then(backoffElapsed).then(llm(ErrRetryable)).then(backoffElapsed)
      .then(llm(ErrRetryable)).expect(w.ag.result == Failed(FUnreachable))
      .then(chatReply(true)).expect(w.voice.phase == VSpeaking)

  // 返事を待っている間にやめたら、捨てたと数える。あとから届いた返事は喋らない。片づくまで次の会話は始めない
  run chatEndWhileThinkingTest =
    chatThinking.then(talkEnd)
      .expect(w.mode == Idle and w.voice.n.abandoned == 1 and not(canWake(w)))
      .then(agentStart).then(llm(RText)).expect(not(canChatReply(w)))
      .then(finish).expect(canWake(w))

  // 声の会話の間に届いた Telegram の返事は、積んでおいて、会話のあとで読み上げる
  run chatQueuesNoticeTest =
    homeText.then(tgArrive(Chat)).then(wake).then(agentStart).then(llm(RText)).then(finish)
      .expect(w.mode == VChat and w.queue == 1 and w.n.injected == 0 and not(canDrainQueue(w)))
      .then(heardNothing).then(drainQueue(true)).expect(w.mode == Announce)

  // エージェントが止められている間は、聞き取っても渡せない
  run chatPausedTest =
    homeText.then(tgArrive(CmdStop)).then(wake).expect(not(canHeard(w)) and canHeardNothing(w))

  // 内蔵 RAM の作業領域（アリーナ）の持ち主は 1 つまで。モード・画面・音声チャットの段階で決まる（C の sc_arena_owner と比べる）
  run arenaOwnerTest =
    homeOnline.expect(obs.arena == AListen)
      .then(sleep).expect(obs.arena == AListen)   // 画面が消えていてもウェイクワードは聞く
      .then(touch).then(wake).expect(obs.arena == ARealtime)
      .then(talkEnd).then(settingsOpen).expect(obs.arena == ANone)
      .then(settingsClose).then(tailnetUp).then(remoteConnect).then(sentryStart).expect(obs.arena == ACamera)
  run chatArenaTest =
    homeText.then(wake).expect(obs.arena == AStt)
      .then(heard).expect(obs.arena == ANone)   // 考えている間は誰も持たない（TLS に空ける）
      .then(agentStart).then(llm(RText)).then(chatReply(true)).expect(obs.arena == ATts)
      .then(finish).then(speakEnd(EndDone)).expect(obs.arena == AStt)

  // 返事を喋っている間（VSpeaking）は、Telegram を受け取らず、ほかのターンも始めない
  run chatSpeakingHoldsAgentTest =
    chatSpeaking.expect(w.res.tts and not(canTgArrive(w, Chat)))
      .then(speakEnd(EndDone)).expect(canTgArrive(w, Chat))

  // 喋っている途中で落ちたら、捨てたと数える
  run chatCrashTest =
    chatSpeaking.then(crash).expect(w.voice.phase == VIdle and w.voice.n.abandoned == 1 and w.mode == Idle)

  // 観測の can は、許される遷移と引数の一覧（C の sc_can の答え合わせに使う）。範囲の外の引数は入らない
  run canListTest =
    initWith(true).then(bootDone)
      .expect(obs.can.contains(("settingsOpen", 0)) and not(obs.can.contains(("settingsClose", 0))))
      .expect(obs.can.contains(("batteryTo", 1)) and not(obs.can.contains(("batteryTo", 0))))
      .then(settingsOpen).expect(obs.can.contains(("kbdSetting", 5)) and not(obs.can.contains(("kbdSetting", 6))))
      .then(kbdSetting(0))
      .expect(obs.can.contains(("kbDown", 15)) and not(obs.can.contains(("kbDown", 16))) and not(obs.can.contains(("kbdSetting", 0))))
}
