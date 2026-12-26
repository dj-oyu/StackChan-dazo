#!/usr/bin/env bash
# PC 上のテスト: Quint のトレースを作り、C の sc_core で再生する。
#   bash firmware/test/host/run.sh            # シナリオのテスト（stackchan_test.qnt）のトレース
#   SIM=200 bash firmware/test/host/run.sh    # それに加えて、ランダムなトレースを 200 本
# 必要なもの: quint, python, zig（zig cc を C コンパイラーとして使う）
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
spec="$here/../../spec"
core="$here/../../components/sc_core"
console="$here/../../components/sc_console"
out="${OUT:-$here/build}"   # 同時に別のテストを回すときは OUT で分ける（消し合わないように）

# 過剰設計・過剰実装の検査（budget.json）。ここで落ちたら、テストより先に直す
python "$here/../../tools/harness/check.py"
python -B "$here/hn112_test.py"
python -B "$here/camera_usb_test.py"
rm -rf "$out"; mkdir -p "$out/traces"

exe="$out/sc_replay"
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe="$exe.exe" ;; esac
jobs="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
log="$out/logs"; mkdir -p "$log"
pids=()
# Windows の quint（と Volta の node）は cmd を通るので、--match の正規表現の | が cmd に食われる。
# あれば本物の node.exe で quint の本体を直に呼ぶ
qcli="$(dirname "$(command -v quint)")/node_modules/@informalsystems/quint/dist/src/cli.js"
qnode="$(node -e 'process.stdout.write(process.execPath)' 2>/dev/null || true)"
q() { if [ -f "$qcli" ] && [ -n "$qnode" ]; then "$qnode" "$qcli" "$@"; else quint "$@"; fi; }

# 1) C のビルド、2) 仕様のテスト（名前で jobs 個に分ける）、3) ランダムなトレース（種を変えて jobs 個に分ける）は
#    互いに独立なので、全部同時に走らせる。どれかが落ちたら、その出力を見せて止まる
zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined \
  -I"$core/include" -I"$console/include" "$core/sc_core.c" "$core/kbd.c" "$console/sc_console.c" "$here/sc_replay.c" \
  -o "$exe" >"$log/build.txt" 2>&1 &
pids+=("$!:build")

