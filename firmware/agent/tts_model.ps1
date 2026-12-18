# CoreS3 の読み上げモデルだけを切り替える。-Port を省けばファイルの検査だけ。
param([Parameter(Mandatory)][string]$Model, [string]$Port)
$ErrorActionPreference = "Stop"
if ($Port -and (Test-Path "$PSScriptRoot/voice_data/hn112")) {
    throw "HN112 はファームに組み込みます。モデル区画だけの書き換えは不要です。"
}
$path = (Resolve-Path -LiteralPath $Model).Path
switch ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash) {
    "A1EB6B0812E2AD2A228836088A3E34160CB66731492FB957A5891605DB2FA1B6" { Write-Host "SAAN v4 int8" }
    "1D38E89286EAA50CFF7197498A6AF978F2589D10DBBE6C3809A588AD0C4B2F2A" { Write-Host "N80W" }
    default { throw "未対応のモデル、または SHA256 が一致しません" }
}
if (!$Port) { exit 0 }
. C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1 *> $null
python "$env:IDF_PATH\components\partition_table\parttool.py" --port $Port --baud 921600 write_partition --partition-name tts_model --input $path
exit $LASTEXITCODE
