"""Copy annotated Vita captures from the paired console or index a local copy."""
import argparse
from contextlib import closing
from hashlib import sha256
from html import escape
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import time
import zlib

from bench_race import reserve_device
from bench_full_races import CASES
from deploy import ROOT, query

IDENTIFIER = re.compile(r'[0-9]{8}-[0-9]{6}-[0-9]{6}-[0-9]{1,2}')
FILES = {'report.json': 32768, 'capture.png': 1700000}
SURFACE = {'frontend': 'Menu', 'world': 'Track', 'video': 'Video'}


def validate(name, body, png):
    """Check the two files refer to this capture before publishing a folder."""
    data = json.loads(body.decode('utf-8'))
    if (not isinstance(data, dict) or data.get('id') != name or data.get('schema') != 1 or
            data.get('image') != 'capture.png' or not isinstance(data.get('surface'), str) or
            data.get('surface') not in SURFACE or
            (data.get('width'), data.get('height')) != (960, 544) or
            (('x' in data or 'y' in data) and
             any(type(data.get(k)) is not int or not 0 <= data[k] < limit
                 for k, limit in [('x', 960), ('y', 544)])) or
            any(not isinstance(data.get(k), str) for k in ('description', 'reproduction'))):
        raise ValueError('Invalid report metadata')
    if not png.startswith(b'\x89PNG\r\n\x1a\n'):
        raise ValueError('Not a PNG')
    # The Vita writer emits an RGB header, the UTF-8 record, and stored zlib blocks.
    pos, chunks, pixels = 8, [], bytearray()
    while pos + 12 <= len(png):
        length, kind = struct.unpack_from('>I4s', png, pos)
        end = pos + length + 8
        part = png[pos+8:end]
        if end + 4 > len(png) or zlib.crc32(kind + part) != int.from_bytes(png[end:end+4], 'big'):
            raise ValueError('PNG chunk damaged')
        if kind == b'IHDR' and part != struct.pack('>IIBBBBB', 960, 544, 8, 2, 0, 0, 0):
            raise ValueError('Wrong frame format')
        if kind == b'iTXt' and part != b'Description' + bytes(5) + body:
            raise ValueError('PNG and JSON do not match')
        if kind == b'IDAT':
            pixels.extend(part)
        chunks.append(kind)
        pos = end + 4
    if (pos != len(png) or chunks[:2] != [b'IHDR', b'iTXt'] or
            chunks[-1:] != [b'IEND'] or set(chunks[2:-1]) != {b'IDAT'}):
        raise ValueError('Incomplete PNG')
    decoder = zlib.decompressobj()
    raw = decoder.decompress(pixels, 544*2881+1)
    if not decoder.eof or decoder.unused_data or len(raw) != 544*2881 or any(raw[::2881]):
        raise ValueError('Invalid frame payload')
    return data


def entries(client, api, path, *, optional=False):
    offset = 0
    while True:
        for attempt in range(5):
            try:
                reply = client.request(f'FILE_LIST {api.remote_path(path)} {offset}')
                break
            except (OSError, api.BridgeError):
                if attempt == 4:
                    raise
                time.sleep(1)
        if optional and offset == 0 and reply.get('code') == -2147418110:
            return
        page = api.checked(reply)
        if page['read_rc'] < 0:
            raise OSError(f'Cannot list {path}')
        yield from page['entries']
        following = page['next_offset']
        if following is None:
            return
        if type(following) is not int or not offset < following <= 4096:
            raise ValueError('Unexpected directory offset')
        offset = following


def download(client, api, path, size, digest):
    remote = api.remote_path(path)
    data = bytearray()
    for attempt in range(8):
        try:
            commands = (f'FILE_READ {remote} {off} {min(4096, size-off)}'
                        for off in range(len(data), size, 4096))
            with closing(client.request_series(commands)) as replies:
                for response in replies:
                    chunk = api.checked(response)
                    block = bytes.fromhex(chunk['data_hex'])
                    if chunk['offset'] != len(data) or len(block) != min(4096, size-len(data)):
                        raise ValueError('Invalid file block')
                    data.extend(block)
            break
        except (OSError, api.BridgeError):
            if attempt == 7:
                raise
            time.sleep(1)
    if len(data) != size or sha256(data).hexdigest() != digest:
        raise ValueError('SHA-256 mismatch: ' + path)
    return bytes(data)


