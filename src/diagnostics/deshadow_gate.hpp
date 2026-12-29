#pragma once

namespace osc {
struct BootContext;

/// `--deshadow-test`: 71 keys of the shipped key maps do what the scripts say, once for each
/// press. tools/audit_keymap_shadows.py checks that no C++ asks for them itself.
int run_deshadow_gate(const BootContext& ctx);

} // namespace osc
