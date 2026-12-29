#pragma once

namespace osc::diagnostics {

// For the log of a test. Where the missile was is not asked: one that ends above a defender has
// neither hit nor been shot down for sure.
enum class TmdTerminal { Unknown, DefenderImpact, Expiry, Terrain, Interception };

struct TmdObservation {
    TmdTerminal terminal = TmdTerminal::Unknown;
    bool destroyed = false;
    bool redirected_by_defender = false;
    bool lifetime_shortened_after_redirect = false;
    double defender_damage = 0;

    bool neutralized() const {
        if (!destroyed || defender_damage > 0) return false;
        return terminal == TmdTerminal::Interception ||
               (terminal == TmdTerminal::Expiry && redirected_by_defender &&
                lifetime_shortened_after_redirect);
    }
};

inline const char* tmd_terminal_name(TmdTerminal t) {
    switch (t) {
    case TmdTerminal::DefenderImpact: return "defender-impact";
    case TmdTerminal::Expiry: return "expiry";
    case TmdTerminal::Terrain: return "terrain";
    case TmdTerminal::Interception: return "interception";
    default: return "unknown";
    }
}
} // namespace osc::diagnostics
