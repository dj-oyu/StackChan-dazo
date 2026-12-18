# 音声の部品（文字起こし・音声合成・ウェイクワード）のモデルと辞書を取ってきて、本体に書く。
#   pwsh -File firmware/agent/voice_data.ps1              # 取ってきて確かめるだけ（agent/voice_data/。Git に入れない）
#   pwsh -File firmware/agent/voice_data.ps1 -Port COM9   # 本体にも書く。先に flash.ps1 でファームを書いておく（区画はそのとき用意される）
# どれも配布元のライセンスのまま使う。sanoTTS-jp の重みは独自のモデルライセンス（出力の用途に制限がある。voice_data/dl/LICENSE-MODEL.md）。
# 取ったものは、ここに書いた SHA256 と合わなければ使わない。版を上げるときは、URL とハッシュを一緒に直す
param([string]$Port)
$ErrorActionPreference = "Continue"
$agent = $PSScriptRoot
$dl = "$agent\voice_data\dl"
$sanotts = "https://github.com/ayutaz/sanoTTS-jp/releases/download/v1.2.0"
$espsr = "https://raw.githubusercontent.com/espressif/esp-sr/11beb35c0c219e6cb7b9d1b291385ee7fb22ed61/model"
$files = @(   # 区画, ファイル, URL, SHA256
    @("stt", "ralomi_w16a16_stream100.espdl", "https://huggingface.co/ayousanz/ralomi/resolve/main/esp32s3/ralomi_w16a16_stream100.espdl", "80db75b2ed89e74948eeac0259919ea5a49cd684d5f14c7c94d5aee5a0c4323c"),
    @("tts_model", "saanotts-jp-v4-int8.bin", "$sanotts/saanotts-jp-v4-int8.bin", "a1eb6b0812e2ad2a228836088a3e34160cb66731492fb957a5891605db2fa1b6"),
    @("tts_dict", "k1-dict-135000-4mb.bin", "$sanotts/k1-dict-135000-4mb.bin", "5010ed9fd100914333cb1f3b973f0fb2a5c746f5c14841f42beb08f3fb0dbc2c"),
    @("", "LICENSE-MODEL.md", "$sanotts/LICENSE-MODEL.md", ""),
    @("", "kanalizer-dataset.jsonl", "https://huggingface.co/datasets/VOICEVOX/kanalizer-dataset/resolve/9920e8f5503e17a8b0647e0265e47923255df5dd/dataset/dataset.jsonl", "554dcec40d62afa1a482174c62ba503b1c9b875278f307d91afa4c1a4770dbeb"),
    @("", "wn9_histackchan_tts3\_MODEL_INFO_", "$espsr/wakenet_model/wn9_histackchan_tts3/_MODEL_INFO_", "96b2615dc51d471796fd5da91330c33733a8ff45ee465692cc630fddbda4572a"),
    @("", "wn9_histackchan_tts3\wn9_data", "$espsr/wakenet_model/wn9_histackchan_tts3/wn9_data", "dbba353b4b5cb923984de753012671aa122cd4373739173956d2071ba9618eb3"),
    @("", "wn9_histackchan_tts3\wn9_index", "$espsr/wakenet_model/wn9_histackchan_tts3/wn9_index", "5810ee84beac8e73b4080a7b765e09900627ff973f2654811dd6a8557f0769b4")
)
if (Test-Path "$agent/voice_data/hn112") {
    $files = @($files | Where-Object { $_[0] -ne "tts_model" })
    Write-Host "HN112 はファーム内にあるため tts_model 区画は更新しません"
}
New-Item -ItemType Directory -Force "$dl\wn9_histackchan_tts3" | Out-Null
foreach ($f in $files) {
    $path = "$dl\$($f[1])"
    if (-not (Test-Path $path)) { curl.exe -sSL --fail -o $path $f[2]; if ($LASTEXITCODE -ne 0) { Write-Host "取れなかった: $($f[2])"; exit 1 } }
    if ($f[3] -and (Get-FileHash $path -Algorithm SHA256).Hash -ne $f[3]) { Write-Host "SHA256 が違う（使わない）: $path"; exit 1 }
}

# WakeNet は esp-sr の形（srmodels.bin。esp-sr の model/pack_model.py と同じ並び）にまとめて、区画 "model" に書く
$models = "$agent\voice_data\wakenet"
New-Item -ItemType Directory -Force "$models\wn9_histackchan_tts3" | Out-Null
Copy-Item "$dl\wn9_histackchan_tts3\*" "$models\wn9_histackchan_tts3\" -Force
python -I "$agent\voice_data_pack.py" $models "$agent\voice_data\srmodels.bin"
if ($LASTEXITCODE -ne 0) { Write-Host "srmodels.bin を作れなかった"; exit 1 }

# 読み上げの辞書は詰め直して書く（レコードは 5 B の rec5、値プールは塊ごとの deflate。中身は変わらない）。
# 読むのは patches/sanotts.patch を当てた jdict.c（agent/components/tts_dict）
python -I "$agent\tts_dict_pack.py" "$dl\k1-dict-135000-4mb.bin" "$agent\voice_data\tts_dict.bin"
if ($LASTEXITCODE -ne 0) { Write-Host "読み上げの辞書を詰め直せなかった"; exit 1 }

# 英単語 → カタカナの読み。VOICEVOX の kanalizer-dataset（MIT）に、誤りを直して足りない語を足す表（en_kana_extra.tsv）を重ね、
# 256 語ずつ deflate する。読むのは agent/components/tts_dict/en_kana.c
python -I "$agent\en_kana_pack.py" "$agent\voice_data\en_kana.bin" "$dl\kanalizer-dataset.jsonl" "$agent\en_kana_extra.tsv"
if ($LASTEXITCODE -ne 0) { Write-Host "英単語の読みの辞書を作れなかった"; exit 1 }

$write = @($files | Where-Object { $_[0] -and $_[0] -ne "tts_dict" } | ForEach-Object { , @($_[0], "$dl\$($_[1])") }) +
    , @("tts_dict", "$agent\voice_data\tts_dict.bin") + , @("model", "$agent\voice_data\srmodels.bin") +
    , @("en_kana", "$agent\voice_data\en_kana.bin")
foreach ($w in $write) { "{0,-10} {1,10:N0} B  {2}" -f $w[0], (Get-Item $w[1]).Length, (Split-Path $w[1] -Leaf) }
if (-not $Port) { exit 0 }

. C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1 *> $null
# 書く場所は、本体のパーティション表から名前で探す（区画がないか小さければ、何も書かずに失敗する）
foreach ($w in $write) {
    python "$env:IDF_PATH\components\partition_table\parttool.py" --port $Port --baud 921600 write_partition --partition-name $w[0] --input $w[1]
    if ($LASTEXITCODE -ne 0) { Write-Host "書き込みが失敗した: $($w[0])"; exit 1 }
}
Write-Host "書いた"
