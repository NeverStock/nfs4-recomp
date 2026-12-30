"""Offline checks of the return-to-menu journal validator."""
import unittest

from bench_full_races import PPM_SIZE, RETURNED, check_transition


def sample():
    def direct(frame, menu):
        return (f'Direct frames={frame} draws=1000 menu={menu} preview=10 hud=2 map=2 tach=2 '
                'effects=10 packets=0 OT=0 clears=0 arenaWrites=0 orderWrites=0 offscreen=0')

    def capture(name):
        return f'Transition {name} readback {PPM_SIZE}/{PPM_SIZE}'

    return '\n'.join([
        'Loading stage 1 tick 20', capture('loading-start'),
        *(f'Loading stage {stage} tick {20+stage}' for stage in range(2, 11)),
        capture('loading-end'), 'Full race finish scene 500 laps 1/1 state 2',
        'Full race results scene 701 frames 1', direct(900, 20),
        'Full race results scene 760 frames 60', direct(1020, 120),
        capture('menu'), RETURNED,
    ])


class TransitionTests(unittest.TestCase):
    def test_both_distances(self):
        check_transition(sample())
        check_transition(sample().replace('1/1 state', '2/2 state'))

    def test_invalid_transitions(self):
        for original, replacement in [
            ('Loading stage 6', 'Loading stage 5'),
            ('Transition loading-start', 'Missing loading-start'),
            ('scene 760', 'scene 702'),
            ('frames=1020', 'frames=1019'),
            ('menu=120', 'menu=20'),
            ('arenaWrites=0', 'arenaWrites=1'),
            (RETURNED, 'Stopped at native draw arena write (001ffd6c), RA 8001392c'),
            (RETURNED, ''),
        ]:
            with self.subTest(original=original), self.assertRaises(ValueError):
                check_transition(sample().replace(original, replacement))

    def test_host_has_no_readbacks(self):
        text = '\n'.join(line for line in sample().splitlines() if not line.startswith('Transition '))
        check_transition(text, device=False)
        with self.assertRaises(ValueError):
            check_transition(text)


if __name__ == '__main__':
    unittest.main()
