#pragma once

namespace osc {
struct BootContext;

/// `--keymap-test`: from a key to what it does. Returns 0 when everything holds. It always logs
/// a `[keymap] RESULT:` line, and the test fails without one.
int run_keymap_gate(const BootContext& ctx);

} // namespace osc
