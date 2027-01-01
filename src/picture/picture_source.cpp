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

void PictureSource::go_ahead(bool on) {
    ahead_ = on;
    waiting_.clear();
    shown_ = nullptr;
}

void PictureSource::show_next() {
    if (waiting_.empty()) return;
    shown_ = std::move(waiting_.front());
    waiting_.pop_front();
}

const std::shared_ptr<const Picture>& PictureSource::to_draw(i32 viewer) {
    if (!ahead_) return now(viewer);
    if (rests_) follow_inputs(viewer);
    return shown_;
}

/// What a player has done since the last beat is in a picture of its own, which takes the place of that
/// beat's. So that an order is seen at once, the picture that is drawn gets its line as well.
void PictureSource::follow_inputs(i32 viewer) {
    const auto& newest = now(viewer);
    if (newest == (waiting_.empty() ? shown_ : waiting_.back())) return;
    if (waiting_.empty() || !shown_ || shown_->viewer != viewer) {
        // Also when another army is watched: nothing of the old view is worth waiting for.
        waiting_.clear();
        shown_ = newest;
        return;
    }
    waiting_.back() = newest;
    shown_ = with_orders_of(*shown_, *newest);
}

std::shared_ptr<const Picture> with_orders_of(const Picture& shown, const Picture& newer) {
    auto picture = std::make_shared<Picture>(shown);
    auto from = newer.units.begin();
    for (Unit& unit : picture->units) {
        while (from != newer.units.end() && from->id < unit.id) ++from;
        if (from == newer.units.end()) break;
        if (from->id == unit.id) unit.orders = from->orders;
    }
    return picture;
}

} // namespace osc::picture
