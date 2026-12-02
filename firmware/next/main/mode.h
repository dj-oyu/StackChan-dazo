// 本体の方針（§15.2 決まり 3）。状態は sc_core が持ち、ここは「状態が変わったら、何を止めて何を始めるか」だけ。
#pragma once
#include "sc_core.h"

void mode_init(bool configured, sc_outfit_t outfit, sc_provider_t provider);
// 起こってよい遷移なら状態を進め、資源と首・LED・表情を切り替える
sc_err_t mode_post(const sc_event_t *e);
const sc_world_t *mode_world();
sc_kb_t *mode_kb();   // 変換の候補を入れる（sc_kb_offer）ためだけに使う。ほかの書き換えは mode_post で
