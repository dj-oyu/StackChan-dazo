# Muse の VM とのセッション。WebSocket・Noise XX・フレームは Muse Gadget SDK（Apache-2.0。python fetch_repos.py agent/muse-gadget-sdk）の
# noise_core と Beken 版の mg_link_* をそのまま使い、暗号は ESP-IDF の Mbed TLS（PSA）に任せる。ここに書くのは命令の受け答えと API の本文だけ。
# 使うのは ESP-Mosaico だけなので、ほかの板では空の部品にする
idf_build_get_property(target IDF_TARGET)
if(NOT target STREQUAL "esp32s31")
    idf_component_register(INCLUDE_DIRS "include")
    return()
endif()
set(sdk "${CMAKE_CURRENT_LIST_DIR}/../../muse-gadget-sdk")
set(link "${sdk}/beken/components/mg_wifi/link")
set(cmd "${sdk}/beken/components/mg_cmd/core")
set(noise "${sdk}/esp32/components/noise_core")
set(rng "${sdk}/esp32/components/secure_random")
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    if(NOT EXISTS "${link}/mg_noise.cpp")
        message(FATAL_ERROR "Muse Gadget SDK がない。firmware で python fetch_repos.py agent/muse-gadget-sdk を実行する")
    endif()
    file(STRINGS "${link}/mg_noise.cpp" patched REGEX "MGN_PSA")
    if(NOT patched)
        message(FATAL_ERROR "Muse Gadget SDK にパッチが当たっていない。firmware で python fetch_repos.py agent/muse-gadget-sdk を実行する")
    endif()
endif()
idf_component_register(
    SRCS "muse_control.c" "muse_clip.c" "muse_api.c" "${cmd}/mgc_wire.c"
         "${link}/mg_link_session.c" "${link}/mg_link_core.c" "${link}/mg_link_carrier.c" "${link}/mg_tunnel_core.c" "${link}/mg_noise.cpp"
         "${noise}/src/ClientSession.cpp" "${noise}/src/InitiatorHandshake.cpp" "${noise}/src/PsaCryptoBackend.cpp" "${noise}/src/ServiceCodec.cpp"
         "${noise}/src/Status.cpp" "${noise}/src/Transport.cpp" "${noise}/src/TransportFrameCodec.cpp" "${rng}/secure_random.c"
    INCLUDE_DIRS "include" "${link}" "${cmd}" "${rng}/include"
    PRIV_INCLUDE_DIRS "${noise}/include"
    REQUIRES jscan
    PRIV_REQUIRES mbedtls esp_timer esp_wifi bt)
# MGN_PSA: mg_noise.cpp の暗号を noise_core の PsaCryptoBackend にする（patches/muse-gadget-sdk.patch）。
# NOISE_CORE_SECURE_RANDOM: 電波が動いていない（乱数が弱い）ときは鍵を作らない
target_compile_definitions(${COMPONENT_LIB} PRIVATE MGN_PSA=1 NOISE_CORE_SECURE_RANDOM=1)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
