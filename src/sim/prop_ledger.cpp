#include "sim/prop_ledger.hpp"

#include <spdlog/spdlog.h>

namespace osc::sim {

PropLedger& prop_ledger() {
    static PropLedger l;
    return l;
}

void log_prop_ledger() {
    const auto& l = prop_ledger();

    spdlog::info("[prop-ledger] created={} destroyed={} net={}", l.created,
                 l.destroyed,
                 static_cast<i64>(l.created) - static_cast<i64>(l.destroyed));
    if (l.created == 0) {
        spdlog::warn("[prop-ledger] NO PROPS WERE CREATED — every number below "
                     "is vacuous");
        return;
    }

    if (!l.destroyed_by_tick_bucket.empty()) {
        std::string when;
        for (const auto& [bucket, n] : l.destroyed_by_tick_bucket) {
            if (!when.empty()) when += " ";
            when += "t" + std::to_string(bucket) + "+=" + std::to_string(n);
        }
        spdlog::info("[prop-ledger] when: {}", when);
    }

    spdlog::info("[prop-ledger] killed={} (of {} destroyed; the rest left "
                 "without dying — splits and reclaims)", l.killed, l.destroyed);
    for (const auto& [site, s] : l.killed_by_site) {
        spdlog::info("[prop-ledger] {} KILLED by {}", s.count, site);
        std::string bps;
        for (const auto& [bp, n] : s.blueprints) {
            if (!bps.empty()) bps += ", ";
            bps += bp + "=" + std::to_string(n);
        }
        if (!bps.empty()) spdlog::info("[prop-ledger]     {}", bps);
        for (const auto& p : s.sample_positions)
            spdlog::info("[prop-ledger]     at ({:.1f},{:.1f},{:.1f})", p[0],
                         p[1], p[2]);
    }

    spdlog::info("[prop-ledger] born airborne (>1 ogrid above terrain): {} of "
                 "{} created, worst +{:.2f}",
                 l.born_airborne, l.created, l.born_worst_delta);
    for (const auto& [site, s] : l.born_airborne_by_site) {
        spdlog::info("[prop-ledger]     {} born airborne by {}", s.count, site);
        std::string bps;
        for (const auto& [bp, n] : s.blueprints) {
            if (!bps.empty()) bps += ", ";
            bps += bp + "=" + std::to_string(n);
        }
        if (!bps.empty()) spdlog::info("[prop-ledger]       {}", bps);
        for (const auto& p : s.samples)
            spdlog::info("[prop-ledger]       at ({:.1f},{:.1f},{:.1f}) "
                         "terrain+{:.2f}", p[0], p[1], p[2], p[3]);
    }

    for (const auto& [site, s] : l.destroyed_by_site) {
        spdlog::info("[prop-ledger] {} destroyed by {}", s.count, site);
        std::string bps;
        for (const auto& [bp, n] : s.blueprints) {
            if (!bps.empty()) bps += ", ";
            bps += bp + "=" + std::to_string(n);
        }
        if (!bps.empty()) spdlog::info("[prop-ledger]     {}", bps);
        for (const auto& p : s.sample_positions)
            spdlog::info("[prop-ledger]     at ({:.1f},{:.1f},{:.1f})", p[0],
                         p[1], p[2]);
    }
}

} // namespace osc::sim
