"""Fetch NVIDIA Streamline, its DLSS Super Resolution plug-in and production runtime."""

from hashlib import sha256
from pathlib import Path
from shutil import copyfileobj
from tempfile import NamedTemporaryFile
from time import sleep
from urllib.request import urlopen
from zipfile import ZipFile


DEST = Path(__file__).resolve().parents[1] / "build/pc-upscalers/nvidia"
ARCHIVE = DEST / "sdk.zip"
URL = ("https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/"
       "streamline-sdk-v2.14.16.zip")
DIGEST = "32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b"
RUNTIME = ("sl.interposer.dll", "sl.common.dll", "sl.dlss.dll",
           "nvngx_dlss.dll", "nvngx_dlss.license.txt")


def digest(path):
    value = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def fetch():
    if ARCHIVE.is_file() and digest(ARCHIVE) == DIGEST:
        return
    DEST.mkdir(parents=True, exist_ok=True)
    print("Fetching NVIDIA Streamline 2.14.16 x64", flush=True)
    for attempt in range(3):
        with NamedTemporaryFile(dir=DEST, delete=False) as tmp:
            path = Path(tmp.name)
            try:
                with urlopen(URL, timeout=90) as response:
                    copyfileobj(response, tmp)
                tmp.close()
                if digest(path) != DIGEST:
                    raise ValueError("Unexpected SHA-256 for NVIDIA Streamline SDK")
                path.replace(ARCHIVE)
                return
            except OSError:
                if attempt == 2:
                    raise
                sleep(1 << attempt)
            finally:
                tmp.close()
                path.unlink(missing_ok=True)


def extract():
    with ZipFile(ARCHIVE) as sdk:
        files = {n: n for n in sdk.namelist() if n.startswith("include/sl") and n.endswith(".h")}
        files.update({f"bin/x64/{n}": f"bin/x64/{n}" for n in RUNTIME})
        files["license.txt"] = "bin/x64/streamline.license.txt"
        for name, relative in files.items():
            dest = DEST / relative
            data = sdk.read(name)
            if dest.is_file() and digest(dest) == sha256(data).hexdigest():
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)


if __name__ == "__main__":
    fetch()
    extract()
