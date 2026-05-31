# Ultra-lightweight Human Detection (UHD) component.
# Ported from PINTO0309/esp-who (custom branch) example, trimmed to embed a single
# local .espdl model. Upstream: https://github.com/PINTO0309/UHD
#
# Model: R variant (anc8 / width-mult 16), 64x64 input, INT8, ~218 KB.
# Outputs are split heads "box" / "quality" (the *_nopost_nocat export).
set(srcs uhd_detect.cpp)
set(include_dirs .)
set(requires esp-dl)

set(model_name "ultratinyod_res_anc8_w16_64x64_opencv_inter_nearest_static_nopost_nocat")
set(model_path "${CMAKE_CURRENT_LIST_DIR}/model/${model_name}.espdl")
if(NOT EXISTS ${model_path})
    message(FATAL_ERROR "UHD model .espdl not found: ${model_path}\n"
                        "Download it from the UHD releases and place it under components/uhd_detect/model/.")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${include_dirs}
                       REQUIRES ${requires}
                       EMBED_FILES ${model_path})

# The embedded-symbol base mirrors EMBED_FILES' name mangling (dots -> underscores):
#   <model_name>.espdl  ->  _binary_<model_name>_espdl_start
set(model_symbol ${model_name}_espdl)
target_compile_definitions(${COMPONENT_LIB} PUBLIC
    UHD_MODEL_SYMBOL=${model_symbol}
    UHD_MODEL_NAME=\"${model_name}\")
