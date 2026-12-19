# 本体に設定（Wi-Fi・Telegram・Claude・Tailscale・OpenAI・Hugging Face）を書く。値はここで本人が打つ（画面にもログにも出さない）。
#   pwsh -File firmware/agent/provision.ps1 -Port COM9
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

# Space のページの URL（https://huggingface.co/spaces/<ユーザー名>/<Space名>）か「<ユーザー名>/<Space名>」を、
# Space が直接答える URL（https://<ユーザー名>-<Space名>.hf.space/stt。曲のほうは /music）にする。非公開の Space は「Embed this Space」が出ず、
# この URL を画面で見られないので。名前は小文字にし、_ と . は - にする（Hugging Face の決まり）。
# すでに .hf.space の URL なら、/stt（/music）が無ければ足す。どれでもなければそのまま
function ConvertTo-SpaceUrl([string]$v, [string]$call = 'stt') {
    $v = $v.Trim()
    if (-not $v) { return $v }
    if ($v -match '^(?:https?://)?(?:www\.)?huggingface\.co/spaces/([^/?#\s]+)/([^/?#\s]+)' -or $v -match '^([A-Za-z0-9][\w.-]*)/([A-Za-z0-9][\w.-]*)$') {
        $sub = ("$($Matches[1])-$($Matches[2])").ToLower() -replace '[_.]', '-'
        return "https://$sub.hf.space/$call"
    }
    if ($v -match '^https://[^/]+\.hf\.space(/.*)?$') {
        $path = $Matches[1]
        if (-not $path -or $path -eq '/') { return ($v.TrimEnd('/') + "/$call") }
    }
    return $v
}

$items = [ordered]@{}
$items["wifi_ssid"] = Read-Plain "Wi-Fi の名前（SSID）"
$items["wifi_pass"] = Read-Plain "Wi-Fi のパスワード" -Secret
$items["tg_token"] = Read-Plain "Telegram のボットのトークン" -Secret
$items["tg_chat"] = Read-Plain "Telegram の chat ID"
$items["llm_key"] = Read-Plain "Claude の API キー" -Secret
$items["ts_key"] = Read-Plain "Tailscale の auth key" -Secret
$items["oai_key"] = Read-Plain "OpenAI の API キー（Realtime の声の会話）" -Secret
$items["stt_key"] = Read-Plain "Hugging Face のトークン（クラウドの文字起こし。その Space を読むだけのもの）" -Secret
$items["stt_url"] = ConvertTo-SpaceUrl (Read-Plain "クラウドの文字起こしの Space（ページの URL か「ユーザー名/Space名」）" -Secret)
$items["music_key"] = Read-Plain "Hugging Face のトークン（曲を作る Space 用。文字起こしと同じトークンを使うなら空のまま）" -Secret
$items["music_url"] = ConvertTo-SpaceUrl (Read-Plain "曲を作る Space（ページの URL か「ユーザー名/Space名」）" -Secret) "music"
$items["muse_sdk"] = Read-Plain "Muse の SDK トークン（ESP-Mosaico のペアリング用。gadgets.muse.ai/settings/sdk-tokens で作る）" -Secret

$lines = @()
foreach ($k in $items.Keys) { if ($items[$k]) { $lines += "cfg $k $($items[$k])" } }
if ($lines.Count -eq 0) { Write-Host "変える項目がない"; exit 0 }

# 値はコマンドラインに載せず、標準入力で Python に渡す
$py = @'
import sys, time, serial
port = sys.argv[1]
lines = [l for l in sys.stdin.read().splitlines() if l]
s = serial.Serial(port, 115200, timeout=5)
time.sleep(1.0)   # 開いてすぐ送ると、ESP-Mosaico の USB の CDC は最初の行を落とすことがある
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
# 再起動して設定を読み直す。ESP-Mosaico（USB の CDC。303A:0020）は、esptool の reset ではダウンロードモードに入ったまま止まるので、
# シリアルの reboot で。ほかの板は esptool で（reboot を知らない前のファームでも再起動するように）
from serial.tools import list_ports
mosaico = any(q.device == port and q.vid == 0x303A and q.pid == 0x0020 for q in list_ports.comports())
if mosaico:
    s.write(b"reboot\n")
    s.flush()
    time.sleep(0.5)
s.close()
sys.exit(3 if mosaico else 0)
'@
($lines -join "`n") | python -c $py $Port
if ($LASTEXITCODE -ne 3) { python -m esptool --port $Port run *> $null }
Write-Host "再起動した"
