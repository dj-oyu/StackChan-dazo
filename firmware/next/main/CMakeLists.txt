# 板は Kconfig の SC_BOARD_QEMU で選ぶ（QEMU のテストは sdkconfig.defaults.qemu、実機は sdkconfig.defaults.cores3）
set(srcs "main.cpp" "mode.cpp" "voice/voice.cpp" "robot/robot.cpp" "robot/motion.cpp" "apps/ui.cpp" "apps/text.cpp")
if(CONFIG_SC_BOARD_QEMU)
    list(APPEND srcs "devices/qemu.cpp")
else()
    list(APPEND srcs "devices/cores3.cpp" "net/net.cpp" "net/web.cpp" "net/tg.cpp" "net/tailnet.cpp")
endif()
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    REQUIRES sc_core sc_console ui_font face3d esp_driver_uart esp_driver_usb_serial_jtag esp_driver_i2c esp_driver_spi
             esp_lcd esp_timer nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_http_client
             esp-tls mbedtls)
