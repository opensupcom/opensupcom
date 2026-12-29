"""The checker of pictures, on pictures made here."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import check_gameover_screen as result
import check_lobby_world_pair as lobby


class FinishExitPixels(unittest.TestCase):
    def test_lobby_relation_rejects_black_overlay_and_vacuous_control(self):
        lit = (20, 20, bytes([80, 90, 100, 255])*400)
        black = (20, 20, bytes([0, 0, 0, 255])*400)
        with patch.object(lobby, 'read_rgba8_png', side_effect=[lit, lit]):
            lobby.score(Path('subject'), Path('control'))
        for pair in ([black, lit], [black, black], [lit, black]):
            with patch.object(lobby, 'read_rgba8_png', side_effect=pair):
                with self.assertRaises(AssertionError):
                    lobby.score(Path('subject'), Path('control'))

    def test_title_alone_cannot_stand_in_for_panel(self):
        before = bytes([255, 0, 255, 255])*10000
        text_only = bytearray(before)
        panel = bytearray(before)
        for y in range(18, 25):
            for x in range(39, 62):
                i = (y*100+x)*4
                panel[i:i+4] = bytes([15, 15, 15, 255])
        for y in range(20, 22):
            for x in range(45, 50):
                i = (y*100+x)*4
                text_only[i:i+4] = panel[i:i+4] = bytes([255]*4)
        log = ('Session started.\nGameState: loading -> game\n'
               '[gameover-gate] DoGameResult ok=true\n'
               '[capture] frame 690 100x100 black=0% -> before.png\n'
               '[capture] frame 790 100x100 black=0% -> after.png\n')
        for after, expected in ((text_only, 1), (panel, 0), (before, 1)):
            with patch.object(result, 'read_rgba8_png', side_effect=[
                    (100, 100, before), (100, 100, after)]):
                self.assertEqual(result.score(log, Path('before.png'), Path('after.png')),
                                 expected)


if __name__ == '__main__':
    unittest.main()
