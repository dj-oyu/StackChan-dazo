# 3D の顔。形と色のデータ（face3d_data.cpp）は tools/face3d/export_face.py で作る
idf_component_register(
    SRCS "face3d.cpp" "face3d_data.cpp" "raster.cpp"
    INCLUDE_DIRS "include"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-missing-braces -Wno-missing-field-initializers)
