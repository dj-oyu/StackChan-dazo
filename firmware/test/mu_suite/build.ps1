# mu の測りものを ESP32-S3（ESP-IDF 6.0.1、CoreS3 と同じ）と ESP32-S31（6.2 のプレビュー、ESP-Mosaico と同じ）向けにビルドし、
# esp-emu に渡す 16 MB のイメージ build_<chip>\merged_flash.bin を作る。1 つずつ、かかった秒数と結果を出す（全部の出力は build_<chip>.log）。
#   pwsh -File firmware/test/mu_suite/build.ps1 [-Chips esp32s3,esp32s31]
param([string[]]$Chips = @("esp32s3", "esp32s31"))
$here = $PSScriptRoot
$t0 = Get-Date
function Say($m) { "[{0,5:N0} s] {1}" -f ((Get-Date) - $t0).TotalSeconds, $m }
$fail = 0
foreach ($chip in $Chips) {
    $b = "$here\build_$chip"
    $log = "$b.log"
    Remove-Item $log -ErrorAction SilentlyContinue
    $idf = if ($chip -eq "esp32s31") { "v6.2" } else { "v6.0.1" }
    $pre = if ($chip -eq "esp32s31") { "'--preview', " } else { "" }   # 配列で渡す（文字列の中に直に書くと idf.py が -C を読めない）
    Say "${chip}: building with IDF $idf (log $log)"
    # 文字列で渡す（スクリプトブロックだと、子の出力が終わるまで返ってこない）
    $cmd = "`$env:MSYSTEM = `$null; " +   # Git Bash から呼ばれても idf.py が断らないように
           ". 'C:\Espressif\tools\Microsoft.$idf.PowerShell_profile.ps1' *> `$null; " +
           "`$a = @($pre'-C', '$here', '-B', '$b', '-D', 'IDF_TARGET=$chip', '-D', 'SDKCONFIG=$b\sdkconfig'); " +
           "idf.py @a build; if (`$LASTEXITCODE) { exit `$LASTEXITCODE }; " +
           "Set-Location '$b'; python -m esptool --chip $chip merge-bin --pad-to-size 16MB -o merged_flash.bin '@flash_args'; exit `$LASTEXITCODE"
    pwsh -NoProfile -Command $cmd *>&1 | ForEach-Object {
        "$_" | Out-File -Append -Encoding utf8 $log
        if ("$_" -match "error:|binary size|Wrote 0x|FAILED") { "   $_" }
    }
    $r = $LASTEXITCODE
    Say "${chip}: exit $r"
    if ($r -ne 0) { $fail = 1 }
}
exit $fail