def fetch(client, api, remote, output, selected):
    ids = {e['name'] for e in entries(client, api, remote, optional=True)
           if e['directory'] and IDENTIFIER.fullmatch(e['name'])}
    if selected:
        if selected not in ids:
            raise ValueError(f'Report {selected} not found')
        ids = {selected}
    for name in sorted(ids, reverse=True):
        path, target = remote + '/' + name, output / name
        local = target.exists()
        print('Checking' if local else 'Fetching', name, flush=True)
        sizes = {e['name']: e['size'] for e in entries(client, api, path) if not e['directory']}
        files = {}
        for filename, limit in FILES.items():
            if not 0 < sizes.get(filename, 0) <= limit:
                raise ValueError(f'{name}: missing or invalid {filename}')
            src = path + '/' + filename
            digest = api.checked(query(client, 'FILE_HASH ' + api.remote_path(src)))['sha256']
            if local:
                if sha256((target / filename).read_bytes()).hexdigest() != digest:
                    raise ValueError(f'Local file differs, refusing overwrite: {target / filename}')
            else:
                files[filename] = download(client, api, src, sizes[filename], digest)
        if not local:
            validate(name, files['report.json'], files['capture.png'])
            with tempfile.TemporaryDirectory(dir=output) as tmp:
                stage = Path(tmp) / name
                stage.mkdir()
                for filename, data in files.items():
                    (stage / filename).write_bytes(data)
                stage.rename(target)


def audio_detail(data):
    windows = data.get('audio_windows')
    if not isinstance(windows, list) or not windows or len(windows) > 5:
        return ''
    fields = ('blocks', 'gap_us', 'late', 'silent', 'repeated', 'stop_while_starting')
    if any(not isinstance(w, dict) or
           any(type(w.get(k)) is not int or not 0 <= w[k] <= 0xffffffff for k in fields)
           for w in windows):
        return ''
    def total(key):
        return sum(w[key] for w in windows)
    seconds = total('blocks') / 150
    gap = max(w['gap_us'] for w in windows) / 1000
    detail = ''
    # The preview carries mixer counters only. Stream stats are published
    # at completed periods and may accumulate over a modal interruption.
    extra = ('stream_reads', 'stream_repeated', 'stream_overruns', 'stream_wait_frames', 'paused')
    complete = [w for w in windows if w['blocks'] == 750]
    if complete and all(type(w.get(k)) is int and 0 <= w[k] <= 0xffffffff
                        for w in complete for k in extra):
        def count(key):
            return sum(w[key] for w in complete)
        detail = (f'<h3>Music · Complete samples {len(complete)}</h3>'
                  f'<p>Repeated reads {count("stream_repeated")} of {count("stream_reads")}<br>'
                  f'Overruns {count("stream_overruns")} · Buffer wait {count("stream_wait_frames")/44.1:.2f} ms<br>'
                  f'Debug pause {count("paused")/150:.2f} s</p>')
    return (f'<h3>Audio · Last {seconds:.1f} s before capture</h3>'
            f'<p>Longest gap {gap:.2f} ms · Gaps over 10 ms {total("late")}<br>'
            f'Silent blocks {total("silent")} · Repeated blocks {total("repeated")}<br>'
            f'Stops during channel startup {total("stop_while_starting")}</p>' + detail)


def card(name, data):
    date, clock = name.split('-')[:2]
    stamp = f'{date[6:]}.{date[4:6]}.{date[:4]} · {clock[:2]}:{clock[2:4]}:{clock[4:]}'
    marker = ''
    detail = [SURFACE[data['surface']]]
    slot = data.get('track_slot')
    if type(slot) is int:
        detail.extend((CASES.get(slot, (f'Track {slot}',))[0],
                       'Night' if data.get('night_raw') else 'Day',
                       'Precipitation' if data.get('weather_raw') else 'Dry',
                       'Camera ' + str(data.get('camera_mode', '—'))))
        # Older reports stored the lap count under mode_raw.
        laps = data.get('laps', data.get('mode_raw'))
        if type(laps) is int and laps > 0:
            detail.append(f'Laps {laps}')
        if data.get('mirror_raw'):
            detail.append('Mirror')
        if data.get('reverse_raw'):
            detail.append('Reverse')
    detail.append('Frame ' + str(data.get('game_frame', '—')))
    if 'x' in data:
        x, y = data['x'], data['y']
        detail.append(f'X {x}  Y {y}')
        marker = f'<span style="left:{(x+.5)/9.6:.5f}%;top:{(y+.5)/5.44:.5f}%"></span>'
    steps = escape(data['reproduction'])
    extra = '<h3>Steps to reproduce</h3><p>' + steps + '</p>' if steps else ''
    return f"""<article id="{name}">
<a class="screen" href="{name}/capture.png" title="Open original frame">
<img src="{name}/capture.png" alt="Screenshot {stamp}" width="960" height="544" loading="lazy">
{marker}</a>
<section><small>{stamp}</small><h2>{escape(' · '.join(detail))}</h2>
<p>{escape(data['description'] or 'No description')}</p>{extra}{audio_detail(data)}
<nav><a href="{name}/capture.png">Original PNG</a> <a href="{name}/report.json">Report JSON</a></nav>
</section></article>"""


