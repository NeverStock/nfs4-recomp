"""Tests for front-end measurements."""
import tempfile
import unittest
from pathlib import Path

from frontend_times import Sample, model_visits, read_samples, summarize


class Timing(unittest.TestCase):
    def analyze(self, log):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/"sample"
            path.write_text(log, encoding="utf-8")
            return summarize(read_samples(path))

    def test_movie_transition(self):
        data = self.analyze("swap,publish,mode,tick,width\n"
                            "0,0,0,90,256\n66.7,66,0,94,256\n"
                            "67,66,3,94,256\n230,229,0,104,256\n"
                            "313.3,313,0,109,256\n")
        self.assertEqual(data["movie"]["intervals"], 2)
        self.assertEqual(data["movie"]["other_tick_counts"], 1)
        self.assertEqual(data["transition"]["over_100ms"], 1)

    def test_model_is_a_subset_without_joining_visits(self):
        data = self.analyze("swap,publish,mode,tick,width,model\n"
                            "0,0,0,1,0,1\n33,0,0,3,0,1\n220,0,0,14,0,0\n"
                            "250,0,0,16,0,1\n267,0,0,17,0,1\n")
        self.assertEqual(data["menu"]["intervals"], 4)
        self.assertEqual(data["menu"]["over_100ms"], 1)
        self.assertEqual(data["model"]["intervals"], 2)
        self.assertEqual(data["model"]["missed_ticks"], 1)
        self.assertEqual(data["model"]["max_ms"], 33)

    def test_vita_repeated_counter_is_not_rotation(self):
        data = self.analyze("".join(
            f"Front {i} {i} 1 100 200 {i} {i*16683} 0 0 0 0 {wall}\n"
            for i, wall in enumerate((0, 1, 2, 2, 3, 4))))
        self.assertEqual(data["model"]["intervals"], 2)
        self.assertEqual(data["menu"]["intervals"], 5)

    def test_entry_and_rotation_keep_boundary_and_all_gaps(self):
        rows = [Sample("menu", t, n, model=True)
                for t, n in [(0, 1), (33, 3), (50, 4), (100, 7), (117, 8)]]
        rows.extend([Sample("transition", 134, 9), Sample("menu", 151, 10, model=True),
                     Sample("menu", 168, 11, model=True)])
        first, second = model_visits(rows, 2)
        self.assertEqual(first["entry"]["intervals"], 2)
        self.assertEqual(first["entry"]["missed_ticks"], 1)
        self.assertEqual(first["rotation"]["intervals"], 2)
        self.assertEqual(first["rotation"]["missed_ticks"], 2)
        self.assertEqual(first["rotation"]["max_ms"], 50)
        self.assertEqual(second["entry"]["intervals"], 1)
        self.assertNotIn("rotation", second)

    def test_short_visit_has_no_invented_intervals(self):
        self.assertEqual(model_visits([Sample("menu", 12, 1, model=True)], 6),
                         [{"start_ms": 12, "frames": 1}])
        with self.assertRaises(ValueError):
            model_visits([], 0)

    def test_menu_keeps_loads_and_ticks(self):
        data = self.analyze("Front 1 1 1 100 200 10 300 0 1 1200 0 1\n"
                            "Front 2 2 1 1100 1200 11 16983 0 2 2200 0 2\n"
                            "Front 3 3 1 121100 121200 18 133766 0 2 0 0 3\n"
                            "Front 4 4 1")
        self.assertEqual(data["menu"]["other_tick_counts"], 1)
        self.assertEqual(data["menu"]["over_100ms"], 1)
        self.assertEqual(data["menu"]["max_ms"], 116.783)
        self.assertEqual(data["menu"]["decode_median_ms"], 1.7)


if __name__ == "__main__":
    unittest.main()
