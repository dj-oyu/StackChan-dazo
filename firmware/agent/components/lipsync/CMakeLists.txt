# 口パク: 音から口の形を決め、画面に見える時刻に合わせる。何で描くか（3D の顔、2D、サーボ）は決めない。使い方は README.md
idf_component_register(SRCS "lips.cpp" "lips_sanotts.cpp" "lip_aim.cpp" INCLUDE_DIRS "include")
