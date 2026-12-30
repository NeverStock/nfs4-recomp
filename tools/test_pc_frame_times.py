"""Coverage for race timing reports, including transitions outside complete windows."""
import unittest

from pc_frame_times import summarize


class FrameTimes(unittest.TestCase):
    window = ('[Race timing] sources 120, shown 112, intermediate 99, skipped 1, '
              'matched 138/141, elapsed 1875.00 ms, target 60, p95 17.20, p99 17.58, max 18.00\n')
    transition = ('[Long frame] at 1920.30 gap 35.11 source 55.00 queued 0.07 before 32.01 '
                  'draw 1.22 wait 0.00 swap 1.88 mix True skip 2 gc 3\n')

    def test_incomplete_window(self):
        data = summarize(self.window + self.window.replace('shown 112', 'shown 113') + self.transition)
        self.assertEqual(data['shown'], 225)
        self.assertEqual(data['fps'], 60)
        self.assertEqual(data['skipped_sources'], 2)
        self.assertEqual(data['median_window_p99_ms'], 17.58)
        self.assertEqual(data['max_window_ms'], 18)
        self.assertEqual(data['max_logged_ms'], 35.11)
        self.assertEqual(data['worst_logged_frame']['draw_ms'], 1.22)
        self.assertEqual(data['worst_logged_frame']['skipped_sources'], 2)

    def test_uninterrupted(self):
        data = summarize(self.window)
        self.assertEqual(data['max_logged_ms'], 18)
        self.assertIsNone(data['worst_logged_frame'])

    def test_output_work_is_matched_by_timestamp(self):
        phases = ('[Output phases] at 1920.30 visibility 8.12 jobs 0.03 events 0.10 '
                  'acquire 2.45 idle 20.15 replay 1.12 recycle 0.01\n')
        other = phases.replace('1920.30', '1910.00').replace('2.45', '0.00')
        log = self.window + self.transition + '[input] t=2s\n' + other
        self.assertNotIn('output_phases_ms', summarize(log)['worst_logged_frame'])
        work = summarize(log + phases)['worst_logged_frame']['output_phases_ms']
        self.assertEqual(work, dict(visibility=8.12, jobs=0.03, events=0.10, acquire=2.45,
                                    idle=20.15, replay=1.12, recycle=0.01))

    def test_invalid_measurement(self):
        for bad in ('', self.window + self.window.replace('target 60', 'target 144'),
                    self.window + self.window.replace('1875.00', '0')):
            with self.assertRaises(ValueError):
                summarize(bad)


if __name__ == '__main__':
    unittest.main()
