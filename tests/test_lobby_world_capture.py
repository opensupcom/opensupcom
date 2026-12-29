"""The checker of the picture after the lobby, on pictures made here."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import check_lobby_world_capture as gate


class LobbyWorldCaptureTests(unittest.TestCase):
    png = Path("/synthetic/frame_900.png")
    captured = "[capture] frame 900 2x2 black=0% -> /synthetic/frame_900.png\n"
    session = "Session started.\nGameState: loading -> game\n"

    def test_menu_or_partial_launch_never_reads_pixels(self):
        with patch.object(gate, "read_rgba8_png") as read:
            for log in ("", "Session started.\n", "GameState: loading -> game\n"):
                self.assertEqual(gate.score(log + self.captured, self.png), gate.SKIP)
            read.assert_not_called()

    def test_capture_before_session_cannot_pass(self):
        with patch.object(gate, "read_rgba8_png") as read:
            self.assertEqual(gate.score(self.captured + self.session, self.png), 1)
            read.assert_not_called()

    def test_real_image_not_claimed_log_percentage_decides(self):
        with patch.object(gate, "read_rgba8_png", return_value=(2, 2, bytes([0, 0, 0, 255]) * 4)):
            self.assertEqual(gate.score(self.session + self.captured, self.png), 1)
        with patch.object(gate, "read_rgba8_png", return_value=(2, 2, bytes([80, 90, 100, 255]) * 4)):
            self.assertEqual(gate.score(self.session + self.captured, self.png), 0)

    def test_capture_must_match_image(self):
        with patch.object(gate, "read_rgba8_png") as read:
            self.assertEqual(gate.score(self.session + self.captured, Path("/wrong.png")), 1)
            read.assert_not_called()
        with patch.object(gate, "read_rgba8_png", return_value=(1, 1, bytes([0, 0, 0, 255]))):
            self.assertEqual(gate.score(self.session + self.captured, self.png), 1)


if __name__ == "__main__":
    unittest.main()
