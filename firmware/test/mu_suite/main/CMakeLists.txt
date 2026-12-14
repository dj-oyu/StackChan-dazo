idf_component_register(SRCS "suite.cpp" REQUIRES mu face3d esp_lcd esp_partition esp_driver_uart esp_timer)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)   # MU_CONFIG_DEFAULT() は一部だけ書く
esptool_py_flash_to_partition(flash "font" "${CMAKE_CURRENT_SOURCE_DIR}/../../../agent/font/jp_sans.ttf")
