# Run a Blender Python script in the background and wait for it.
#   .\run_blender.ps1 make_hands.py build\hands_wip.blend build\renders
# Blender from the Microsoft Store can only be started through its launcher alias, which
# returns before Blender is done and does not pass Blender's console output back, so the script is
# wrapped: when it ends it writes <last argument>\done.txt, or error.txt with the traceback.
param([Parameter(Mandatory)][string]$Script, [Parameter(ValueFromRemainingArguments)][string[]]$ScriptArgs)

$blender = (Get-Command blender -ErrorAction SilentlyContinue).Source
if (-not $blender) { $blender = "$env:LOCALAPPDATA\Microsoft\WindowsApps\blender-launcher.exe" }
$scriptPath = (Resolve-Path $Script).Path.Replace('\', '/')
$full = @($ScriptArgs | ForEach-Object { [IO.Path]::GetFullPath((Join-Path (Get-Location) $_)).Replace('\', '/') })
$status = $full[-1]
New-Item -ItemType Directory -Force $status | Out-Null
foreach ($f in 'done.txt', 'error.txt') { if (Test-Path "$status/$f") { Remove-Item -LiteralPath "$status/$f" } }
$argList = ($full | ForEach-Object { "'$_'" }) -join ', '
$expr = @"
import sys, traceback
sys.argv += ['--', $argList]
try:
    exec(compile(open('$scriptPath', encoding='utf-8').read(), '$scriptPath', 'exec'), {'__name__': '__main__'})
    open('$status/done.txt', 'w').write('ok')
except Exception:
    open('$status/error.txt', 'w').write(traceback.format_exc())
"@
& $blender --background --factory-startup --python-expr $expr | Out-Null
for ($i = 0; $i -lt 600 -and -not ((Test-Path "$status/done.txt") -or (Test-Path "$status/error.txt")); $i++) { Start-Sleep 1 }
if (Test-Path "$status/error.txt") { Get-Content "$status/error.txt"; exit 1 }
if (-not (Test-Path "$status/done.txt")) { 'Blender did not finish within 10 minutes'; exit 1 }
'done'
