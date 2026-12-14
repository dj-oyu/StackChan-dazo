# 実機（M5Stack CoreS3 + StackChan の胴体）向けにビルドして書き込む。
#   pwsh -File firmware/agent/flash.ps1 -Port COM9            # ビルドして書き込み、ログを見る（Ctrl-] で終わる）
#   pwsh -File firmware/agent/flash.ps1 -Port COM9 -NoMonitor
# 設定（Wi-Fi・Telegram）は消さない。初めてのときは先に agent/provision.ps1 で書く
param([Parameter(Mandatory)][string]$Port, [switch]$NoMonitor)
$ErrorActionPreference = "Continue"
$agent = $PSScriptRoot
$build = "$agent\build_cores3"
. C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1 *> $null
$cfg = @("-C", $agent, "-B", $build, "-D", "SDKCONFIG=$build\sdkconfig", "-D", "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.cores3")
idf.py @cfg build
if ($LASTEXITCODE -ne 0) { Write-Host "ビルドが失敗した"; exit 1 }
idf.py @cfg -p $Port flash
if ($LASTEXITCODE -ne 0) { Write-Host "書き込みが失敗した"; exit 1 }
if (-not $NoMonitor) { idf.py @cfg -p $Port monitor }
