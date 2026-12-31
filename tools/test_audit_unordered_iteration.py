#!/usr/bin/env python3
"""tools/audit_unordered_iteration.py on pieces of source made here: `must_detect` has every
kind of loop that it has to find, and `must_not_detect` those that it must leave alone.
"""
from __future__ import annotations

import contextlib
import io
import pathlib
import shutil
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import audit_unordered_iteration as A

MUST_DETECT = {
    "declaration in a differently-named header (the InputHandler shape)": {
        "renderer/input_handler.hpp": """
class InputHandler {
    std::unordered_set<u32> selected_;
};
""",
        "ui/ui_dispatch.cpp": """
void dispatch() {
    for (u32 id : ih->selected()) { use(id); }
    for (const auto& s : selected_) { emit(s); }
}
""",
    },
    "iterator erase loop (the remove_enhancement shape)": {
        "sim/unit.cpp": """
std::unordered_map<std::string, std::string> enhancements_;
void Unit::remove_enhancement(const std::string& e) {
    for (auto it = enhancements_.begin(); it != enhancements_.end(); ++it) {
        if (it->second == e) { enhancements_.erase(it); return; }
    }
}
""",
    },
    "alias / typedef declaration": {
        "sim/aliases.hpp": """
using HandleSet = std::unordered_set<u32>;
""",
        "sim/uses_alias.cpp": """
HandleSet live_handles;
void sweep() {
    for (const auto& h : live_handles) { stop(h); }
}
""",
    },
    "multi-line range-for header": {
        "sim/multiline.cpp": """
std::unordered_map<u32, Entity> entities_;
void walk() {
    for (const auto& [id, e] :
         entities_) {
        touch(e);
    }
}
""",
    },
    "standard algorithm over an unordered range": {
        "sim/algo.cpp": """
std::unordered_map<u32, Entity> pending_lookup_;
void find_one() {
    auto it = std::find_if(pending_lookup_.begin(), pending_lookup_.end(),
                           [](const auto& p) { return p.second.ready; });
}
""",
    },
    "multi-line function signature must not misattribute the loop": {
        "audio/sound_manager.cpp": """
std::unordered_map<Handle, Sound> active_sounds_;
void SoundManager::is_playing() { return true; }
void SoundManager::sweep_entity_loops(
    const std::unordered_set<Handle>& live) {
    for (auto it = active_sounds_.begin(); it != active_sounds_.end(); ) {
        it = active_sounds_.erase(it);
    }
}
""",
    },
    "indexed sub-range loop over an accessor binding (as in draw_mesh_variant)": {
        "renderer/unit_renderer.cpp": """
std::unordered_map<const GPUMesh*, GroupData> mesh_groups;
""",
        "renderer/renderer.cpp": """
void render() {
    const auto& groups = unit_renderer_.mesh_groups();
    for (size_t group_index = group_begin;
         group_index < group_end; ++group_index) {
        const auto& g = groups[group_index];
        draw(g);
    }
}
""",
    },
    "indexed loop subscripting an accessor call directly": {
        "renderer/unit_renderer.cpp": """
std::unordered_map<const GPUMesh*, GroupData> mesh_groups;
""",
        "renderer/renderer.cpp": """
void render() {
    for (size_t i = 0; i < n; ++i) {
        draw(unit_renderer_.mesh_groups()[i]);
    }
}
""",
    },
    "a list copied from a set through its accessor (as for the neighbours of a building)": {
        "sim/unit.hpp": """
class Unit {
    const std::unordered_set<u32>& adjacent_ids() const { return adjacent_ids_; }
    std::unordered_set<u32> adjacent_ids_;
};
""",
        "lua/teardown.cpp": """
void teardown(Unit* unit) {
    std::vector<u32> snap(unit->adjacent_ids().begin(),
                          unit->adjacent_ids().end());
    for (u32 id : snap) { tell(id); }
}
""",
    },
}

MUST_NOT_DETECT = {
    "a list copied from a set and sorted at once": {
        "sim/digest.cpp": """
std::unordered_set<u32> adjacent_ids_;
void digest() {
    std::vector<u32> ids(adjacent_ids_.begin(), adjacent_ids_.end());
    std::sort(ids.begin(), ids.end());
    for (u32 id : ids) { put(id); }
}
""",
    },
    "a vector-backed for_each is not a hash-ordered loop": {
        "sim/economy_event.hpp": """
class EconomyEventRegistry {
    std::vector<Event> events_;
    template <typename F> void for_each(F&& fn) {
        for (auto& e : events_) fn(*e);
    }
};
""",
        "sim/uses_events.cpp": """
void tick() {
    economy_events_.for_each([&](Event& e) { wake(e); });
}
""",
    },
    "an indexed loop over a plain array is not hash-ordered, even on a colliding name": {
        "sim/elsewhere.cpp": """
std::unordered_map<u32, u32> out;
""",
        "sim/manipulator.cpp": """
void lerp_vec3(float* out, const float* a, const float* b, float t) {
    for (int i = 0; i < 16; i++) {
        out[i] = a[i] + t * (b[i] - a[i]);
    }
}
""",
    },
}


