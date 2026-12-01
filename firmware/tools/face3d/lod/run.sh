#!/bin/bash
# ゴールデンから形を書き出し、実機の塗り方で描いて数える。出力は build/（Git に入れない）。counts_*.txt は上書きする。
# 使い方: bash run.sh [表情。初期値は smirk_r。ほかに wide2 など]
cd "$(dirname "$0")" || exit 1
pose=${1:-smirk_r} out=build/$pose
rm -rf "$out"; mkdir -p "$out"
"$LOCALAPPDATA/Microsoft/WindowsApps/blender-launcher.exe" --background --factory-startup --python "$(cygpath -w "$PWD/export_lod.py")" -- \
  "$(cygpath -w "$PWD/../golden/stackchan_golden_v2.blend")" "$(cygpath -w "$PWD/../blender")" "$(cygpath -w "$PWD/$out")" "$pose" >/dev/null 2>&1
for i in $(seq 1 100); do [ -f "$out/result_export.txt" ] && break; sleep 1; done
cat "$out/result_export.txt"; echo
head -1 "$out/result_export.txt" | grep -q OK || exit 1
zig c++ -std=c++17 -O2 lod.cpp -o build/lod.exe || exit 1
in=(); lay=""; k=0
: > "$out/counts.txt"
for lod in full A B C D E F; do
  for v in front left right dark; do
    view=$v tag=day
    [ $v = dark ] && view=front tag=dark
    n=$(build/lod.exe "$out" $lod $view $tag "$out/${lod}_$v.ppm") || exit 1
    [ $v = dark ] || echo "$n $(build/lod.exe "$out" $lod $view $tag "$out/tmp.ppm" 64 | cut -d' ' -f15)" >> "$out/counts.txt"
    in+=(-i "$out/${lod}_$v.ppm"); lay="$lay$((k % 4 * 320))_$((k / 4 * 240))|"; k=$((k + 1))
  done
done
cp "$out/counts.txt" "counts_$pose.txt"
cat "counts_$pose.txt"
ffmpeg -v error -y "${in[@]}" -filter_complex "xstack=inputs=$k:layout=${lay%|}" "$out/sheet.png"
