#include "core/category_index.hpp"

#include <algorithm>

namespace osc {

CategoryIndex& CategoryIndex::instance() {
    static CategoryIndex index;
    return index;
}

u32 CategoryIndex::name(std::string_view text) {
    if (const auto known = names_.find(text); known != names_.end()) return known->second;
    const u32 number = static_cast<u32>(expressions_.size());
    expressions_.emplace_back().text = text;
    names_.emplace(text, number);
    return number;
}

u32 CategoryIndex::combine(Op op, u32 left, u32 right) {
    const auto [at, made] = compounds_.try_emplace({op, left, right},
                                                   static_cast<u32>(expressions_.size()));
    if (made) {
        auto& e = expressions_.emplace_back();
        e.op = op;
        e.left = left;
        e.right = right;
    }
    return at->second;
}

u32 CategoryIndex::set(const std::unordered_set<std::string>& names) {
    std::vector<std::string_view> sorted(names.begin(), names.end());
    std::sort(sorted.begin(), sorted.end());
    std::string key;
    for (const auto& name : sorted) (key += name) += '\n';
    const auto [at, made] =
        set_numbers_.try_emplace(std::move(key), static_cast<u32>(sets_.size()));
    if (made) sets_.push_back(names);
    return at->second;
}

bool CategoryIndex::matches(u32 expression, u32 set, bool is_unit) {
    Expression& e = expressions_[expression];
    const size_t at = size_t{set} * 2 + (is_unit ? 1 : 0);
    if (at < e.answers.size() && e.answers[at] != 0) return e.answers[at] == 2;
    bool yes = false;
    switch (e.op) {
        case Op::Name:
            yes = e.text == "ALLUNITS" ? is_unit : sets_[set].contains(e.text);
            break;
        case Op::Union:
            yes = matches(e.left, set, is_unit) || matches(e.right, set, is_unit);
            break;
        case Op::Intersection:
            yes = matches(e.left, set, is_unit) && matches(e.right, set, is_unit);
            break;
        case Op::Difference:
            yes = matches(e.left, set, is_unit) && !matches(e.right, set, is_unit);
            break;
    }
    if (e.answers.size() <= at) e.answers.resize(std::max(at + 1, sets_.size() * 2));
    e.answers[at] = yes ? 2 : 1;
    return yes;
}

} // namespace osc
