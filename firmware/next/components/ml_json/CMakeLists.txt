# microlink（Tailscale）が受ける JSON を jscan で読む（docs/jscan-spec.md 10.9）。ESP-IDF に依存しない
idf_component_register(SRCS "ml_json.c" INCLUDE_DIRS "include" REQUIRES jscan)
