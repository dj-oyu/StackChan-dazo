# test/clock をビルドする（-Port を付けると書き込む）。S3 は IDF 6.0.1、S31 は 6.2。全部の出力は build_<chip>.log、ここには要所と秒数だけ出す
#   pwsh -File firmware/test/clock/build.ps1 -Chip esp32s3 -Port COM9
param([ValidateSet("esp32s3", "esp32s31")][string]$Chip = "esp32s3", [string]$Port = "")
$here = $PSScriptRoot
$t0 = Get-Date
function Say($m) { "[{0,5:N0} s] {1}" -f ((Get-Date) - $t0).TotalSeconds, $m }
$b = "$here\build_$Chip"
$log = "$b.log"
Remove-Item $log -ErrorAction SilentlyContinue
$idf = if ($Chip -eq "esp32s31") { "v6.2" } else { "v6.0.1" }
$pre = if ($Chip -eq "esp32s31") { "'--preview', " } else { "" }
$flash = if ($Port) { "; idf.py @a -p $Port flash" } else { "" }
Say "${Chip}: building with IDF $idf (log $log)"
$cmd = "`$env:MSYSTEM = `$null; . 'C:\Espressif\tools\Microsoft.$idf.PowerShell_profile.ps1' *> `$null; " +
       "`$a = @($pre'-C', '$here', '-B', '$b', '-D', 'IDF_TARGET=$Chip', '-D', 'SDKCONFIG=$b\sdkconfig'); " +
       "idf.py @a build; if (`$LASTEXITCODE) { exit `$LASTEXITCODE }$flash; exit `$LASTEXITCODE"
pwsh -NoProfile -Command $cmd *>&1 | ForEach-Object {
    "$_" | Out-File -Append -Encoding utf8 $log
    if ("$_" -match "error:|binary size|Hash of data verified|Hard resetting|FAILED|failed") { "   $_" }
}
$r = $LASTEXITCODE
Say "${Chip}: exit $r"
exit $r
