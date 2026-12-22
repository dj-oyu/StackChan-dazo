# ESP-Mosaico（ESP32-S31）向けにビルドして書き込む。ESP-IDF v6.2 で（ESP32-S31 はプレビューの対象）。
#   pwsh -File firmware/agent/flash_mosaico.ps1                 # ビルドして書き込み、ログを 20 秒見る
#   pwsh -File firmware/agent/flash_mosaico.ps1 -Monitor 0 -Port COM7
# 先に python fetch_repos.py agent/esp-mosaico-bsp（と agent/zclaw などほかの agent/）で部品を取ってくる。
# 初めて（工場出荷のファームなど、USB の CDC がないとき）は、BOOT を押しながら USB-C を挿してダウンロードモードにしておく
param([string]$Port, [int]$Monitor = 20, [switch]$NoFlash, [switch]$SG90)
$ErrorActionPreference = "Continue"
$agent = $PSScriptRoot
$build = "$agent\build_mosaico"
$defaults = "sdkconfig.defaults;sdkconfig.defaults.mosaico"
if ($SG90) {
    $build += "_sg90"
    $defaults += ";sdkconfig.defaults.sg90"
}
. C:\Espressif\tools\Microsoft.v6.2.PowerShell_profile.ps1 *> $null
$cfg = @("--preview", "-C", $agent, "-B", $build, "-D", "IDF_TARGET=esp32s31", "-D", "SDKCONFIG=$build\sdkconfig",
         "-D", "SDKCONFIG_DEFAULTS=$defaults")
idf.py @cfg build
if ($LASTEXITCODE -ne 0) { Write-Host "ビルドが失敗した"; exit 1 }
if ($NoFlash) { exit 0 }
$fa = @("$agent\mosaico_flash.py", $build, "--monitor", $Monitor)
if ($Port) { $fa += @("--port", $Port) }
python @fa
exit $LASTEXITCODE
