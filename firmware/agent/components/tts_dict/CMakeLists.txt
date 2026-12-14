# 読み上げ sanoTTS-jp（https://github.com/ayutaz/sanoTTS-jp、コードは MIT）の合成と辞書引き（jdict）、その前処理。
# 元のコードは agent/sanotts に置く（python fetch_repos.py agent/sanotts で取ってきて、patches/sanotts.patch を当てる）。
# パッチは値プールを塊ごとに deflate した形（poolz。agent/tts_dict_pack.py が作る）を読めるようにする。展開は ROM の tinfl。
# 辞書を引く前に、Open JTalk の text2mecab（sanoTTS-jp に入っている。修正 BSD）で半角の英数字・記号・カナを全角に直す。
# 辞書の英字の見出し語は全角しかないので、直さないと英単語に読みが付かず、音から消える。
# 合成の組み立ては sanoTTS-jp の esp32/components/saanotts_core と同じ（W8A8 + PIE、Open JTalk の一時ヒープは PSRAM）。
# PIE は ESP32-S3 の Xtensa 版と、ESP-Mosaico（ESP32-S31）の RISC-V 版（xespv。patches/sanotts.patch で足した）
set(s "${CMAKE_CURRENT_LIST_DIR}/../../sanotts/csrc")
set(e "${CMAKE_CURRENT_LIST_DIR}/../../sanotts/esp32")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${s}/jdict.c")
    message(FATAL_ERROR "sanoTTS-jp がない。firmware で python fetch_repos.py agent/sanotts を実行する")
endif()
file(GLOB oj "${s}/openjtalk/*.c")   # text2mecab.c も入る
idf_component_register(
    SRCS "${s}/jdict.c" "tts_inflate.c" "en_kana.c" "tts_text.c"
         "${s}/saanotts.c" "${s}/saanotts_stream.c" "${s}/fft.c" "${s}/saanotts_int8.c" "${s}/g2p.c" "${s}/line.c"
         "${s}/accent.c" "${s}/njd_rules.c" "${s}/label_ids.c" ${oj}
         "${e}/main/saan_kanji.c" "${e}/components/saanotts_core/oj_heap_psram.c"
    INCLUDE_DIRS "${s}" "${s}/openjtalk" "${e}/main" "include"
    PRIV_INCLUDE_DIRS "${e}/components/saanotts_core"
    PRIV_REQUIRES esp_rom heap
)
target_compile_definitions(${COMPONENT_LIB} PUBLIC CHARSET_UTF_8 SAAN_KANJI=1 LABEL_IDS_EXTERNAL_SCRATCH=1 LABEL_IDS_MAX_TOKENS=256)
target_compile_definitions(${COMPONENT_LIB} PRIVATE SAAN_INT8_ACT=1 SAAN_PIE=1 "SAAN_PORT_HEADER=\"saan_port_esp32.h\"")
set_source_files_properties(${oj} PROPERTIES COMPILE_OPTIONS "-include;${s}/oj_heap_psram.h")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-sign-compare -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable)   # 速さを測った構成（-O2）。警告は元のコードのまま
