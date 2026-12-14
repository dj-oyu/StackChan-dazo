# かな漢字変換の辞書を作り、本体に書く。先に flash.ps1 でファームを書いておく（辞書の領域もそのとき用意される）。
#   pwsh -File firmware/agent/dict.ps1 -Jisyo SKK-JISYO.ML -Port COM9   # 作って書く
#   pwsh -File firmware/agent/dict.ps1 -Jisyo SKK-JISYO.ML              # 作るだけ（agent/dict/skk_dict.bin）
# 辞書は https://github.com/skk-dev/dict から自分で取ってくる（S・M・ML は入る。L は大きすぎる）。
# 辞書は GPL-2.0-or-later。作った skk_dict.bin は Git に入れず、ファームと一緒に配らない。
param([Parameter(Mandatory)][string]$Jisyo, [string]$Port)
$ErrorActionPreference = "Continue"
$agent = $PSScriptRoot
$prep = "$agent\skk_prep\tools\skk_prep.py"
if (-not (Test-Path $prep)) { Write-Host "辞書を作る道具がない。firmware で python fetch_repos.py agent/skk_prep を実行する"; exit 1 }
if (-not (Test-Path $Jisyo)) { Write-Host "辞書がない: $Jisyo"; exit 1 }
New-Item -ItemType Directory -Force "$agent\dict" | Out-Null
$bin = "$agent\dict\skk_dict.bin"
$env:PYTHONIOENCODING = "utf-8"
python $prep build $Jisyo --strip-annotations --max-size 0x200000 -o $bin
if ($LASTEXITCODE -ne 0) { Write-Host "辞書を作れなかった"; exit 1 }
if (-not $Port) { exit 0 }

. C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1 *> $null
# 書く場所は、本体のパーティション表から名前で探す（領域がなければ、何も書かずに失敗する）
python "$env:IDF_PATH\components\partition_table\parttool.py" --port $Port --baud 460800 write_partition --partition-name skk_dict --input $bin
if ($LASTEXITCODE -ne 0) { Write-Host "書き込みが失敗した"; exit 1 }
Write-Host "書いた。本体が再起動したら、変換で使える"
