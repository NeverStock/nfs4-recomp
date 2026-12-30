import unittest
from check_vita_audio_timing import analyze


def period(n, mix=True):
    priority = 159 if 7 <= n <= 12 or n >= 19 else 160
    status = (f'Audio period {n} priority {priority} blocks 750 us 5000000 maxGap 7855 '
              'maxMix 5300 late 0 overruns 0 empty 750 errors 0 rc 320\n')
    events = (f'Audio mix {n} silent 2 repeated 1 starts 8 stops 3 '
              'restarts 1 stopWhileStarting 0\n')
    return events + status if mix else status


class Timing(unittest.TestCase):
    def test_schedule(self):
        for mix in (True, False):
            report = analyze(''.join(period(i, mix) for i in range(1, 27)), compare=True)
            self.assertEqual(report['normal']['blocks'], 9000)
            self.assertEqual(report['raised']['blocks'], 9000)
            self.assertEqual(report['after_comparison']['elapsed_us'], 10000000)
            self.assertEqual(report['all']['difference_us'], 0)
            self.assertEqual(report['all'].get('silent'), 52 if mix else None)

    def test_reject_incomplete_or_invalid_logs(self):
        for bad in ['', period(2), period(1) * 2, period(1) + period(2, False),
                    period(1).replace('mix 1', 'mix 8'), period(1).replace('repeated 1', 'repeated 750'),
                    period(1).replace('starts 8', 'starts 0'), period(1).replace('rc 320', 'rc -1'),
                    period(1).replace('errors 0', 'errors 1'), period(1).replace('blocks 750', 'blocks 1')]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                analyze(bad)

    def test_stream(self):
        stream = ('SPU stream 1 uploads 64 early 5 queued 6 protected 260 reads 7876 '
                  'repeated 0 overruns 0 effects 108976 invalid 0 clipped 1\n')
        stats = analyze(stream + period(1))['all']
        self.assertEqual(stats['stream_protected'], 260)
        self.assertEqual(stats['stream_repeated'], 0)
        self.assertEqual(stats['repeated'], 1)
        for bad in [stream + period(1) + period(2), stream.replace('early 5', 'early 65') + period(1),
                    stream.replace('reads 7876', 'reads 259') + period(1),
                    stream.replace('stream 1', 'stream 2') + period(1)]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                analyze(bad)

    def test_reject_no_switch(self):
        with self.assertRaises(ValueError):
            analyze(''.join(period(i) for i in range(1, 25)).replace('159', '160'), compare=True)
        with self.assertRaises(ValueError):
            analyze(period(1), compare=True)


if __name__ == '__main__':
    unittest.main()
