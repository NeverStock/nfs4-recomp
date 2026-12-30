"""Offline tests for the paired Vita report downloader and the local gallery."""
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'vita/media'))
import fetch_reports as reports

ID = '20261225-161705-456123-0'
ROOT = 'ux0:data/nfs4hs/reports'


def fixture(x=0, y=543):
    body = json.dumps(dict(id=ID, schema=1, width=960, height=544,
                           **({} if x is None else dict(x=x, y=y)),
                           description='Road <script> & shadow 🏁', reproduction='Rear\nview',
                           surface='world', track_slot=7, image='capture.png'),
                      ensure_ascii=False).encode()

    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag+data))
    png = (b'\x89PNG\r\n\x1a\n' +
           chunk(b'IHDR', struct.pack('>IIBBBBB', 960, 544, 8, 2, 0, 0, 0)) +
           chunk(b'iTXt', b'Description' + bytes(5) + body) +
           chunk(b'IDAT', zlib.compress(bytes(544*2881), 0)) + chunk(b'IEND', b''))
    return body, png


class Device:
    """Emulate read-only bridge commands and drop one response mid-transfer."""
    BridgeError = ConnectionError
    remote_path = staticmethod(str)

    def __init__(self):
        body, png = fixture()
        self.files = {'report.json': body, 'capture.png': png}
        self.offsets = []
        self.interrupted = False

    @staticmethod
    def checked(reply):
        return reply

    def request(self, command):
        op, path, *offset = command.split()
        if op == 'FILE_LIST':
            page = dict(read_rc=0, next_offset=None)
            if path == ROOT:
                if offset == ['0']:
                    page['entries'] = [dict(name='../trash', directory=True),
                                       dict(name=ID+'.part', directory=True)]
                    page['next_offset'] = 2
                elif offset == ['2']:
                    page['entries'] = [dict(name=ID, directory=True)]
                else:
                    raise AssertionError(command)
            elif path == ROOT+'/'+ID:
                page['entries'] = [dict(name=k, directory=False, size=len(v))
                                   for k,v in self.files.items()]
            else:
                raise AssertionError(path)
            return page
        if op == 'FILE_HASH':
            return {'sha256': sha256(self.files[Path(path).name]).hexdigest()}
        raise AssertionError(command)

    def request_series(self, commands):
        for line in commands:
            op, path, off, length = line.split()
            if op != 'FILE_READ':
                raise AssertionError(op)
            at = int(off)
            self.offsets.append(at)
            if at == 4096 and not self.interrupted:
                self.interrupted = True
                raise OSError('test read failure')
            yield dict(offset=at, data_hex=self.files[Path(path).name][at:at+int(length)].hex())


