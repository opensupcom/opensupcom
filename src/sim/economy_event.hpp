#pragma once

#include "core/types.hpp"
#include "sim/resource_request.hpp"
#include "sim/waitable.hpp"

#include <algorithm>
#include <map>
#include <memory>

namespace osc::sim {

/// A script's one-off price, paid in equal parts, one a tick (exe 0x0077c480, 0x0077c800). It
/// moves on only when a part is paid in full, so a stalled army takes longer and pays the same.
/// It lives until a script removes it or its unit is gone.
class EconomyEvent : public Waitable {
public:
    EconomyEvent(u32 unit_id, f64 mass, f64 energy, f64 seconds)
        : Waitable(Side::Match)
        , unit_id_(unit_id)
        , ticks_total_(static_cast<i32>(static_cast<f32>(seconds) * 10.0f))
        , ticks_left_(std::max(1, ticks_total_)) {
        const f64 part = 1.0 / ticks_left_;
        request_.desired = rounded({energy * part, mass * part});
    }

    bool is_done() const override { return ticks_left_ == 0; }
    bool is_cancelled() const override { return false; }

    u32 unit_id() const { return unit_id_; }
    ResourceRequest& request() { return request_; }
    const ResourceRequest& request() const { return request_; }
    i32 ticks_total() const { return ticks_total_; }
    i32 ticks_left() const { return ticks_left_; }

    /// What the script's progress function hears after a paid part.
    f32 progress() const {
        return 1.0f - static_cast<f32>(ticks_left_) / static_cast<f32>(ticks_total_);
    }

    /// Spend this tick's part if the army has paid it. True if it had.
    bool advance() {
        if (is_done() || !request_.funded()) return false;
        request_.credit = {};
        --ticks_left_;
        return true;
    }

    // Lua registry references, owned by SimState: the script's handle, and the
    // progress function it passed. LUA_NOREF = -2.
    int lua_handle_ref = -2;
    int progress_ref = -2;

private:
    u32 unit_id_;
    i32 ticks_total_;
    i32 ticks_left_;
    ResourceRequest request_;
};

/// Every economy event there is, by an id that is never reused, so that a
/// progress function may create and remove events while they are stepped.
using EconomyEvents = std::map<u64, std::unique_ptr<EconomyEvent>>;

} // namespace osc::sim
