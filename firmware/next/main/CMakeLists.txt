# 板は Kconfig の SC_BOARD_QEMU で選ぶ（QEMU のテストは sdkconfig.defaults.qemu、実機は sdkconfig.defaults.cores3）
set(srcs "main.cpp" "mode.cpp" "voice/voice.cpp" "robot/robot.cpp" "robot/motion.cpp" "apps/ui.cpp" "apps/text.cpp" "apps/touch.cpp"
         "apps/log.cpp" "apps/logview.cpp" "apps/voiceui.cpp")
if(CONFIG_SC_BOARD_QEMU)
    list(APPEND srcs "devices/qemu.cpp")
else()
    list(APPEND srcs "devices/cores3.cpp" "net/net.cpp" "net/web.cpp" "net/tg.cpp" "net/tailnet.cpp"
         "brain/brain.cpp" "brain/chat.cpp" "dict.cpp" "voice/tts.cpp" "voice/stt.cpp" "voice/listen.cpp" "voice/realtime.cpp" "voice/rt.cpp" "devices/mic.cpp" "devices/echo.cpp" "devices/pcm.cpp" "devices/arena.cpp" "devices/charlcd.cpp" "devices/marquee.cpp")
endif()
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    REQUIRES sc_core sc_console ui_font face3d esp_driver_uart esp_driver_usb_serial_jtag esp_driver_i2c esp_driver_i2s esp_driver_spi
             esp_lcd esp_timer nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_http_client
             esp-tls mbedtls zclaw skk_core tts_dict esp_partition jscan esp-sr)
if(NOT CONFIG_SC_BOARD_QEMU)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mbedtls_ssl_conf_ca_cb" "-Wl,--wrap=xTaskCreatePinnedToCore")   # net/net.cpp
    foreach(f malloc calloc free heap_caps_malloc heap_caps_calloc heap_caps_aligned_alloc heap_caps_aligned_calloc heap_caps_calloc_prefer heap_caps_free)
        target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")   # devices/arena.cpp
    endforeach()
endif()
# esp-sr（AEC）が esp-dl のコンパイルを自分の分に絞るので、文字起こしのモデルが使う演算も全部登録し直す
idf_build_get_property(build_components BUILD_COMPONENTS)
if("espressif__esp-dl" IN_LIST build_components)
    idf_component_get_property(espdl_dir espressif__esp-dl COMPONENT_DIR)
    include(${espdl_dir}/cmake/compile_register.cmake)
    esp_dl_compile_add_yml(${CMAKE_CURRENT_SOURCE_DIR}/espdl_all.compile_req.yml)
endif()
