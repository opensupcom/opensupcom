#!/usr/bin/env python3
"""tools/include_boundary.py on a small src/ made here, with one change each time:
  1. a new include across a line that is forbidden: a fault
  2. a way from renderer/ to the match, by a header or a name: a fault, also in the baseline
  3. any other new one: a fault until the baseline is written again
  4. one that is gone: the same, so that it cannot come back
Without a change it passes, and an include without a folder (lua.h) is none of these.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                    "include_boundary.py")

# A small src/ with one of each.
FIXTURE = {
    "core/game_state.hpp":  '#include "lua/smoke_test.hpp"\n',
    "core/log.cpp":         '#include "osc_git_stamp.h"\n',   # external, not an edge
    "lua/smoke_test.hpp":   "#pragma once\n",
    "sim/entity.hpp":       "struct Vector3 {};\n",
    "sim/sim_state.hpp":    "namespace osc::sim { class SimState; }\n",
    "map/pathfinder.hpp":   '#include "sim/entity.hpp" // Vector3\n',
    "audio/sound_manager.hpp": '#include "sim/entity.hpp"\n',
    "ui/world_view.cpp":    '#include "renderer/camera.hpp"\n#include "sim/unit.hpp"\n',
    "renderer/camera.hpp":  "#pragma once\n",
    "sim/bone_data.hpp":    "struct BoneData {};\n",
    "renderer/hud.hpp":     '#include "sim/bone_data.hpp"\n'
                            "void pose(const sim::BoneData& bones); // sim::SimState has them\n",
    "vfs/zip_mount.cpp":    '#include "core/log.hpp"\n',
    "core/log.hpp":         "#pragma once\n",
    "sim/unit.hpp":         "#pragma once\n",
}

failures: list[str] = []


def build(root: str, files: dict[str, str]) -> None:
    for rel, body in files.items():
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(body)


def run(root: str, baseline: str, *argv) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, TOOL, "--root", root, "--baseline", baseline, *argv],
        capture_output=True, text=True)


def case(name: str, edit: dict[str, str] | None, *,
         expect_ok: bool, expect_in: str = "") -> None:
    """A baseline from FIXTURE, one change, and what has to be said about it."""
    with tempfile.TemporaryDirectory() as tmp:
        root = os.path.join(tmp, "src")
        base = os.path.join(tmp, "baseline.tsv")
        build(root, FIXTURE)

        cap = run(root, base, "capture")
        if cap.returncode != 0:
            failures.append(f"{name}: capture failed: {cap.stderr}")
            return

        for rel, body in (edit or {}).items():
            path = os.path.join(root, rel)
            if body is None:
                os.remove(path)
            else:
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as fh:
                    fh.write(body)

        got = run(root, base, "check")
        out = got.stdout + got.stderr
        ok = got.returncode == 0
        if ok != expect_ok:
            failures.append(
                f"{name}: expected {'pass' if expect_ok else 'fail'}, "
                f"got rc={got.returncode}\n{out}")
        elif expect_in and expect_in not in out:
            failures.append(f"{name}: missing {expect_in!r} in:\n{out}")
        else:
            print(f"  ok  {name}")


print("include_boundary fixtures")

# Without a change it passes.
case("unchanged tree passes", None, expect_ok=True, expect_in="OK")

case("a new file on a forbidden edge is a hard error",
     {"audio/mixer.cpp": '#include "sim/unit.hpp"\n'},
     expect_ok=False, expect_in="new forbidden include audio -> sim: audio/mixer.cpp")

# It counts files and not lines: a file that is over the line already may take a second header
# from there.
case("an extra include from a file already on the edge is not a new dependency",
     {"audio/sound_manager.hpp": '#include "sim/entity.hpp"\n'
                                 '#include "sim/unit.hpp"\n'},
     expect_ok=True, expect_in="OK")

case("the renderer may not include the match",
     {"renderer/hud.hpp": '#include "sim/sim_state.hpp"\n'},
     expect_ok=False, expect_in="the renderer reaches the match: renderer/hud.hpp includes sim/sim_state.hpp")

case("nor name it, whoever has included it",
     {"renderer/hud.hpp": '#include "sim/bone_data.hpp"\n'
                          "void update(const sim::SimState& s);\n"},
     expect_ok=False, expect_in="the renderer reaches the match: renderer/hud.hpp names sim::SimState")

case("nor get it by one of the headers it may include",
     {"sim/bone_data.hpp": '#include "sim/unit.hpp"\nstruct BoneData {};\n'},
     expect_ok=False, expect_in="the renderer reaches the match: sim/bone_data.hpp includes sim/unit.hpp")

case("new non-forbidden cross-layer edge is drift",
     {"vfs/zip_mount.cpp": '#include "core/log.hpp"\n#include "map/pathfinder.hpp"\n'},
     expect_ok=False, expect_in="DRIFT  + vfs -> map")

case("removing a forbidden include must be recorded",
     {"map/pathfinder.hpp": "// Vector3 now comes from core\n"},
     expect_ok=False, expect_in="TIGHTEN  removed map -> sim")

# An include without a folder belongs to no layer. A folder of src/ that is not in the list is a
# fault and must not be passed over.
case("an undeclared src/ subdirectory fails the gate",
     {"newthing/widget.cpp": '#include "sim/unit.hpp"\n'},
     expect_ok=False, expect_in="not declared layers: newthing")

case("external headers are not layer edges",
     {"core/log.cpp": '#include "osc_git_stamp.h"\n#include "pl_mpeg.h"\n'
                      '#include "lua.h"\n'},
     expect_ok=True, expect_in="OK")

# These are two different ones, so one does not hide the other.
case("second file on an existing forbidden edge still errors",
     {"ui/world_view.cpp": '#include "renderer/camera.hpp"\n'
                           '#include "sim/unit.hpp"\n',
      "ui/extra.cpp": '#include "sim/unit.hpp"\n'},
     expect_ok=False, expect_in="new forbidden include ui -> sim: ui/extra.cpp")

if failures:
    print(f"\n{len(failures)} FAILURE(S)\n")
    for f in failures:
        print(f)
    sys.exit(1)
print("\nall include_boundary fixtures pass")
