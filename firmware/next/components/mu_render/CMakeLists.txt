# RGB565 drawing and text for caller-owned buffers.
idf_component_register(SRCS "src/mu_draw.c" "src/mu_pie.S" "src/mu_text.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES mu_ttf heap soc log
                       LDFRAGMENTS "linker.lf")
