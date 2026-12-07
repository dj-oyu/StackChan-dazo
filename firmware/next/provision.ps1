# 本体に設定（Wi-Fi・Telegram・Claude・Tailscale・OpenAI）を書く。値はここで本人が打つ（画面にもログにも出さない）。
#   pwsh -File firmware/next/provision.ps1 -Port COM9
# 空のまま Enter を押した項目は変えない。Wi-Fi は、元のファームで設定してあればそれを使うので省いてよい。
# 書いたあと本体を再起動すると効く（このスクリプトの最後に再起動する）。
param([Parameter(Mandatory)][string]$Port)
$ErrorActionPreference = "Stop"
. C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1 *> $null

function Read-Plain([string]$prompt, [switch]$Secret) {
    while ($true) {
        if ($Secret) {
            $s = Read-Host $prompt -AsSecureString
            $v = [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR($s))
        } else { $v = Read-Host $prompt }
        if ($v -notmatch '[\x00-\x1f\x7f]') { return $v }
        Write-Host "見えない文字が入った（Ctrl+V では貼り付けられないことがある）。右クリックで貼り付けて、もう一度入れる"
    }
}

$items = [ordered]@{}
$items["wifi_ssid"] = Read-Plain "Wi-Fi の名前（SSID）"
$items["wifi_pass"] = Read-Plain "Wi-Fi のパスワード" -Secret
$items["tg_token"] = Read-Plain "Telegram のボットのトークン" -Secret
$items["tg_chat"] = Read-Plain "Telegram の chat ID"
$items["llm_key"] = Read-Plain "Claude の API キー" -Secret
$items["ts_key"] = Read-Plain "Tailscale の auth key" -Secret
$items["oai_key"] = Read-Plain "OpenAI の API キー（Realtime の声の会話）" -Secret

$lines = @()
foreach ($k in $items.Keys) { if ($items[$k]) { $lines += "cfg $k $($items[$k])" } }
if ($lines.Count -eq 0) { Write-Host "変える項目がない"; exit 0 }

# 値はコマンドラインに載せず、標準入力で Python に渡す
$py = @'
import sys, time, serial
port = sys.argv[1]
lines = [l for l in sys.stdin.read().splitlines() if l]
s = serial.Serial(port, 115200, timeout=5)
time.sleep(0.5)
s.reset_input_buffer()
for l in lines:
    key = l.split(" ")[1]
    s.write((l + "\n").encode())
    ok = False
    end = time.time() + 5
    while time.time() < end:
        r = s.readline().decode(errors="replace")
        if '"cfg"' in r:
            ok = '"ok"' in r
            break
    print(f"{key}: {'書いた' if ok else '失敗'}")
s.close()
'@
($lines -join "`n") | python -c $py $Port
python -m esptool --port $Port run *> $null   # 再起動して設定を読み直す
Write-Host "再起動した。ログは: idf.py -p $Port monitor"
