#!/usr/bin/env python3
"""The Esc key in a match from the lobby. In FAF it first takes back a selection or an order
and does not ask whether to quit. Both ways are gone, through the game's own scripts, and
the dialog is looked at in the picture.
"""
import argparse
import os
from pathlib import Path
import subprocess

import capture_dirs
from check_water_surface_capture import read_rgba8_png

STAGE = r"""
local ui = import('/lua/ui/uimain.lua')
local esc = import('/lua/ui/dialogs/eschandler.lua')
local cm = import('/lua/ui/game/commandmode.lua')
local function cancel(label)
    cm.StartCommandMode('order', {name='RULEUCC_Move'})
    assert(cm.GetCommandMode()[1] == 'order')
    ui.EscapeHandler()
    assert(cm.GetCommandMode()[1] == false, label..': stale handler consumed Esc')
    LOG('[705] '..label..' cancelled')
end
assert(not WorldIsLoading(), 'must reach a session before testing Esc')
cancel('in-game')
local calls = 0
esc.PushEscapeHandler(function() calls = calls + 1 end)
ui.EscapeHandler()
assert(calls == 1, 'live session handler must still work')
esc.PopEscapeHandler()
import('/lua/ui/game/gameresult.lua').DoGameResult(GetFocusArmy(), 'defeat -10')
cancel('after-result')
local util = import('/lua/ui/uiutil.lua')
local original = util.QuickDialog
local dialog
util.QuickDialog = function(...)
    dialog = original(unpack(arg))
    return dialog
end
ui.ShowEscapeDialog(true)
assert(dialog and dialog.content and dialog.content._button1 and
       dialog.content._button2, 'quit dialog absent')
assert(dialog.content._button1.label:GetText() == LOC('<LOC _Yes>'))
assert(dialog.content._button2.label:GetText() == LOC('<LOC _No>'))
dialog.content._button2:OnClick()
assert(IsDestroyed(dialog), 'No must dismiss the dialog')
dialog = nil
ui.ShowEscapeDialog(true)
assert(dialog and not IsDestroyed(dialog), 'must reopen after No')
util.QuickDialog = original
LOG('[705] live-modal, quit, No, reopen PASS')
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', required=True, type=Path)
    args = parser.parse_args()
    env = dict(os.environ)
    for key in ('OSC_FAF_INIT', 'OSC_FAF_PATH', 'OSC_FA_PATH'):
        if not env.get(key):
            print(f'session-escape: SKIP missing {key}')
            return 77
    work = capture_dirs.new_dir('osc705-session-escape-')
    env.update(OSC_STAGE_UI_LUA=STAGE, OSC_STAGE_UI_FRAME='700', OSC_MUTE_AUDIO='1')
    cmd = [str(args.engine.resolve()), '--init', env['OSC_FAF_INIT'],
           '--fa-path', env['OSC_FA_PATH'], '--faf-data', env['OSC_FAF_PATH'],
           '--capture-lobby-launch', '--capture-frames', '690,790',
           '--capture-dir', str(work)]
    print(f'session-escape: artifacts={work}', flush=True)
    with (work/'run.log').open('w', encoding="utf-8") as log_file:
        result = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL,
                                stdout=log_file, stderr=subprocess.STDOUT,
                                timeout=300)
    log = (work/'run.log').read_text(errors='replace', encoding="utf-8")
    assert result.returncode == 0, f'engine exit {result.returncode}'
    assert '[error]' not in log, 'engine/stage error; inspect run.log'
    for marker in ('GameState: loading -> game', '[705] in-game cancelled',
                   '[705] after-result cancelled',
                   '[705] live-modal, quit, No, reopen PASS'):
        assert marker in log, f'missing {marker}'
    w, h, before = read_rgba8_png(work/'frame_690.png')
    aw, ah, after = read_rgba8_png(work/'frame_790.png')
    assert (w, h) == (aw, ah)
    # Something is drawn where the dialog is.
    crop = [(y*w+x)*4 for y in range(h*3//10, h*7//10)
            for x in range(w*3//10, w*7//10)]
    def luminance(pixels, i):
        return pixels[i]*299 + pixels[i+1]*587 + pixels[i+2]*114
    new_bright = sum(luminance(after, i) > 200000 and
                     luminance(before, i) <= 200000 for i in crop)
    assert new_bright > 0, 'quit dialog produced no new bright pixels'
    print(f'session-escape: PASS quit crop new-bright={new_bright}/{len(crop)}')
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(capture_dirs.run(main))
    except (AssertionError, OSError, RuntimeError, ValueError,
            subprocess.TimeoutExpired) as error:
        print(f'session-escape: FAIL {error}')
        raise SystemExit(1)
