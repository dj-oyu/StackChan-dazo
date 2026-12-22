# Muse アプリとの BLE ペアリング。手順と暗号は Muse Gadget SDK の mg_link_setup（Apache-2.0。python fetch_repos.py agent/muse-gadget-sdk）を
# そのまま使い、ここに書くのは NimBLE とのつなぎだけ。BLE を使うのは ESP-Mosaico だけなので、ほかの板では空の部品にする
idf_build_get_property(target IDF_TARGET)
if(NOT target STREQUAL "esp32s31")
    idf_component_register(INCLUDE_DIRS "include")
    return()
endif()
set(core "${CMAKE_CURRENT_LIST_DIR}/../../muse-gadget-sdk/xplat/mg_link_setup")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${core}/src/mg_link_setup.c")
    message(FATAL_ERROR "Muse Gadget SDK がない。firmware で python fetch_repos.py agent/muse-gadget-sdk を実行する")
endif()
idf_component_register(
    SRCS "muse_ble.c" "${core}/src/mg_link_setup.c" "${core}/src/mgls_util.c" "${core}/src/mg_token_proof.c"
         "${core}/src/crypto/mgls_crypto_builtin.c" "${core}/src/crypto/mgls_uecc.c"
    INCLUDE_DIRS "include" "${core}/include"
    PRIV_INCLUDE_DIRS "${core}/src" "${core}/src/crypto" "${core}/../../protocols"
    PRIV_REQUIRES bt)
# Wi-Fi の段を入れると、接続先（API・Noise のホスト）と、アプリが見ていた VM も受け取れる
target_compile_definitions(${COMPONENT_LIB} PUBLIC MGLS_ENABLE_WIFI=1)
