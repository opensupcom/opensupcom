#pragma once

namespace osc {
struct BootContext;

/// `--hudui-test`: the interface of a match started with --map and without a window. Returns 0
/// when everything holds. It always logs a `[hudui] RESULT:` line, and the test fails without
/// one.
int run_hudui_gate(const BootContext& ctx);

} // namespace osc
