# 3D の顔。形と色のデータ（face3d_data.cpp）は tools/face3d/export_face.py で、手（hand_model.h）は tools/face3d/blender/make_hands.py で作る
idf_component_register(
    SRCS "face3d.cpp" "face3d_data.cpp" "raster.cpp" "hands.cpp" "marks.cpp" "rain.cpp"
    INCLUDE_DIRS "include"
    REQUIRES lipsync      # 口の形（mouth.h）
    PRIV_REQUIRES jscan   # rain.cpp が jsample.h（字の並びの形）を使う
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -Wno-missing-braces -Wno-missing-field-initializers)
# ESP-Mosaico: 480x480 の画面に 1.6 倍で描く
if(CONFIG_SC_BOARD_MOSAICO)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC FACE3D_W=480 FACE3D_H=480 FACE3D_CX=240 FACE3D_CY=246 FACE3D_SCALE=1.6f)
endif()
