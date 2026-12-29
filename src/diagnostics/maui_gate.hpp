#pragma once

#include <functional>
#include <string>

namespace osc {
struct BootContext;

/// A part of `--hudui-test`: uses the interface which that has built, with real input, and
/// reports to `check`.
void run_maui_checks(
    const BootContext& ctx,
    const std::function<void(bool ok, const std::string& what)>& check);

} // namespace osc
