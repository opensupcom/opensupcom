#pragma once

#include <string>
#include <utility>
#include <vector>

namespace osc::sim {

/// What AddBuildRestriction and RemoveBuildRestriction have left of an army's build options. An
/// ordered list, because a narrow removal must lift part of an earlier and broader restriction:
/// the last entry that matches a unit decides. An earlier entry with the same expression is
/// dropped, so the list stays short.
class BuildRestrictions {
public:
    /// (restricted, category expression).
    using Op = std::pair<bool, std::string>;

    void add(const std::string& expression) { push(true, expression); }
    void remove(const std::string& expression) { push(false, expression); }
    void clear() { ops_.clear(); }

    bool empty() const { return ops_.empty(); }
    const std::vector<Op>& ops() const { return ops_; }

    /// Only for this very expression. Whether a blueprint may be built is
    /// ArmyBrain::is_build_restricted.
    bool restricts_expression(const std::string& expression) const {
        for (auto it = ops_.rbegin(); it != ops_.rend(); ++it)
            if (it->second == expression) return it->first;
        return false;
    }

private:
    void push(bool restrict, const std::string& expression) {
        if (expression.empty()) return;
        for (auto it = ops_.begin(); it != ops_.end(); ++it) {
            if (it->second == expression) {
                ops_.erase(it);
                break;
            }
        }
        ops_.emplace_back(restrict, expression);
    }

    std::vector<Op> ops_;
};

} // namespace osc::sim
