#pragma once

#include "core/types.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <vector>

namespace osc::sim {
// Energy first, then mass. What was granted stays when a tick does not cover the whole request.
using ResourcePair = std::array<f64, 2>;
/// In 32 bits as in the original, and every step is rounded to that (exe 0x007793b0 to
/// 0x007794ef). The rounding is part of the rule: a request that asks for the rest each time
/// reaches its price only by it.
using GrantPair = std::array<f32, 2>;
inline GrantPair rounded(const ResourcePair& pair) {
    return {static_cast<f32>(pair[0]), static_cast<f32>(pair[1])};
}
struct ResourceRequest {
    GrantPair desired{}, credit{};
    GrantPair outstanding() const {
        return {std::max(0.0f, desired[0]-credit[0]),
                std::max(0.0f, desired[1]-credit[1])};
    }
    bool funded() const { return credit[0]>=desired[0] && credit[1]>=desired[1]; }
};

// Whoever needs the scarcer resource gets the common share of both, and the others share what
// is left (Moho 0x1033d040). Returns what was granted. `usage` is what the original calls used,
// which is another number in a shortage (CEconomy +0x38, exe 0x007794f5): all who ask for two
// resources by the common share, all who ask for one by the other.
inline ResourcePair allocate_resource_requests(std::span<ResourceRequest*> requests,
                                               ResourcePair available,
                                               ResourcePair* usage = nullptr) {
    ResourcePair single{}, paired{}, total{};
    for (auto* request : requests) {
        const auto need=request->outstanding();
        auto& bucket=need[0]>0 && need[1]>0 ? paired : single;
        for (int r=0;r<2;++r) bucket[r]+=need[r];
    }
    f32 common=1;
    int limiting=0;
    for (int r=0;r<2;++r) {
        available[r]=std::max(0.0,available[r]);
        total[r]=single[r]+paired[r];
        if (total[r]*common>available[r]) {
            common=static_cast<f32>(available[r])/static_cast<f32>(total[r]);
            limiting=r;
        }
    }
    const int other=1-limiting;
    const f64 leftover=std::max(0.0,available[other]-paired[other]*common);
    const f32 independent=single[other]>leftover
        ? static_cast<f32>(leftover)/static_cast<f32>(single[other]) : 1;
    if (usage)
        for (int r=0;r<2;++r) (*usage)[r]=paired[r]*common+single[r]*independent;
    ResourcePair spent{};
    for (auto* request : requests) {
        const auto need=request->outstanding();
        const f32 fraction=need[limiting]>0 ? common : independent;
        for (int r=0;r<2;++r) {
            const f32 grant=need[r]*fraction;
            request->credit[r]+=grant;
            spent[r]+=grant;
        }
    }
    return spent;
}
} // namespace osc::sim
