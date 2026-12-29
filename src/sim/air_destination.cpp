#include "sim/air_destination.hpp"

namespace osc::sim {

f32 air_destination_damping(const AirDestinationParameters& p, f32 distance,
                            f32 max_speed) {
    const f32 denominator=std::max(1.0f,std::min(distance,max_speed));
    return max_speed>denominator ? std::min(p.move_damping,max_speed/denominator)
                                 : p.move;
}

} // namespace osc::sim
