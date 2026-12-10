# zclaw（https://github.com/tnm/zclaw、MIT）のうち、Claude への通信・Telegram・回数制限だけを使う。
# zc_json.c は、会話の組み立て（json_util.c の代わり。docs/zclaw-boundary.md の 4 章。PC のテスト test/host/chat_test.cpp）
# 元のコードは next/zclaw に置く（python fetch_repos.py next/zclaw で取ってきて、patches/zclaw.patch を当てる）。
# エージェントの状態は sc_core が持つので、zclaw の agent.c は使わない
set(z "${CMAKE_CURRENT_LIST_DIR}/../../zclaw/main")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${z}/llm.c")
    message(FATAL_ERROR "zclaw がない。firmware で python fetch_repos.py next/zclaw を実行する")
endif()
idf_component_register(
    SRCS "zclaw.c" "tg_json.c" "zc_json.c" "${z}/llm.c" "${z}/llm_auth.c" "${z}/text_buffer.c" "${z}/ratelimit.c" "${z}/telegram.c"
         "${z}/telegram_http_diag.c" "${z}/telegram_poll_policy.c" "${z}/telegram_targets.c"
         "${z}/telegram_chat_ids.c" "${z}/telegram_token.c" "${z}/telegram_update.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "." "${z}"   # memory.h などの名前がほかと重なるので、外に見せない。tg_json.h は telegram.c が使う
    REQUIRES sc_core jscan   # zc_json.h（Claude との会話の組み立て）が仕様の型と jscan を使う。cJSON は使わない
    PRIV_REQUIRES nvs_flash esp_wifi esp_http_client esp-tls mbedtls esp_timer
)