class Reports(unittest.TestCase):
    def test_mirror_and_reverse_are_independent(self):
        data = json.loads(fixture()[0])
        self.assertNotIn('Mirror', reports.card(ID, data))
        for mirror in (0, 1):
            for reverse in (0, 1):
                data.update(mirror_raw=mirror, reverse_raw=reverse)
                card = reports.card(ID, data)
                self.assertEqual('Mirror' in card, bool(mirror))
                self.assertEqual('Reverse' in card, bool(reverse))

    def test_lap_count_in_old_and_new_reports(self):
        data = json.loads(fixture()[0])
        data['mode_raw'] = 1
        self.assertIn('Laps 1', reports.card(ID, data))
        data.update(mode_raw=0, laps=2, reverse_raw=1)
        card = reports.card(ID, data)
        self.assertIn('Laps 2', card)
        self.assertIn('Reverse', card)

    def test_audio_history(self):
        data = json.loads(fixture()[0])
        self.assertEqual(reports.audio_detail(data), '')
        latest = dict(blocks=15, gap_us=10041, late=1, silent=0, repeated=2, stop_while_starting=3)
        data['audio_windows'] = [dict(latest, blocks=750, gap_us=9000, repeated=1), latest]
        html = reports.card(ID, data)
        self.assertIn('Audio · Last 5.1 s', html)
        self.assertIn('10.04 ms', html)
        self.assertIn('Repeated blocks 3', html)
        latest['late'] = '<script>'
        self.assertEqual(reports.audio_detail(data), '')

    def test_music_history(self):
        complete = dict(blocks=750, gap_us=7781, late=0, silent=0, repeated=0,
                        stop_while_starting=0, stream_reads=500, stream_repeated=4,
                        stream_overruns=1, stream_wait_frames=441, paused=150)
        data = {'audio_windows': [complete, dict(complete, blocks=30)]}
        html = reports.audio_detail(data)
        self.assertIn('Repeated reads 4 of 500', html)
        self.assertIn('Buffer wait 10.00 ms', html)
        self.assertIn('Debug pause 1.00 s', html)
        complete['stream_reads'] = '<script>'
        self.assertNotIn('Repeated reads', reports.audio_detail(data))

    def test_button_capture(self):
        data = reports.validate(ID, *fixture(None))
        self.assertNotIn('x', data)
        self.assertNotIn('<span ', reports.card(ID, data))
        old = reports.validate(ID, *fixture())
        self.assertIn('<span ', reports.card(ID, old))

    def test_frame(self):
        body, png = fixture()
        self.assertEqual(reports.validate(ID, body, png)['y'], 543)
        for bad in (png[:-1], png[:-25]+b'\xff'+png[-24:], b'', b'other'):
            with self.assertRaises(ValueError):
                reports.validate(ID, body, bad)
        with self.assertRaises(ValueError):
            reports.validate(ID, body+b'\n', png)
        with self.assertRaises(ValueError):
            reports.validate(ID, *fixture(960, 12))

    def test_gallery_preserves_unrelated_index(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp)
            index = output / 'index.html'
            original = b'<!doctype html><title>My gallery</title>'
            index.write_bytes(original)
            with self.assertRaises(ValueError):
                reports.gallery(output)
            self.assertEqual(index.read_bytes(), original)

    def test_gallery_refreshes_recognized_legacy_page(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp)
            index = output / 'index.html'
            old = b'<!doctype html><title>Previous gallery</title>'
            index.write_bytes(old)
            with patch.object(reports, 'is_legacy_gallery', return_value=True) as recognize:
                reports.gallery(output)
            recognize.assert_called_once_with(old)
            self.assertIn('lang="en"', index.read_text(encoding='utf-8'))

    @patch('fetch_reports.time.sleep')
    def test_transfer_and_gallery(self, sleep):
        device = Device()
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp)
            def copy():
                reports.fetch(device, device, ROOT, output, None)
            copy()
            self.assertEqual(device.offsets[:4], [0, 0, 4096, 4096])
            self.assertEqual(list(output.iterdir()), [output / ID])
            device.offsets.clear()
            copy()
            self.assertEqual(device.offsets, [])
            reports.gallery(output)
            reports.gallery(output)
            page = (output/'index.html').read_text(encoding='utf-8')
            self.assertIn('Road &lt;script&gt; &amp; shadow 🏁', page)
            self.assertIn('Durham Road', page)
            self.assertIn('lang="en"', page)
            self.assertIn('Steps to reproduce', page)
            self.assertIn('Show touch points', page)
            self.assertFalse(reports.is_legacy_gallery(page.encode()))
            self.assertNotIn('<script>', page)
            path = output/ID/'report.json'
            path.write_bytes(b'edited locally')
            with self.assertRaises(ValueError):
                copy()
            self.assertEqual(path.read_bytes(), b'edited locally')

    @patch('fetch_reports.time.sleep')
    def test_wrong_hash_leaves_no_report(self, sleep):
        device = Device()
        with tempfile.TemporaryDirectory() as tmp:
            with patch('fetch_reports.query', return_value={'sha256': '0'*64}):
                with self.assertRaises(ValueError):
                    reports.fetch(device, device, ROOT, Path(tmp), ID)
            self.assertFalse(list(Path(tmp).iterdir()))


if __name__ == '__main__':
    unittest.main()
