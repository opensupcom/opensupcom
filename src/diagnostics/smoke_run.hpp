#pragma once

namespace osc { struct BootContext; }

namespace osc::diagnostics {

/// --smoke-test: everything unknown that scripts ask for is noted, in both states.
int run_smoke_test_harness(const BootContext& ctx);

} // namespace osc::diagnostics