def build_tree(files: dict[str, str]) -> pathlib.Path:
    root = pathlib.Path(tempfile.mkdtemp())
    for rel, text in files.items():
        p = root / "src" / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")
    return root


def scan_tree(files: dict[str, str]):
    root = build_tree(files)
    original = A.REPO
    try:
        A.REPO = root
        sites, _ = A.scan()
        return sites
    finally:
        A.REPO = original
        shutil.rmtree(root, ignore_errors=True)


def check_tree(files: dict[str, str], audit_text: str):
    """--check on a small tree with a table of its own. A row without a loop is a fault,
    because then a loop has perhaps changed into something that is not seen.
    """
    root = build_tree(files)
    audit = root / "audit.tsv"
    audit.write_text(audit_text, encoding="utf-8")
    original_repo, original_audit = A.REPO, A.AUDIT
    original_argv = sys.argv
    try:
        A.REPO = root
        A.AUDIT = audit
        sys.argv = ["audit_unordered_iteration.py", "--check"]
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = A.main()
        return rc, buf.getvalue()
    finally:
        A.REPO, A.AUDIT = original_repo, original_audit
        sys.argv = original_argv
        shutil.rmtree(root, ignore_errors=True)


# Those in which the row has to be right as well.
MUST_ATTRIBUTE = {
    "multi-line function signature must not misattribute the loop":
        "sweep_entity_loops",
}


def main() -> int:
    failures = 0
    for name, files in MUST_DETECT.items():
        sites = scan_tree(files)
        if not sites:
            print(f"MISS  {name}")
            print("      the detector found nothing; this shape is invisible "
                  "to it, and a green gate would be claiming coverage it does "
                  "not have")
            failures += 1
        elif name in MUST_ATTRIBUTE and sites[0][3] != MUST_ATTRIBUTE[name]:
            # With a wrong name of the function somebody would look at the wrong code.
            print(f"WRONG {name}")
            print(f"      attributed to {sites[0][3]!r}, expected "
                  f"{MUST_ATTRIBUTE[name]!r}")
            failures += 1
        else:
            print(f"ok    {name}  ({len(sites)} site(s))")

    for name, files in MUST_NOT_DETECT.items():
        sites = scan_tree(files)
        hash_ordered = [s for s in sites if not s[2].startswith("for_each-other")]
        if hash_ordered:
            print(f"NOISE {name}")
            print(f"      reported as hash-ordered: {hash_ordered}")
            failures += 1
        else:
            print(f"ok    {name}")

    # A change within the body changes the checksum, or nobody would look at it again.
    before = {"sim/body.cpp": """
std::unordered_map<u32, Entity> entities_;
void walk() {
    for (const auto& [id, e] : entities_) {
        total += e.mass;
    }
}
"""}
    after = {"sim/body.cpp": """
std::unordered_map<u32, Entity> entities_;
void walk() {
    for (const auto& [id, e] : entities_) {
        total += e.mass;
        call_into_lua(e);
    }
}
"""}
    fp_before = scan_tree(before)[0][4]
    fp_after = scan_tree(after)[0][4]
    if fp_before == fp_after:
        print("MISS  a callback added inside the body must invalidate the row")
        failures += 1
    else:
        print("ok    a callback added inside the body invalidates the row")

    # A row without a loop is still a fault.
    orphan_tree = {
        "renderer/unit_renderer.cpp": """
std::unordered_map<const GPUMesh*, GroupData> mesh_groups;
""",
        "renderer/renderer.cpp": """
void render() {
    const auto& groups = unit_renderer_.mesh_groups();
    for (size_t i = begin; i < end; ++i) {
        draw(groups[i]);
    }
}
""",
    }
    live_fp = scan_tree(orphan_tree)[0][4]
    row = ("src/renderer/renderer.cpp\trender\t" + live_fp +
           "\tinsertion-vector\tui-presentation\treturned-sequence\t"
           "out-of-lockstep-scope\tfixture row\n")
    bogus = ("src/renderer/renderer.cpp\trender\tdeadbeefdead"
             "\tinsertion-vector\tui-presentation\treturned-sequence\t"
             "out-of-lockstep-scope\trow with no site\n")
    rc, out = check_tree(orphan_tree, row)
    if rc != 0:
        print("WRONG orphan check: a fully-matched ledger must PASS")
        print("      " + out.strip().replace("\n", "\n      "))
        failures += 1
    else:
        print("ok    orphan check: a fully-matched ledger passes")
    rc, out = check_tree(orphan_tree, row + bogus)
    if rc == 0 or "matching no site" not in out:
        print("MISS  orphan check: a row with no site must FAIL the gate")
        print(f"      rc={rc}; output: {out.strip()[:200]}")
        failures += 1
    else:
        print("ok    orphan check: a row with no site fails the gate")

    print()
    if failures:
        print(f"{failures} detector fixture(s) FAILED")
        return 1
    print("all detector fixtures passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
