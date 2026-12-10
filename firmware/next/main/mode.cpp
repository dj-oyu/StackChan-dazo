#include "mode.h"
#include "devices/devices.h"
#include "robot/robot.h"
#include "voice/voice.h"

#include "esp_attr.h"
EXT_RAM_BSS_ATTR static sc_world_t s_w;   // 内蔵 RAM はマイクと通信に回す
static sc_res_t s_on;  // 今つけている資源（起動したときは全部切れている）
static int s_owner[SC_CH_COUNT] = {SC_NO_OWNER, SC_NO_OWNER};
static_assert(ROBOT_HEAD == (int)SC_CH_HEAD && ROBOT_FACE == (int)SC_CH_FACE, "RobotPart は Channel と同じ並び");

static sc_outfit_t s_outfit;   // 今、顔に着せている服（起動したときは普段の姿）
static sc_mood_t s_mood;   // 今、顔と首に出している様子（起動したときは Calm）
static_assert(MOOD_CALM == (int)SC_CALM && MOOD_SORRY == (int)SC_SORRY, "MotionMood は Mood と同じ並び");

static_assert(DRIVER_REMOTE == SC_SRC_REMOTE + 1 && DRIVER_BEAT == SC_SRC_BEAT + 1, "RobotDriver は ReqSrc と同じ並び");

// 今の状態 s_w に合わせて、資源と首・表情を切り替える。
// 資源をどうしたいかは仕様の表（sc_core の res）で決まっていて、ここは順番だけを決める
static void sync() {
    const sc_res_t &want = s_w.res;
    // 1. 先に止める。内蔵 RAM の作業領域（アリーナ）を使うもの（仕様の arenaUsers。arenaOneOwner で 1 つまで）は、
    //    止める関数が使い終わるまで待つので、止めてから始めれば持ち主が重ならない（§14.3）
    if (s_on.idle_motion && !want.idle_motion) robot_idle_motion(false);
    if (s_on.beat && !want.beat) robot_beat(false);
    if (s_on.tracker && !want.tracker) robot_tracker(false);
    if (s_on.wakenet && !want.wakenet) voice_wakenet(false);
    if (s_on.realtime && !want.realtime) voice_realtime(false);
    if (s_on.tts && !want.tts) voice_tts(false);
    if (s_on.stt && !want.stt) voice_stt(false);   // 文字起こしも内部 SRAM を取り合うので、止めてから始める
    if (s_on.display && !want.display) devices_display(false);
    if (s_on.camera && !want.camera) devices_camera(false);   // カメラは追跡と取り合うので、止めてから始める
    // 2. 始める
    if (!s_on.display && want.display) devices_display(true);
    if (!s_on.tts && want.tts) voice_tts(true);
    if (!s_on.stt && want.stt) voice_stt(true);
    if (!s_on.realtime && want.realtime) voice_realtime(true);
    if (!s_on.wakenet && want.wakenet) voice_wakenet(true);
    if (!s_on.camera && want.camera) devices_camera(true);
    if (!s_on.tracker && want.tracker) robot_tracker(true);
    if (!s_on.beat && want.beat) robot_beat(true);
    if (!s_on.idle_motion && want.idle_motion) robot_idle_motion(true);
    bool camera_started = !s_on.camera && want.camera;
    s_on = want;
    // 3. 首・表情は、要求のうち一番優先度の高いものに渡す
    for (int ch = 0; ch < SC_CH_COUNT; ch++) {
        int o = sc_owner_of(s_w.req, (sc_channel_t)ch);
        if (o == s_owner[ch]) continue;
        robot_give((RobotPart)ch, o == SC_NO_OWNER ? DRIVER_NONE : (RobotDriver)(o + 1));
        s_owner[ch] = o;
    }
    sc_mood_t mood = sc_mood(&s_w.ag);
    if (mood != s_mood) robot_mood((MotionMood)mood);
    s_mood = mood;
    if (s_w.outfit != s_outfit) robot_wear(s_w.outfit == SC_HACKER);
    s_outfit = s_w.outfit;
    if (camera_started) robot_head_home();   // 見張りは、待機の動きの途中の向きではなく、スマホで決めた向きから始める
}

void mode_init(bool configured, sc_outfit_t outfit, sc_provider_t provider) {
    sc_init(&s_w, configured, outfit, provider);
    sync();
}

sc_err_t mode_post(const sc_event_t *e) {
    sc_err_t err = sc_apply(&s_w, e);
    if (err != SC_OK) return err;
    sync();
    if (e->kind == SC_EV_REMOTE_CMD) robot_head_nudge(e->arg);   // 首は遠隔操作が持ったあとで動かす
    if (e->kind == SC_EV_BARGE_IN) voice_rt_barge();   // 返事の途中のタッチ。Realtime はつけたまま、返事だけを取り消す
    return err;
}

sc_kb_t *mode_kb() { return &s_w.kb; }
const sc_world_t *mode_world() { return &s_w; }
