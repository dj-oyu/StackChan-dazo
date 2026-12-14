# zclaw（https://github.com/tnm/zclaw、MIT）のうち、Claude への通信・Telegram・回数制限を使う。
# 記憶と定期実行の道具（tools_memory.c・tools_cron.c・cron.c）と、エージェントのループ（agent.c・agent_commands.c。段 3 でパッチを当てた。
# 口は zclaw.h の zclaw_start・zclaw_submit・zclaw_cancel）もビルドに入れてあるが、まだどこからも呼ばない（docs/zclaw-boundary.md の 8 章）。
# 上流のファイルのうち、次のものは同じ口を持つ自前のファイルで置き換える:
#   json_util.c → zc_json.c（会話の組み立て。4 章。PC のテスト test/host/chat_test.cpp）
#   tools.c・builtin_tools.def・memory.c → zc_tools.c（道具の表と、設定と記憶の読み書き。test/host/tools_test.c）
#   cJSON.h → この置き場の cJSON.h・zc_cjson.c（にせの cJSON。test/host/cjson_test.c）
#   local_admin.c・user_tools.c・http_gate.c → zclaw.c の空の関数
# 元のコードは agent/zclaw に置く（python fetch_repos.py agent/zclaw で取ってきて、patches/zclaw.patch を当てる）。
# 今の会話は、まだ sc_core と main/brain が回す（zc_json をじかに使う）。agent.c に替わるのは段 4・5。PC のテストは test/host/agent_test.c
set(z "${CMAKE_CURRENT_LIST_DIR}/../../zclaw/main")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${z}/llm.c")
    message(FATAL_ERROR "zclaw がない。firmware で python fetch_repos.py agent/zclaw を実行する")
endif()
idf_component_register(
    SRCS "zclaw.c" "tg_json.c" "zc_json.c" "zc_cjson.c" "zc_tools.c" "${z}/llm.c" "${z}/llm_auth.c" "${z}/text_buffer.c" "${z}/ratelimit.c" "${z}/telegram.c"
         "${z}/telegram_http_diag.c" "${z}/telegram_poll_policy.c" "${z}/telegram_targets.c"
         "${z}/telegram_chat_ids.c" "${z}/telegram_token.c" "${z}/telegram_update.c"
         "${z}/agent.c" "${z}/agent_commands.c" "${z}/cron.c" "${z}/cron_utils.c" "${z}/tools_cron.c" "${z}/tools_memory.c" "${z}/memory_keys.c" "${z}/tools_common.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "." "${z}"   # memory.h などの名前がほかと重なるので、外に見せない。tg_json.h は telegram.c が、にせの cJSON.h は zclaw のソースが使う
    REQUIRES sc_core jscan   # zc_json.h（Claude との会話の組み立て）が仕様の型と jscan を使う。本物の cJSON（json）は使わない
    PRIV_REQUIRES nvs_flash esp_wifi esp_http_client esp-tls mbedtls esp_timer esp_netif   # esp_netif: cron.c の SNTP
)
# 上流の cron.c の strncpy（すぐ後で終わりの 0 を足している）を、新しい GCC（ESP-IDF v6.2。Mosaico）が誤りにする。
# 上流のファイルは直さず、このファイルの警告だけ外す
set_source_files_properties("${z}/cron.c" PROPERTIES COMPILE_OPTIONS "-Wno-stringop-truncation")
