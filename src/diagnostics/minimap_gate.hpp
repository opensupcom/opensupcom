#pragma once

namespace osc {
struct HudFixture;

/// The minimap's part of `--hudui-test`. Needs the HUD shown and `HudFixture::view_` set to the
/// main world view.
void run_minimap_checks(HudFixture& hud);

} // namespace osc
