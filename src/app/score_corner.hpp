#pragma once
///
/// OpenSupcom's own box on FAF's score screen: a name, and a button that saves the match under it as a replay.
/// The original's score screen has a button of its own for that.
///
namespace osc {

struct BootContext;

/// The frame loop's part, once a frame: a score screen without the box gets it, if the match on it is being
/// written down. So there is none after a mission or a replay.
void serve_score_corner(const BootContext& ctx);

} // namespace osc
