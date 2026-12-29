"""Stale-picture counter: tells a repeated old picture from a camera that really turns back."""
import importlib.util
from pathlib import Path
import unittest

try:
    import numpy as np
except ImportError:
    raise unittest.SkipTest("numpy is not installed")

source = Path(__file__).resolve().parents[1] / "launcher/dev/wuwa_stale_frames.py"
spec = importlib.util.spec_from_file_location("stale", source)
stale = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stale)

WORLD = np.random.default_rng(4).integers(0, 255, (stale.H, 900), np.int16)


def pan(*offsets):
    """Pictures of one scene with the camera at these offsets."""
    return np.stack([WORLD[:, o:o + stale.W] for o in offsets])


class StaleFrameTests(unittest.TestCase):
    def test_steady_pan_has_none(self):
        self.assertEqual(stale.count(pan(0, 20, 40, 60, 80)), (3, 0))

    def test_old_picture_coming_back_is_counted(self):
        self.assertEqual(stale.count(pan(0, 20, 0, 60, 80)), (3, 1))

    def test_turning_back_past_other_positions_is_not_counted(self):
        self.assertEqual(stale.count(pan(0, 20, 40, 27, 11)), (3, 0))

    def test_still_picture_is_not_movement(self):
        self.assertEqual(stale.count(pan(20, 20, 20, 20)), (0, 0))


if __name__ == "__main__":
    unittest.main()
