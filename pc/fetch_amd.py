"""Fetch the pinned AMD FSR SDK 2.4.0 headers and signed x64 D3D12 redistributables."""

from hashlib import sha256
from pathlib import Path
from shutil import copyfileobj
from tempfile import NamedTemporaryFile
from time import sleep
from urllib.request import urlopen


DEST = Path(__file__).resolve().parents[1] / "build/pc-upscalers/amd"
BASE = ("https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/"
        "7539ae8b6568ad29ed78a753404351daf3b5cca7/")
FILES = {
    "3rdpartynotice.md": "3b69b1a1011622557a81b55a9a211dd797d01b8160924a5ec51b4c3432d33a4f",
    "api/include/dx12/ffx_api_dx12.h": "c9afbc3c4c673723e9e5369a666f0ff54560543b5a93537f8ff453bf1c3bf530",
    "api/include/ffx_api.h": "4d9dcf243ef5efbf03340a02f16b51a22053243a22e8a9a0b3ce91c26982b4bf",
    "api/include/ffx_api_types.h": "53f07c113a9ba493f297656e4481b6539aed0afc9f3cc8da682aa477d270c46c",
    "api/include/ffx_api_loader.h": "18d1901dbbc881e8131b91c65ad44bb3b4a1de6c31435d5b75236f16727ba80e",
    "upscalers/include/ffx_upscale.h": "13091e7fe5fd9c82b1fb7c044b9f08f664d9653f599d2ea500738709236fca4d",
    "docs/license.md": "32357259b965d6a8001e9e508ba60eda6034027c5923a7d226ffbaff813c2bfb",
    "signedbin/amd_fidelityfx_loader_dx12.dll": "e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb",
    "signedbin/amd_fidelityfx_upscaler_dx12.dll": "aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace",
}


def digest(path):
    value = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def fetch(name, expected):
    dest = DEST / name
    if dest.is_file() and digest(dest) == expected:
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    url = BASE + (name if name == "3rdpartynotice.md" else "Kits/FidelityFX/" + name)
    print(f"Fetching AMD FSR SDK 2.4.0 {name}", flush=True)
    for attempt in range(3):
        with NamedTemporaryFile(dir=dest.parent, delete=False) as tmp:
            path = Path(tmp.name)
            try:
                with urlopen(url, timeout=60) as stream:
                    copyfileobj(stream, tmp)
                tmp.close()
                if digest(path) != expected:
                    raise ValueError(f"Unexpected SHA-256 for {name}")
                path.replace(dest)
                return
            except OSError:
                if attempt == 2:
                    raise
                sleep(1 << attempt)
            finally:
                tmp.close()
                path.unlink(missing_ok=True)


if __name__ == "__main__":
    for filename, expected_hash in FILES.items():
        fetch(filename, expected_hash)