# 顔と首の動き（ESP-IDF に依存しない部分）。仕様のトレースとは別に試す
agent="$here/../../agent"
(zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$agent/main/robot" -I"$agent/components/face3d/include" -I"$agent/components/lipsync/include"   "$agent/main/robot/motion.cpp" "$agent/components/lipsync/lips.cpp" "$here/motion_test.cpp" -o "$out/motion_test.exe" && "$out/motion_test.exe") >"$log/motion.txt" 2>&1 &
pids+=("$!:motion")
(zig cc -x c++ -std=c++17 -I"$agent/main/devices" "$here/sg90_test.cpp" -o "$out/sg90_test.exe" && "$out/sg90_test.exe") >"$log/sg90.txt" 2>&1 &
pids+=("$!:sg90")
(zig cc -x c++ -std=c++17 -DCONFIG_SC_BOARD_MOSAICO=1 -I"$agent/main" -I"$agent/main/apps" -I"$agent/main/devices" "$agent/main/apps/photo.cpp" "$here/camera_test.cpp" -o "$out/camera_test.exe" && "$out/camera_test.exe") >"$log/camera.txt" 2>&1 &
pids+=("$!:camera")
(zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$agent/components/lipsync/include" "$agent/components/lipsync"/*.cpp "$here/lips_test.cpp" -o "$out/lips_test.exe" && "$out/lips_test.exe") >"$log/lips.txt" 2>&1 &
pids+=("$!:lips")

# Claude との会話の組み立て（jscan で読み書きする）。cJSON は答え合わせにだけ使う（ファームには入らない）。
# repos.json で test/cjson に取ってくる（ファームが使っていたのと同じ v1.7.19）
cjson="$here/../cjson"
jscan="$agent/components/jscan"
[ -f "$cjson/cJSON.c" ] || { echo "cJSON がない。先に python fetch_repos.py test/cjson で取ってくる"; exit 1; }
(zig cc -O1 -I"$cjson" -c "$cjson/cJSON.c" -o "$out/cjson.o" &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/c_$c.o" || exit 1; done &&
 zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$core/include" -I"$jscan/include" -I"$agent/components/zclaw/include" \
   -c "$agent/components/zclaw/zc_json.c" -o "$out/zc_json.o" &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$agent/components/zclaw/include" -I"$core/include" -I"$cjson" -I"$jscan/include" \
   "$here/chat_test.cpp" "$out/zc_json.o" "$out/cjson.o" "$out/c_jscan.o" "$out/c_jscan_cls.o" -o "$out/chat_test.exe" && "$out/chat_test.exe") >"$log/chat.txt" 2>&1 &
pids+=("$!:chat")

# 絵の道具（components/draw）: SVG と動きの表を読み、agent/svg の描く側で本当に描いて、画素で確かめる
svg="$agent/svg"; draw="$agent/components/draw"
[ -f "$svg/interpreter/interpreter.c" ] || { echo "SVG の変換がない。firmware で python fetch_repos.py agent/svg を実行する"; exit 1; }
vinc="-DSVG_ANIM_MAX_NODES=64u -DSVG_ANIM_MAX_TRACKS=96u -DSVG_RENDER_MAX_PATH_NODES=64u -I$svg/interpreter -I$svg/protocol -I$svg/renderer"
(for c in interpreter/interpreter interpreter/svg_anim interpreter/svg_ttf_provider protocol/ir_framing renderer/renderer renderer/renderer_pie renderer/renderer_fx; do zig cc -std=c11 -O1 $vinc -c "$svg/$c.c" -o "$out/v_$(basename "$c").o" || exit 1; done &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/v_$c.o" || exit 1; done &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined $vinc -I"$draw" -I"$draw/include" -I"$jscan/include" \
   "$draw/drawing.cpp" "$draw/document.cpp" "$draw/pages.cpp" "$draw/palette.cpp" "$draw/source.cpp" "$draw/slides.cpp" "$draw/song.cpp" "$draw/speech.cpp" "$here/draw_test.cpp" "$out"/v_*.o -o "$out/draw_test.exe" && "$out/draw_test.exe" "$agent/font/jp_sans.ttf") >"$log/draw.txt" 2>&1 &
pids+=("$!:draw")

# JSON の読み書き（jscan）。素直な構文解析と cJSON を答え合わせの相手にする（docs/jscan-spec.md の 8 章）
(zig cc -O1 -I"$cjson" -c "$cjson/cJSON.c" -o "$out/j_cjson.o" &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$jscan/include" -c "$jscan/$c.c" -o "$out/j_$c.o" || exit 1; done &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$jscan/include" -I"$cjson"    "$here/jscan_test.cpp" "$out/j_jscan.o" "$out/j_jscan_cls.o" "$out/j_cjson.o" -o "$out/jscan_test.exe" && "$out/jscan_test.exe") >"$log/jscan.txt" 2>&1 &
pids+=("$!:jscan")

# 文字の雨（face3d の考え中の背景）に流す字を、文から飛び飛びに読む jsample（jscan の 1 段目と Bitap を使う）
(for c in jsample jscan_cls; do zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$jscan/include" -c "$jscan/$c.c" -o "$out/s_$c.o" || exit 1; done &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$jscan/include" "$here/jsample_test.cpp" "$out/s_jsample.o" "$out/s_jscan_cls.o" -o "$out/jsample_test.exe" && "$out/jsample_test.exe") >"$log/jsample.txt" 2>&1 &
pids+=("$!:jsample")

# Telegram の JSON（zclaw の telegram.c から呼ぶ tg_json）。cJSON を答え合わせの相手にする
zc="$agent/components/zclaw"
(zig cc -O1 -I"$cjson" -c "$cjson/cJSON.c" -o "$out/t_cjson.o" &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/t_$c.o" || exit 1; done &&
 zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$jscan/include" -c "$zc/tg_json.c" -o "$out/tg_json.o" &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$cjson" -I"$zc" -I"$jscan/include" \
   "$here/tg_test.cpp" "$out/tg_json.o" "$out/t_cjson.o" "$out/t_jscan.o" "$out/t_jscan_cls.o" -o "$out/tg_test.exe" && "$out/tg_test.exe") >"$log/tg.txt" 2>&1 &
pids+=("$!:tg")

# にせの cJSON（agent/components/zclaw/cJSON.h。zclaw のソースにだけ見せる）。同じテストを本物の cJSON とにせものでビルドし、
# それぞれが書き出した結果をバイトまで比べる。にせものだけの決まり（置き場が足りないとき・根の数）は、にせもののビルドが自分で確かめる
kflags="-std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined"
(zig cc -O1 -I"$cjson" -c "$cjson/cJSON.c" -o "$out/k_cjson.o" &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/k_$c.o" || exit 1; done &&
 zig cc $kflags -I"$jscan/include" -I"$zc" -c "$zc/zc_cjson.c" -o "$out/k_zc_cjson.o" &&
 zig cc $kflags -I"$cjson" "$here/cjson_test.c" "$out/k_cjson.o" -o "$out/cjson_real.exe" &&
 zig cc $kflags -I"$zc" "$here/cjson_test.c" "$out/k_zc_cjson.o" "$out/k_jscan.o" "$out/k_jscan_cls.o" -o "$out/cjson_fake.exe" &&
 "$out/cjson_real.exe" >"$out/cjson_real.txt" && "$out/cjson_fake.exe" >"$out/cjson_fake.txt" &&
 { cmp "$out/cjson_real.txt" "$out/cjson_fake.txt" || { diff "$out/cjson_real.txt" "$out/cjson_fake.txt" | head -20; exit 1; }; } &&
 echo "cjson_test: 本物とにせもので $(wc -l <"$out/cjson_real.txt") 行が同じ") >"$log/cjson.txt" 2>&1 &
pids+=("$!:cjson")

# zclaw の道具（自前の表 zc_tools.c と、上流の tools_memory.c・tools_cron.c・cron.c）。NVS は tools_test.c の中の表。
# FreeRTOS と esp_err.h・esp_log.h の代わりは zclaw の PC のテスト用のもの（agent/zclaw/test/host）を借り、足りない分は shim に置く。
# 実機（xtensa・riscv）は char に符号がないので、同じにする（符号があると、上流の検査が日本語を制御文字と見て断る）
zt="$agent/zclaw"
tflags="-O1 -g -Wall -Wextra -Werror -funsigned-char -fsanitize=undefined -fno-sanitize-trap=undefined -I$zc -I$here/shim -I$zt/main -I$zt/test/host -I$jscan/include"
(for c in "$jscan/jscan.c" "$jscan/jscan_cls.c" "$zt"/main/{cron,cron_utils,tools_cron,tools_memory,memory_keys,tools_common}.c \
          "$zt/test/host/mock_freertos.c" "$zc/zc_tools.c" "$zc/zc_cjson.c"; do
   zig cc -std=gnu11 $tflags -c "$c" -o "$out/zt_$(basename "$c").o" || exit 1; done &&
 zig cc -std=c11 $tflags "$here/tools_test.c" "$out"/zt_*.o -o "$out/tools_test.exe" && "$out/tools_test.exe") >"$log/tools.txt" 2>&1 &
pids+=("$!:tools")

# zclaw のエージェント（patches/zclaw.patch で直した agent.c と、包み zclaw.c）。Claude の返事は agent_test.c の台本。
# 出来事の順番、1 回の返事の複数の道具と門、取り消しと履歴の巻き戻し、黙って捨てる道の TURN_END、2 つの会話
aflags="$tflags -I$zc/include -I$core/include"
(for c in "$jscan/jscan.c" "$jscan/jscan_cls.c" "$zt"/main/{agent,agent_commands}.c "$zc"/{zclaw,zc_json,zc_cjson}.c; do
   zig cc -std=gnu11 $aflags -c "$c" -o "$out/za_$(basename "$c").o" || exit 1; done &&
 zig cc -std=gnu11 $aflags "$here/agent_test.c" "$out"/za_*.o -o "$out/agent_test.exe" && "$out/agent_test.exe" | grep -v '^\[[IWE]\]') >"$log/agent.txt" 2>&1 &
pids+=("$!:agent")

# microlink（Tailscale）の JSON（ml_json）。元の microlink（v2.3.0）の cJSON の読み方を答え合わせの相手にする（docs/jscan-spec.md 10.9）
mj="$agent/components/ml_json"
(zig cc -O1 -I"$cjson" -c "$cjson/cJSON.c" -o "$out/m_cjson.o" &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/m_$c.o" || exit 1; done &&
 zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$jscan/include" -I"$mj/include" -c "$mj/ml_json.c" -o "$out/ml_json.o" &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$mj/include" -I"$cjson" -I"$jscan/include" \
   "$here/ml_json_test.cpp" "$out/ml_json.o" "$out/m_cjson.o" "$out/m_jscan.o" "$out/m_jscan_cls.o" -o "$out/ml_json_test.exe" && "$out/ml_json_test.exe") >"$log/ml_json.txt" 2>&1 &
pids+=("$!:ml_json")

# microlink のパケットのフィルター。cJSON で読む元の版（v2.3.0 を git から取り出す）と、jscan で読む版（パッチ後）を比べる
ml="$agent/microlink/components/microlink"
[ -f "$ml/src/ml_filter.c" ] || { echo "microlink がない。firmware で python fetch_repos.py agent/microlink を実行する"; exit 1; }
mo="$out/ml_orig"; mkdir -p "$mo"
o_names="init reset update_from_map set_local set_local6 check_inbound note_outbound get_stats"
o_defs=""; for f in $o_names; do o_defs="$o_defs -Dml_filter_$f=o_ml_filter_$f"; done
mflags="-std=c11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=undefined -fno-sanitize-trap=undefined -I$here/shim"   # PC ではログが空なので、使われない引数がある
(git -C "$agent/microlink" show b454b16:components/microlink/src/ml_filter.c >"$mo/ml_filter.c" &&
 git -C "$agent/microlink" show b454b16:components/microlink/include/ml_filter.h >"$mo/ml_filter.h" &&
 zig cc -O1 -I"$cjson" -c "$cjson/cJSON.c" -o "$out/f_cjson.o" &&
 for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/f_$c.o" || exit 1; done &&
 zig cc $mflags -I"$ml/include" -c "$ml/src/ml_routes.c" -o "$out/f_routes.o" &&
 zig cc $mflags -I"$mo" -I"$ml/include" -I"$cjson" $o_defs -c "$mo/ml_filter.c" -o "$out/f_orig.o" &&
 zig cc $mflags -I"$ml/include" -I"$jscan/include" -c "$ml/src/ml_filter.c" -o "$out/f_new.o" &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$here/shim" -I"$ml/include" -I"$jscan/include" -I"$cjson" \
   "$here/ml_filter_test.cpp" "$out/f_orig.o" "$out/f_new.o" "$out/f_routes.o" "$out/f_cjson.o" "$out/f_jscan.o" "$out/f_jscan_cls.o" -lws2_32 -o "$out/ml_filter_test.exe" &&
 "$out/ml_filter_test.exe") >"$log/ml_filter.txt" 2>&1 &
pids+=("$!:ml_filter")

# 指の動きからイベントを決める処理（キーボード・設定画面）
(zig cc -std=c11 -O1 -I"$core/include" -c "$core/sc_core.c" -o "$out/t_core.o" && zig cc -std=c11 -O1 -I"$core/include" -c "$core/kbd.c" -o "$out/t_kbd.o" &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$agent/main" -I"$core/include" "$agent/main/apps/touch.cpp" "$here/touch_test.cpp" "$out/t_core.o" "$out/t_kbd.o" -o "$out/touch_test.exe" && "$out/touch_test.exe") >"$log/touch.txt" 2>&1 &
pids+=("$!:touch")

# 顔の上に重ねる物（入力欄・吹き出し）が変わったら、画面の全部を描き直すか。描く側は、描いた物の並びを覚えるだけの代わり
(for c in sc_core kbd; do zig cc -std=c11 -O1 -I"$core/include" -c "$core/$c.c" -o "$out/u_$c.o" || exit 1; done &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -D'strlcpy(d,s,n)=snprintf(d,n,"%s",s)' -I"$here/shim" -I"$agent/zclaw/test/host" -I"$agent/main" -I"$core/include" \
   "$agent/main/apps/ui.cpp" "$here/ui_test.cpp" "$out/u_sc_core.o" "$out/u_kbd.o" -o "$out/ui_test.exe" && "$out/ui_test.exe") >"$log/ui.txt" 2>&1 &
pids+=("$!:ui")

# 文字起こしの前後（log-Mel・話し終わりの検出・CTC の読み出し）。モデル（esp-dl）は実機だけ
(zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$agent/main" "$agent/main/voice/listen.cpp" "$here/listen_test.cpp" -o "$out/listen_test.exe" && "$out/listen_test.exe") >"$log/listen.txt" 2>&1 &
pids+=("$!:listen")

# Realtime の声の会話の形の変換（G.711・16 → 8 kHz・base64・WebSocket のフレーム・メッセージ）と、I2S0 の 25 → 16 kHz。つなぐところは実機だけ
(for c in jscan jscan_cls; do zig cc -std=c11 -O1 -I"$jscan/include" -c "$jscan/$c.c" -o "$out/r_$c.o" || exit 1; done &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$agent/main" -I"$jscan/include"    "$agent/main/voice/rt.cpp" "$agent/main/devices/pcm.cpp" "$here/rt_test.cpp" "$out/r_jscan.o" "$out/r_jscan_cls.o" -o "$out/rt_test.exe" && "$out/rt_test.exe") >"$log/rt.txt" 2>&1 &
pids+=("$!:rt")

# ログ画面の行をためる処理（鍵を伏せることも）
(zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$agent/main" "$agent/main/apps/log.cpp" "$here/log_test.cpp" -o "$out/log_test.exe" && "$out/log_test.exe") >"$log/log.txt" 2>&1 &
pids+=("$!:log")

# Muse の VM との命令の受け答えと API の本文。列とフレームの形は Muse Gadget SDK のものをそのまま使う
mv="$agent/components/muse_vm"; sdk="$agent/muse-gadget-sdk/beken/components"
[ -f "$sdk/mg_cmd/core/mgc_wire.c" ] || { echo "Muse Gadget SDK がない。firmware で python fetch_repos.py agent/muse-gadget-sdk を実行する"; exit 1; }
(for c in "$jscan/jscan.c" "$jscan/jscan_cls.c" "$sdk/mg_cmd/core/mgc_wire.c" "$sdk/mg_wifi/link/mg_link_carrier.c"; do
   zig cc -std=gnu11 -O1 -I"$jscan/include" -c "$c" -o "$out/mv_$(basename "$c").o" || exit 1; done &&
 zig cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$mv/include" -I"$jscan/include" -I"$sdk/mg_cmd/core" -I"$sdk/mg_wifi/link" \
   "$mv/muse_control.c" "$mv/muse_clip.c" "$mv/muse_api.c" "$here/muse_test.c" "$out"/mv_*.o -o "$out/muse_test.exe" && "$out/muse_test.exe") >"$log/muse.txt" 2>&1 &
pids+=("$!:muse")

# 文字の液晶（LCD1602）に流す文字列
(zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$agent/main" "$agent/main/devices/marquee.cpp" "$here/marquee_test.cpp" -o "$out/marquee_test.exe" && "$out/marquee_test.exe") >"$log/marquee.txt" 2>&1 &
pids+=("$!:marquee")

# かな漢字変換の辞書引き。小さなテスト用の辞書を skk_prep.py で作って引く
skk="$agent/skk/components/skk_core"
[ -f "$skk/skk_dict.c" ] && [ -f "$agent/skk_prep/tools/skk_prep.py" ] || { echo "skk がない。firmware で python fetch_repos.py agent/skk agent/skk_prep を実行する"; exit 1; }
(python "$agent/skk_prep/tools/skk_prep.py" build "$here/test_dict.txt" --encoding utf-8 -q -o "$out/test_dict.bin" &&
 for c in "$core/sc_core.c" "$core/kbd.c" "$skk/skk_dict.c" "$skk/skk_kana.c"; do zig cc -std=c11 -O1 -I"$core/include" -I"$skk/include" -c "$c" -o "$out/d_$(basename "$c").o" || exit 1; done &&
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$agent/main" -I"$core/include" -I"$skk/include" "$agent/main/dict.cpp" "$here/dict_test.cpp" "$out"/d_*.o -o "$out/dict_test.exe" && "$out/dict_test.exe" "$out/test_dict.bin") >"$log/dict.txt" 2>&1 &
pids+=("$!:dict")

# 読み上げの辞書引き: 前処理（半角 → 全角）と、詰め直した辞書（rec5 と poolz）の全エントリが配布の辞書と一致するか。
# 配布の辞書は大きいので Git に入れていない。agent/voice_data.ps1 で取ってきたときだけ辞書も試す
sano="$agent/sanotts/csrc"
[ -f "$sano/jdict.c" ] || { echo "sanoTTS-jp がない。firmware で python fetch_repos.py agent/sanotts を実行する"; exit 1; }
tdict="$agent/components/tts_dict"
python "$agent/en_kana_pack.py" --chunk 16 "$out/en_kana_test.bin" "$here/en_kana_test.tsv" >/dev/null ||
  { echo "英単語のテスト用の辞書を作れない"; exit 1; }
zig build-obj -O ReleaseSafe -fno-emit-h "$here/inflate.zig" -femit-bin="$out/inflate.o" || { echo "inflate.zig を作れない"; exit 1; }
tts="$agent/voice_data/dl/k1-dict-135000-4mb.bin"
targs=(); [ -f "$tts" ] && targs=("$tts" "$out/tts_dict.bin") || echo "読み上げの辞書は試さない（pwsh -File agent/voice_data.ps1 が要る）"
( { [ ${#targs[@]} -eq 0 ] || python "$agent/tts_dict_pack.py" "$tts" "$out/tts_dict.bin"; } &&
 zig cc -std=c11 -O1 -DCHARSET_UTF_8 -c "$sano/openjtalk/text2mecab.c" -o "$out/text2mecab.o" &&
 zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$sano" -I"$sano/openjtalk" \
   -I"$tdict/include" "$here/tts_dict_test.c" "$sano/jdict.c" "$tdict/en_kana.c" "$tdict/tts_text.c" \
   "$out/text2mecab.o" "$out/inflate.o" -o "$out/tts_dict_test.exe" &&
 "$out/tts_dict_test.exe" "$out/en_kana_test.bin" "${targs[@]}") >"$log/tts.txt" 2>&1 &
pids+=("$!:tts")

# 英単語 → カタカナの読み: テスト用の小さい辞書で引き方と置き換えを確かめ、取ってきたデータがあれば本物の辞書でも試す
kana="$agent/voice_data/dl/kanalizer-dataset.jsonl"
eargs=(); [ -f "$kana" ] && eargs=("$out/en_kana.bin")
( { [ ${#eargs[@]} -eq 0 ] || python "$agent/en_kana_pack.py" "$out/en_kana.bin" "$kana" "$agent/en_kana_extra.tsv"; } &&
  zig cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined \
    -I"$tdict/include" "$here/en_kana_test.c" "$tdict/en_kana.c" "$out/inflate.o" -o "$out/en_kana_test.exe" &&
  "$out/en_kana_test.exe" "$out/en_kana_test.bin" "${eargs[@]}") >"$log/en_kana.txt" 2>&1 &
pids+=("$!:en_kana")

# 押せるスライドの進み方（spec/slides.qnt）。ランダムなトレースを行に直し、C++ の slides.cpp で再生する。読み込むときの確かめ deck_links は draw_test が試す
(cd "$spec" && q test slides_test.qnt && q run slides.qnt --invariant=safety --max-steps=30 --max-samples=1000 &&
 mkdir -p "$out/slides" && q run slides.qnt --mbt --max-steps=30 --max-samples=200 --n-traces=200 --seed=7 --out-itf="$out/slides/t_{seq}.itf.json" >/dev/null &&
 python - "$out/slides" >"$out/slides.txt" <<'PY' &&
import glob, json, sys
num = lambda v: int(v["#bigint"])
for f in sorted(glob.glob(sys.argv[1] + "/t_*.itf.json")):
    print("trace")
    for i, st in enumerate(json.load(open(f))["states"]):
        s, act = st["s"], st["mbt::actionTaken"]
        if i == 0:
            for p in s["deck"]:
                print("page", int(p["reply"]), num(p["next"]), *sorted(num(t) for t in p["links"]["#set"]))
        pick = st["mbt::nondetPicks"]["t" if act == "pick" else "d"]
        arg = num(pick["value"]) if pick["tag"] == "Some" else 0
        print(act, arg, num(s["page"]), s["phase"]["tag"], num(s["replies"]))
PY
 zig c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-trap=undefined -I"$draw" "$draw/slides.cpp" "$here/slides_test.cpp" -o "$out/slides_test.exe" &&
 "$out/slides_test.exe" "$out/slides.txt") >"$log/slides.txt" 2>&1 &
pids+=("$!:slides")
mapfile -t names < <(sed -n 's/^  run \([A-Za-z0-9_]*Test\) *=.*/\1/p' "$spec/stackchan_test.qnt")
for ((j = 0; j < jobs; j++)); do
  pick=()
  for ((i = j; i < ${#names[@]}; i += jobs)); do pick+=("${names[i]}"); done
  [ ${#pick[@]} -eq 0 ] && continue
  re="^($(IFS='|'; echo "${pick[*]}"))\$"
  (cd "$spec" && q test stackchan_test.qnt --match="$re" \
     --out-itf="$out/traces/test_{test}_{seq}.itf.json") >"$log/test_$j.txt" 2>&1 &
  pids+=("$!:test_$j")
done

if [ -n "${SIM:-}" ]; then
  for ((j = 0; j < jobs; j++)); do
    n=$(( (SIM + jobs - 1 - j) / jobs )); [ "$n" -eq 0 ] && continue
    (cd "$spec" && q run stackchan.qnt --max-steps=40 --n-traces="$n" --max-samples="$n" --seed="$(( RANDOM * 32768 + RANDOM ))" \
       --out-itf="$out/traces/sim_${j}_{seq}.itf.json") >"$log/sim_$j.txt" 2>&1 &
    pids+=("$!:sim_$j")
  done
fi

bad=0
for pj in "${pids[@]}"; do
  if ! wait "${pj%%:*}"; then
    bad=1; echo "== ${pj#*:} が失敗した（先に直す） =="; grep -v '^ *ok ' "$log/${pj#*:}.txt" | tail -30
  fi
done
[ "$bad" -eq 0 ] || exit 1
echo "spec tests: $(cat "$log"/test_*.txt | grep -c '^ *ok ') passing / ${#names[@]}"

python "$here/replay.py" "$exe" "$out"/traces/*.itf.json
