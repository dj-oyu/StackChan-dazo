"""HN112 の重みを Hugging Face または手元から読み、ファーム用に準備する。"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile
import urllib.request
from typing import Optional

URL = ("https://huggingface.co/dj-oyu/sanoTTS-jp-HN112/resolve/"
       "65fd09beb137883a70c069fe0e6a4a7f77a368ca/hn112.bin")
DOWNLOAD_SHA = "97a1c1d0d4f4e8adf41536967799274676558986046cf8e453f543fcdba52461"

AGENT = Path(__file__).resolve().parent
WEIGHTS = "16054d4fd0939d3df11c020a09127e0857f45148cde0abe07abe99ac38dc7a4b"
DECODER = "35782f2d613d7f346eb1301bdb27e6337ffd13ed52d87bcc62b8bc2aeed505be"


def prepare(model: Optional[Path], target: Path):
    cached = target / "hn112.bin"
    if model is not None or cached.exists():
        data = (model or cached).read_bytes()
    else:
        print("Hugging Face から HN112 を取得します")
        try:
            with urllib.request.urlopen(URL, timeout=60) as response:
                data = response.read(339440 + 1)
        except OSError as exc:
            raise SystemExit(f"HN112 の取得に失敗しました: {exc}") from exc
        if hashlib.sha256(data).hexdigest() != DOWNLOAD_SHA:
            raise SystemExit("取得した HN112 の重みが一致しません")
    if data[:4] == b"HN18":
        data = b"SAAN" + data[4:]
    if hashlib.sha256(data).hexdigest() != WEIGHTS:
        raise SystemExit("HN112 の重みが一致しません")
    base = AGENT / "sanotts/csrc/saanotts_stream.c"
    patch = AGENT.parent / "patches/hn112.patch"
    with tempfile.TemporaryDirectory() as tmp:
        stream = Path(tmp) / "hn_stream.c"
        stream.write_bytes(base.read_bytes().replace(b"\r\n", b"\n"))
        subprocess.run(["git", "apply", "--no-index", "-"], cwd=tmp, check=True,
                       input=patch.read_bytes().replace(b"\r\n", b"\n"))
        src = stream.read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(src).hexdigest() != DECODER:
        raise SystemExit("デコーダーが一致しません。sanotts の版とパッチを確認してください")
    targets = {"hn112.bin": data, "hn_stream.c": src}
    for name, content in targets.items():
        path = target / name
        if path.exists():
            old = path.read_bytes()
            if (old.replace(b"\r\n", b"\n") if name.endswith(".c") else old) != content:
                raise SystemExit(f"既存のファイルが異なります: {path}")
    target.mkdir(parents=True, exist_ok=True)
    for name, content in targets.items():
        if not (target / name).exists():
            with (target / name).open("xb") as f:
                f.write(content)
    print("HN112 OK", target)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", nargs="?", type=Path)
    prepare(parser.parse_args().model, AGENT / "voice_data/hn112")
