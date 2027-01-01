#pragma once

#include "core/side.hpp"
#include "core/types.hpp"

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace osc {

/// Numbers for category expressions and for sets of categories, so that whether a unit
/// is in a category is looked up and not worked out: the scripts of the AI ask it of
/// every unit, thousands of times a tick. Retail has a category as the set of
/// blueprints that are in it and looks at one bit. Equal expressions have one number
/// however often a script writes them down, and an answer never changes, so the
/// numbers are good for every match. A question writes too, the answer and new numbers;
/// so each side has its own, and the numbers of one mean nothing to the other.
class CategoryIndex {
public:
    explicit CategoryIndex(Side side) : side_(side) {}

    static CategoryIndex& of(Side side) {
        static CategoryIndex both[] = {CategoryIndex(Side::Match), CategoryIndex(Side::Watcher)};
        return both[static_cast<size_t>(side)];
    }
    Side side() const { return side_; }

    enum class Op : u8 { Name, Union, Intersection, Difference };

    /// Never 0, which stands for "has no number".
    u32 name(std::string_view text);
    u32 combine(Op op, u32 left, u32 right);
    u32 set(const std::unordered_set<std::string>& names);

    /// `is_unit`: the category ALLUNITS is a matter of what it is, not of its set.
    bool matches(u32 expression, u32 set, bool is_unit);

private:
    struct Expression {
        Op op = Op::Name;
        u32 left = 0, right = 0;
        std::string text;             ///< Of a name.
        std::vector<u8> answers;      ///< By set and is_unit: 0 not asked yet, 1 no, 2 yes.
    };
    Side side_;
    std::vector<Expression> expressions_ = std::vector<Expression>(1);
    std::vector<std::unordered_set<std::string>> sets_ =
        std::vector<std::unordered_set<std::string>>(1);
    std::map<std::string, u32, std::less<>> names_;
    std::map<std::tuple<Op, u32, u32>, u32> compounds_;
    std::map<std::string, u32> set_numbers_;
};

/// A category the match asks about by name, and often: keep one as a constant.
struct CategoryName {
    explicit CategoryName(std::string_view text) : number(CategoryIndex::of(Side::Match).name(text)) {}
    u32 number;
};

/// The categories of a thing, with their number on either side.
class CategorySet : public std::unordered_set<std::string> {
public:
    using unordered_set::unordered_set;
    template <typename... A>
    auto insert(A&&... a) {
        numbers_ = {};
        return unordered_set::insert(std::forward<A>(a)...);
    }
    template <typename... A>
    auto erase(A&&... a) {
        numbers_ = {};
        return unordered_set::erase(std::forward<A>(a)...);
    }
    void clear() {
        numbers_ = {};
        unordered_set::clear();
    }
    u32 number_in(CategoryIndex& index) const { return number_in(index, index.side()); }
    /// `side` is the index's. Who knows it as a constant saves the question.
    u32 number_in(CategoryIndex& index, Side side) const {
        u32& number = numbers_[static_cast<size_t>(side)];
        if (number == 0) number = index.set(*this);
        return number;
    }

private:
    mutable std::array<u32, 2> numbers_{};
};

} // namespace osc
