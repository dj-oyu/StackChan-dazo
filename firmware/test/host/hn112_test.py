"""HN112 の取得とキャッシュの検査。外部通信は行わない。"""
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "agent"))
import prepare_hn112 as hn

with tempfile.TemporaryDirectory() as tmp, patch("urllib.request.urlopen") as fetch:
    target = Path(tmp)
    fetch.return_value.__enter__.return_value.read.return_value = b"HN18broken"
    try:
        hn.prepare(None, target)
    except SystemExit as err:
        assert "重み" in str(err)
    else:
        raise AssertionError("不正な重みを受理した")
    fetch.assert_called_once()
    assert not list(target.iterdir())
    cached = target / "hn112.bin"
    cached.write_bytes(b"broken")
    try:
        hn.prepare(None, target)
    except SystemExit as err:
        assert "重み" in str(err)
    else:
        raise AssertionError("不正なキャッシュを受理した")
    fetch.assert_called_once()
    assert cached.read_bytes() == b"broken"
