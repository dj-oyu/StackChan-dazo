# 板は Kconfig で選ぶ。SC_BOARD_QEMU（QEMU のテスト。sdkconfig.defaults.qemu）、SC_BOARD_MOSAICO（ESP32-S31 なら自動で。
# sdkconfig.defaults.mosaico）、どちらでもなければ CoreS3（sdkconfig.defaults.cores3）
set(srcs "main.cpp" "mode.cpp" "voice/voice.cpp" "robot/robot.cpp" "robot/motion.cpp" "apps/ui.cpp" "apps/text.cpp" "apps/touch.cpp"
         "apps/log.cpp" "apps/logview.cpp" "apps/voiceui.cpp")
set(net_srcs "net/net.cpp" "net/web.cpp" "net/tg.cpp" "net/tailnet.cpp" "brain/brain.cpp" "dict.cpp")
if(CONFIG_SC_BOARD_QEMU)
    list(APPEND srcs "devices/qemu.cpp")
elseif(CONFIG_SC_BOARD_MOSAICO)   # 読み上げと文字起こしはある。ウェイクワード・エコーキャンセル（esp-sr）・Realtime・カメラはない
    list(APPEND srcs "devices/mosaico.cpp" "devices/mosaico_usb.c" "voice/tts.cpp" "voice/stt.cpp" "voice/cloud_stt.cpp" "voice/listen.cpp" ${net_srcs})
else()
    list(APPEND srcs "devices/cores3.cpp" "net/net.cpp" "net/web.cpp" "net/tg.cpp" "net/tailnet.cpp"
         "brain/brain.cpp" "dict.cpp" "voice/tts.cpp" "voice/stt.cpp" "voice/listen.cpp" "voice/realtime.cpp" "voice/rt.cpp" "devices/mic.cpp" "devices/echo.cpp" "devices/pcm.cpp" "devices/arena.cpp" "devices/charlcd.cpp" "devices/marquee.cpp")
endif()
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    REQUIRES sc_core sc_console face3d lipsync mu esp_partition esp_driver_uart esp_driver_usb_serial_jtag esp_driver_i2c esp_driver_i2s esp_driver_spi
             esp_lcd esp_timer nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_http_client
             esp-tls mbedtls zclaw draw skk_core tts_dict esp_partition jscan)
# 板ごとの部品（esp-sr、BSP など）は idf_component.yml の rules で選び、そこから REQUIRES に入る
if(NOT CONFIG_SC_BOARD_QEMU)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mbedtls_ssl_conf_ca_cb" "-Wl,--wrap=xTaskCreatePinnedToCore")   # net/net.cpp
endif()
if(CONFIG_SC_BOARD_MOSAICO)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")   # devices/mosaico.cpp（落ちた場所を残す）
endif()
if(NOT CONFIG_SC_BOARD_QEMU AND NOT CONFIG_SC_BOARD_MOSAICO)
    foreach(f malloc calloc free heap_caps_malloc heap_caps_calloc heap_caps_aligned_alloc heap_caps_aligned_calloc heap_caps_calloc_prefer heap_caps_free)
        target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")   # devices/arena.cpp
    endforeach()
endif()
# esp-sr（AEC）が esp-dl のコンパイルを自分の分に絞るので、文字起こしのモデルが使う演算も全部登録し直す
idf_build_get_property(build_components BUILD_COMPONENTS)
if("espressif__esp-dl" IN_LIST build_components)
    idf_component_get_property(espdl_dir espressif__esp-dl COMPONENT_DIR)
    include(${espdl_dir}/cmake/compile_register.cmake)
    if(CONFIG_SC_BOARD_MOSAICO)   # esp-sr がないので、文字起こしの分だけ（全部だとアプリが 4 MB に入らない）
        esp_dl_compile_add_yml(${CMAKE_CURRENT_SOURCE_DIR}/ralomi.compile_req.yml)
    else()
        esp_dl_compile_add_yml(${CMAKE_CURRENT_SOURCE_DIR}/espdl_all.compile_req.yml)
    endif()
endif()
# ESP-IDF v6.2 の GCC（ESP-Mosaico）は、microlink の strncpy を -Werror=stringop-truncation で止める。終端は microlink が自分で書いているので、警告に戻す
if("microlink" IN_LIST build_components)
    idf_component_get_property(ml_lib microlink COMPONENT_LIB)
    target_compile_options(${ml_lib} PRIVATE "-Wno-error=stringop-truncation")
endif()
# ESP-Mosaico の液晶（CO5300）の QSPI の速さ。BSP は 40 MHz（patches/esp-mosaico-bsp.patch の BSP_LCD_PCLK_HZ）。idf.py -DSC_LCD_MHZ=40 で戻せる
set(SC_LCD_MHZ 80 CACHE STRING "ESP-Mosaico LCD QSPI clock (MHz)")
if("esp-mosaico-bsp" IN_LIST build_components)
    idf_component_get_property(bsp_lib esp-mosaico-bsp COMPONENT_LIB)
    target_compile_definitions(${bsp_lib} PRIVATE BSP_LCD_PCLK_HZ=${SC_LCD_MHZ}000000)
endif()
# 画面の字のフォント（区画 font）も、idf.py flash でアプリと一緒に書く。QEMU のテストの flash イメージ（flash_args から作る）にも入る
# 書くファイルは、ビルドの場所に .bin の名前で写してから渡す（device broker は、flasher_args.json がビルドの場所の外か、
# .bin でないファイルを指すと断る）。中身は jp_sans.ttf のまま
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../font/jp_sans.ttf" "${CMAKE_BINARY_DIR}/font/jp_sans.bin" COPYONLY)
esptool_py_flash_to_partition(flash "font" "${CMAKE_BINARY_DIR}/font/jp_sans.bin")
