"""Regression tests for the three Vita frame trace layouts."""
import struct
import unittest

import frame_trace as trace


class FrameTraceTests(unittest.TestCase):
    def test_in_race_clocks(self):
        boot = 'Game clocks MHz: CPU 500 GPU 222 bus 222 crossbar 166\n'
        line = 'Race 5.006 s: 291 distinct native scenes, 291 presents, 189 GXM / 0 guest primitives\n'
        low = 'Race clocks MHz: CPU 333 GPU 166 bus 166 crossbar 111 scene 291\n'
        self.assertEqual(trace.race_clocks(boot+line), {})
        report = trace.race_clocks(boot+line+low)
        self.assertEqual(report['cpu_mhz'], 333)
        self.assertEqual(report['gpu_mhz'], 166)
        change = low.replace('333', '444').replace('291', '590')
        report = trace.race_clocks(boot+line+low+line+change)
        self.assertIsNone(report['cpu_mhz'])
        self.assertEqual([s['scene'] for s in report['clock_samples']], [291, 590])
        for bad in ('', low.replace('333', '-1'), low.replace('166', '0')):
            with self.assertRaises(ValueError):
                trace.race_clocks(boot+line+low+line+bad)

    def test_compatible_layouts(self):
        for width, expected in ((19, ()), (24, trace.STAGES), (27, trace.DETAILS)):
            with self.subTest(width=width):
                fmt = struct.Struct(f'<{width}I')
                data = fmt.pack(*([1]*width)) + fmt.pack(*range(2, width+2))
                journal = f'Frame trace rows 2 bytes {len(data)} fences 4 callbacks 2 errors 0'
                self.assertEqual(trace.trace_size(journal), len(data))
                a, b = trace.unpack(data, 2)
                row = trace.interval(a, b)
                self.assertEqual(tuple(k for k in row if k in trace.DETAILS), expected)
                self.assertEqual([row[k] for k in expected], list(range(20, width+1)))
                result = trace.summary([row])
                self.assertNotIn('steps', result['us'])
                self.assertNotIn('skid_quads', result['us'])
                self.assertEqual(result['ticks'], row.get('steps'))
                self.assertEqual(result['skid_quads'], row.get('skid_quads'))

    def test_frame_age_and_cadence_are_independent(self):
        for fmt in (trace.BASE_ROW, trace.SIM_ROW, trace.ROW):
            with self.subTest(row_size=fmt.size):
                a, b = trace.unpack(bytes(2 * fmt.size), 2)
                a = a._replace(returned=0xfffffff0, flipped=0xfffffffa)
                b = b._replace(begin=0xffffff00, enqueue=4, returned=9, flipped=14)
                row = trace.interval(a, b)
                self.assertEqual(row['producer'], 20)
                self.assertEqual(row['flip_age'], 270)
                self.assertEqual(row['flip'], 20)
                self.assertEqual(trace.summary([row])['us']['flip_age']['p95'], 270)

    def test_wrap_and_units(self):
        first = [1]*19 + [0xfffffffb]*8
        second = [2]*19 + [1000, 900, 90, 30, 432, 0xfffffffe, 780, 10]
        record = trace.ROW.pack(*first) + trace.ROW.pack(*second)
        row = trace.interval(*trace.unpack(record, 2))
        self.assertEqual([row[k] for k in trace.DETAILS],
                         [1005, 905, 95, 35, 437, 3, 785, 15])

    def test_aggregate_windows(self):
        self.assertIsNone(trace.latency_windows('no probes',1400))
        def window(i):
            return ('Driving 300 frame intervals 5.0 s\n'+''.join(
                f'Race CPU {k} calls 5 us 10075 peak 9000 over8 1\n'
                for k in ('interrupt','cd','read','dispatch','scene','idle'))+
                f'Race disc requests {10*i} cached sectors {100*i} fallback sectors {i}\n')
        log = window(1)+window(2)+window(3)
        block, = trace.latency_windows(log,1369)
        self.assertEqual((block['first'],block['last']),(771,1070))
        self.assertEqual(block['disc'],dict(requests=10,cached=100,fallback=1))
        self.assertEqual(block['regions']['cd']['elapsed_us'],10075)
        extra=log.replace('Race disc requests', 'Race CPU lighting calls 147 us 1300 peak 65 over8 0\nRace disc requests')
        lit, = trace.latency_windows(extra,1369)
        self.assertEqual(lit['regions']['lighting']['calls'],147)
        self.assertEqual(lit['disc'],block['disc'])
        audio = 'Race CPU audio calls 51 us 1042 peak 71 over8 0\n'
        both = extra.replace('Race disc requests',audio+'Race disc requests')
        self.assertEqual(trace.latency_windows(both,1369)[0]['regions']['audio']['peak_us'],71)
        with self.assertRaises(ValueError):
            trace.latency_windows(both.replace(audio,'',1),1369)
        with self.assertRaises(ValueError):
            trace.latency_windows(log.replace('Race CPU read','Race CPU cd',1),1400)
        with self.assertRaises(ValueError):
            trace.latency_windows(log.replace('over8 1','over8 0',1),1400)
        with self.assertRaises(ValueError):
            trace.latency_windows(window(2)+window(1),1400)

    def test_reject_partial_record(self):
        with self.assertRaises(ValueError):
            trace.unpack(bytes(2*trace.ROW.size - 4), 2)
        with self.assertRaises(ValueError):
            trace.trace_size('Frame trace rows 2 bytes 212 fences 4 callbacks 2 errors 0')


if __name__ == '__main__':
    unittest.main()