PAGE = """<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>PS Vita · Graphics reports</title>
<style>
*{box-sizing:border-box}body{color:#eef4fa;background:#111820;margin:auto;max-width:1470px;
padding:clamp(14px,3vw,44px);font:17px/1.5 system-ui,sans-serif}
h1{font-size:clamp(25px,3vw,38px);margin:0 0 12px}small,label{color:#b7c8d8}
article{display:grid;grid-template-columns:minmax(0,960px) minmax(275px,1fr);
border-radius:12px;overflow:hidden;background:#202c38;margin:24px 0;align-items:center}
.screen{position:relative;overflow:hidden}img{display:block;width:100%;height:auto}
span{position:absolute;transform:translate(-50%,-50%);border:3px solid #ffae39;
width:29px;height:29px;border-radius:50%;box-shadow:0 0 2px 1px #000,inset 0 0 2px #000}
input{accent-color:#ffae39}input:not(:checked)~main span{display:none}
section{padding:22px;overflow-wrap:anywhere}h2{font-size:18px;line-height:1.5}
h3{font-size:15px;color:#b7c8d8;margin-bottom:4px}p{white-space:pre-wrap;margin:0 0 18px}
a{color:#8cdbff}nav{display:flex;flex-wrap:wrap;gap:14px;font-size:15px}
@media(max-width:900px){article{grid-template-columns:1fr}}
</style><body><h1>PS Vita · Graphics reports</h1>
<input type="checkbox" id="points" checked> <label for="points">Show touch points</label><main>
"""


def is_legacy_gallery(content):
    """Recognize the exact pre-English UTF-8 header before replacing an old gallery."""
    return sha256(content[:179]).hexdigest() == '1c0c69fd34053c29d0121b7a778207b90b366b4f98d6ad4cf2054fd9059348a7'


def gallery(output):
    cards = []
    for folder in sorted(output.iterdir(), reverse=True):
        if not folder.is_dir() or not IDENTIFIER.fullmatch(folder.name):
            continue
        data = validate(folder.name, (folder/'report.json').read_bytes(), (folder/'capture.png').read_bytes())
        cards.append(card(folder.name, data))
    page = output / 'index.html'
    if page.exists():
        existing = page.read_bytes()
        header = PAGE.split('<style>')[0].encode()
        if not existing.startswith(header) and not is_legacy_gallery(existing):
            raise ValueError(f'Refusing to overwrite unrelated file: {page}')
    content = '\n'.join(cards) or '<p>No reports saved yet.</p>'
    template = PAGE
    if not any('<span style=' in entry for entry in cards):
        template = PAGE[:PAGE.index('<input type="checkbox"')] + '<main>\n'
    page.write_bytes((template + content + '</main></body></html>').encode('utf-8'))
    print(f'{len(cards)} reports: {page.resolve()}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--host', help='IP address of the paired Vita')
    mode.add_argument('--offline', action='store_true', help='rebuild the local gallery only')
    parser.add_argument('--bridge', type=Path, default=ROOT.parent/'vita-agent-bridge')
    parser.add_argument('--output', type=Path, help='local report collection')
    parser.add_argument('--id', help='pull just this report')
    parser.add_argument('--test', action='store_true', help='read the separate self-test directory')
    args = parser.parse_args()
    if args.id and (args.offline or not IDENTIFIER.fullmatch(args.id)):
        parser.error('--id requires a valid report ID and --host')
    subdir = 'report-test' if args.test else 'reports'
    output = args.output or ROOT/'build/vita'/subdir
    output.mkdir(parents=True, exist_ok=True)
    if args.host:
        sys.path.insert(0, str(args.bridge/'pc'))
        import vita_bridge as api
        client = api.Client(args.host, api.load_key(args.bridge/'pairing/pc-key.txt'), timeout=8)
        with reserve_device(args.host):
            fetch(client, api, 'ux0:data/nfs4hs/' + subdir, output, args.id)
    gallery(output)


if __name__ == '__main__':
    main()
