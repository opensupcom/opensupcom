#pragma once

namespace osc {
struct HudFixture;

/// The mouse half of `--hudui-test`. Needs the HUD shown and `HudFixture::view_` set to the
/// main world view.
void run_mouse_checks(HudFixture& hud);

} // namespace osc
