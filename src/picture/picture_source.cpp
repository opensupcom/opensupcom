#include "picture/picture_source.hpp"

#include "sim/sim_state.hpp"

namespace osc::picture {

static_assert(BEAT_SECONDS == sim::SimState::SECONDS_PER_TICK);

const std::shared_ptr<const Picture>& PictureSource::now(i32 viewer) {
    if (anew_ || !last_ || last_->tick != sim_.tick_count() || last_->viewer != viewer ||
        inputs_ != sim_.inputs_taken()) {
        last_ = maker_.make(sim_, viewer);
        inputs_ = sim_.inputs_taken();
        anew_ = false;
    }
    return last_;
}

const map::Terrain* PictureSource::ground() const { return sim_.terrain(); }

} // namespace osc::picture
