"""Pinned VitaSDK HTTPS dependencies, confined to the local build directory."""
from hashlib import sha256
import os
import re
import tarfile
import urllib.request

from translate import ROOT, write

PACKAGES = {
    'curl-mbedtls': '58c0ffe0d94bd6933e004a025ecea180e3a42af9671ed9ef2229998e97a0f702',
    'mbedtls': '4a509e9b91e887e974cf58cf39541d121c0f7118d759732179881daa840c8031',
    'zlib': 'f39cea16c176f93dc744597113f093db0d48adf23dd25a14ee0d2ec47df17fa6',
    'zstd': 'b459390f8f6b6f5c7657d32d2681c82206b636133c4d277916e43270e0eec00b',
}
LICENSES = {
    'curl': ('curl/curl/curl-8_21_0/COPYING',
             '82f2f4427d6545ee5aaac4f0b80428da6cc8ba41c2cf5da3a03680ec327b9681'),
    'mbedtls': ('Mbed-TLS/mbedtls/mbedtls-3.6.5/LICENSE',
                '9b405ef4c89342f5eae1dd828882f931747f71001cfba7d114801039b52ad09b'),
    'zlib': ('madler/zlib/v1.3.2/LICENSE',
             'e32ff4e00d9d94930537635291da39e7e612703334bf6fde8c7f1686fe8a45a2'),
    'zstd': ('facebook/zstd/v1.5.7/LICENSE',
             '7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8'),
    'sdl2': ('libsdl-org/SDL/release-2.32.8/LICENSE.txt',
             '97f35b302b361680ec1e891e95d2d52097bb95abff361434916d99dc1305f127'),
}


def fetch(folder, name, url, digest):
    target = folder / name
    if target.is_file() and sha256(target.read_bytes()).hexdigest() == digest:
        return target
    with urllib.request.urlopen(url, timeout=45) as response:
        data = response.read(4 * 1024 * 1024)
    if sha256(data).hexdigest() != digest:
        raise ValueError(f'Unexpected {name} from {url}. Check the package and its pinned digest.')
    tmp = folder / (name + '.pending')
    tmp.write_bytes(data)
    os.replace(tmp, target)
    return target


def prepare(out):
    """Never merge downloaded files into a developer's SDK."""
    cache = out / 'deps'
    cache.mkdir(parents=True, exist_ok=True)
    prefix = cache / 'https'
    for name, digest in PACKAGES.items():
        archive = name + '.tar.xz'
        src = fetch(cache, archive, 'https://github.com/vitasdk/packages/releases/download/master/' + archive, digest)
        with tarfile.open(src, 'r:xz') as package:
            for member in package:
                if not member.isfile() or not re.fullmatch(r'(include/curl/[\w.-]+\.h|lib/lib\w+\.a)', member.name):
                    continue
                dest = prefix / member.name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(package.extractfile(member).read())
    ca = fetch(cache, 'cacert.pem', 'https://curl.se/ca/cacert-2026-12-03.pem',
               'e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12')
    certs = re.findall(r'-----BEGIN CERTIFICATE-----[\nA-Za-z0-9+/=]+-----END CERTIFICATE-----', ca.read_text('utf-8'))
    if not certs:
        raise ValueError('Invalid PEM data')
    text = '\n'.join(certs) + '\n'
    write(prefix / 'include/nfs4_roots.hpp', 'constexpr char roots[] = R"NFSCA(' + text + ')NFSCA";\n')
    notices = [ROOT / 'LICENSE', ROOT / 'shared/update/micro-ecc/LICENSE.txt']
    for name, (path, digest) in LICENSES.items():
        notices.append(fetch(cache, f'{name}.txt', 'https://raw.githubusercontent.com/' + path, digest))
    content = b'\n\n'.join(path.read_bytes() for path in notices)
    content += (b'\n\nMozilla CA certificate data, Mozilla Public License 2.0\n'
                b'https://mozilla.org/MPL/2.0/\nhttps://curl.se/ca/cacert-2026-12-03.pem\n')
    (prefix / 'NOTICE.txt').write_bytes(content)
    return prefix
