# ESP-Mosaico（ESP32-S31）向けにビルドして書き込む。ESP-IDF v6.2 で（ESP32-S31 はプレビューの対象）。
#   pwsh -File firmware/next/flash_mosaico.ps1                 # ビルドして書き込み、ログを 20 秒見る
#   pwsh -File firmware/next/flash_mosaico.ps1 -Monitor 0 -Port COM7
# 先に python fetch_repos.py next/esp-mosaico-bsp（と next/zclaw などほかの next/）で部品を取ってくる。
# 初めて（工場出荷のファームなど、USB の CDC がないとき）は、BOOT を押しながら USB-C を挿してダウンロードモードにしておく
param([string]$Port, [int]$Monitor = 20, [switch]$NoFlash)
$ErrorActionPreference = "Continue"
$next = $PSScriptRoot
$build = "$next\build_mosaico"
. C:\Espressif\tools\Microsoft.v6.2.PowerShell_profile.ps1 *> $null
$cfg = @("--preview", "-C", $next, "-B", $build, "-D", "IDF_TARGET=esp32s31", "-D", "SDKCONFIG=$build\sdkconfig",
         "-D", "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.mosaico")
idf.py @cfg build
if ($LASTEXITCODE -ne 0) { Write-Host "ビルドが失敗した"; exit 1 }
if ($NoFlash) { exit 0 }
$fa = @("$next\mosaico_flash.py", $build, "--monitor", $Monitor)
if ($Port) { $fa += @("--port", $Port) }
python @args
exit $LASTEXITCODE
