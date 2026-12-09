# 3D の顔。形と色のデータ（face3d_data.cpp）は tools/face3d/export_face.py で、手（hand_model.h）は tools/face3d/blender/make_hands.py で作る
idf_component_register(
    SRCS "face3d.cpp" "face3d_data.cpp" "raster.cpp" "hands.cpp"
    INCLUDE_DIRS "include"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -Wno-missing-braces -Wno-missing-field-initializers)
