# QEMU（ESP32-S3）でのテスト: 新しいファーム（agent/）をビルドし、QEMU で起動して、
# Quint のトレースを UART で流す。状態が仕様と一致すること、資源と首・表情を実際に切り替えたことを確かめる。
#   pwsh -File firmware/test/qemu/run.ps1          # シナリオのテストのトレース
#   $env:SIM=100; pwsh -File firmware/test/qemu/run.ps1   # それに加えて、ランダムなトレース
#   $env:QEMU_SHOTS="$PWD\shots"; pwsh -File firmware/test/qemu/run.ps1   # 初期設定の手順の各ページの画面も PNG で保存
#   pwsh -File firmware/test/qemu/run.ps1 -Interactive   # ビルドして QEMU を起動し、本体の液晶を窓に出す。UART に手でイベントを打つ（Ctrl-A X で終わる）
# 先に PC のテスト（test/host/run.sh）を回す。そこでトレースも作られる。
param([switch]$Interactive)
# 外部コマンドの stderr で止まらないように。失敗は $LASTEXITCODE で見る
$ErrorActionPreference = "Continue"
$here = $PSScriptRoot
$fw = Resolve-Path "$here\..\.."
$agent = "$fw\agent"
$build = "$agent\build_qemu"   # 実機のビルド（build_cores3）とは別に持つ

# PATH の bash は WSL のことがあるので、Git の bash を使う
$bash = Join-Path (Split-Path (Split-Path (Get-Command git).Source)) "bin\bash.exe"
& $bash (("$fw/test/host/run.sh") -replace "\\", "/")
if ($LASTEXITCODE -ne 0) { Write-Host "PC のテストが落ちた（先にそちらを直す）"; exit 1 }

# 画面に出す字がフォントにあるか（ない字は画面で消えるだけで、エラーにならない）
python "$here\check_glyphs.py"
if ($LASTEXITCODE -ne 0) { exit 1 }

# ESP-IDF（v6.0.1）
. C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1 *> $null
idf.py -C $agent -B $build -D SDKCONFIG="$build\sdkconfig" -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.qemu" build *> "$here\build.log"
if ($LASTEXITCODE -ne 0) { Get-Content "$here\build.log" -Tail 40; Write-Host "ビルドが失敗した（$here\build.log）"; exit 1 }

Push-Location $build
python -m esptool --chip esp32s3 merge_bin --fill-flash-size 16MB -o qemu_flash.bin "@flash_args" *> $null
Pop-Location
if ($LASTEXITCODE -ne 0) { Write-Host "flash イメージを作れなかった"; exit 1 }

$qemu = Get-ChildItem C:\Espressif\tools -Recurse -Filter qemu-system-xtensa.exe | Select-Object -First 1
if (-not $qemu) { Write-Host "QEMU がない: python `$env:IDF_PATH\tools\idf_tools.py install qemu-xtensa"; exit 1 }

if ($Interactive) {
    Write-Host "未設定として起動する（Onboarding 画面）。設定済みにするなら: init 1 → bootDone → wifiUp → internetUp → wake → talkConnected → talkEnd（Ctrl-A X で終わる）"
    # 本体の液晶が窓に出る。UART はこの端末
    & $qemu.FullName -display sdl -serial mon:stdio -machine esp32s3 -drive "file=$build\qemu_flash.bin,if=mtd,format=raw"
    exit 0
}

$traces = Get-ChildItem "$fw\test\host\build\traces\*.itf.json" | ForEach-Object FullName
python "$here\qemu_replay.py" $qemu.FullName "$build\qemu_flash.bin" @traces
exit $LASTEXITCODE
