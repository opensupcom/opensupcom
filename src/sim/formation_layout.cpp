#include "sim/formation_layout.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace osc::sim {

bool formation_destinations_conflict(Vector3 a, float size_a, Vector3 b,
                                     float size_b) {
    const float extent = std::max(size_a, size_b);
    return std::abs(a.x - b.x) < extent && std::abs(a.z - b.z) < extent;
}

std::optional<Vector3>
find_formation_destination(Vector3 requested,
                           const std::function<bool(Vector3)> &available) {
    if (available(requested))
        return requested;
    int tested = 0;
    for (int radius = 1; tested < 2000; ++radius) {
        for (int x = -radius; x <= radius; ++x) {
            const int step = (x == -radius || x == radius) ? 1 : 2 * radius;
            for (int z = -radius; z <= radius; z += step) {
                ++tested;
                const Vector3 candidate{requested.x + x, requested.y,
                                        requested.z + z};
                if (available(candidate))
                    return candidate;
            }
        }
    }
    return std::nullopt;
}
namespace {
// Sorts as retail does, equal keys included: from 33 on they do not keep their order.
class SlotOrder {
  public:
    explicit SlotOrder(const std::vector<float> &keys)
        : keys_(keys), order_(keys.size()) {
        std::iota(order_.begin(), order_.end(), size_t{0});
    }
    std::vector<size_t> run() {
        sort(0, order_.size(), order_.size());
        return std::move(order_);
    }

  private:
    bool before(size_t a, size_t b) const { return keys_[a] > keys_[b]; }
    void swap(size_t a, size_t b) { std::swap(order_[a], order_[b]); }
    bool less(size_t a, size_t b) const { return before(order_[a], order_[b]); }
    bool equal(size_t a, size_t b) const { return !less(a, b) && !less(b, a); }
    void median3(size_t a, size_t b, size_t c) {
        if (less(b, a))
            swap(a, b);
        if (less(c, b)) {
            swap(b, c);
            if (less(b, a))
                swap(a, b);
        }
    }
    std::pair<size_t, size_t> partition(size_t first, size_t last) {
        size_t middle = first + (last - first) / 2;
        const size_t end = last - 1;
        if (end - first > 40) {
            const size_t step = (end - first + 1) / 8;
            median3(first, first + step, first + 2 * step);
            median3(middle - step, middle, middle + step);
            median3(end - 2 * step, end - step, end);
            median3(first + step, middle, end - step);
        } else {
            median3(first, middle, end);
        }
        size_t low = middle, high = middle + 1;
        while (first < low && equal(low - 1, low))
            --low;
        while (high < last && equal(high, low))
            ++high;
        size_t left = low, right = high;
        for (;;) {
            for (; right < last; ++right) {
                if (less(low, right))
                    continue;
                if (less(right, low))
                    break;
                if (high != right)
                    swap(high, right);
                ++high;
            }
            while (first < left) {
                const size_t previous = left - 1;
                if (less(previous, low)) {
                    --left;
                    continue;
                }
                if (less(low, previous))
                    break;
                --low;
                if (low != previous)
                    swap(low, previous);
                --left;
            }
            if (left == first && right == last)
                return {low, high};
            if (left == first) {
                if (high != right)
                    swap(low, high);
                ++high;
                swap(low, right);
                ++low;
                ++right;
            } else if (right == last) {
                --left;
                --low;
                if (left != low)
                    swap(left, low);
                --high;
                swap(low, high);
            } else {
                --left;
                swap(right, left);
                ++right;
            }
        }
    }
    void insertion(size_t first, size_t last) {
        for (size_t i = first + 1; i < last; ++i) {
            size_t value = order_[i], hole = i;
            while (first < hole && before(value, order_[hole - 1])) {
                order_[hole] = order_[hole - 1];
                --hole;
            }
            order_[hole] = value;
        }
    }
    void heap_adjust(size_t first, size_t hole, size_t count, size_t value) {
        const size_t top = hole;
        size_t child = hole * 2 + 2;
        while (child < count) {
            if (before(order_[first + child], order_[first + child - 1]))
                --child;
            order_[first + hole] = order_[first + child];
            hole = child;
            child = hole * 2 + 2;
        }
        if (child == count) {
            order_[first + hole] = order_[first + child - 1];
            hole = child - 1;
        }
        while (hole > top) {
            const size_t parent = (hole - 1) / 2;
            if (!before(order_[first + parent], value))
                break;
            order_[first + hole] = order_[first + parent];
            hole = parent;
        }
        order_[first + hole] = value;
    }
    void sort(size_t first, size_t last, size_t ideal) {
        while (last - first > 32 && ideal) {
            const auto [low, high] = partition(first, last);
            ideal = ideal / 2 + (ideal / 2) / 2;
            if (low - first < last - high) {
                sort(first, low, ideal);
                first = high;
            } else {
                sort(high, last, ideal);
                last = low;
            }
        }
        if (last - first <= 32) {
            if (last > first)
                insertion(first, last);
        } else {
            const size_t count = last - first;
            for (size_t i = count / 2; i > 0; --i)
                heap_adjust(first, i - 1, count, order_[first + i - 1]);
            for (size_t n = count; n > 1; --n) {
                const size_t value = order_[first + n - 1];
                order_[first + n - 1] = order_[first];
                heap_adjust(first, 0, n - 1, value);
            }
        }
    }
    const std::vector<float> &keys_;
    std::vector<size_t> order_;
};
} // namespace

std::vector<size_t> formation_slot_order(const std::vector<float> &keys) {
    return SlotOrder(keys).run();
}

std::vector<FormationPlacement>
assign_formation_slots(const std::vector<Vector3> &members,
                       const std::vector<FormationSlot> &slots,
                       const Quaternion &orientation, float spacing,
                       float largest_footprint) {
    std::vector<FormationPlacement> result;
    if (members.empty() || slots.empty())
        return result;
    Vector3 centre{}, slot_centre{};
    for (const auto &p : members) {
        centre.x += p.x;
        centre.z += p.z;
    }
    const float inverse_members = 1.f / static_cast<float>(members.size());
    centre.x *= inverse_members;
    centre.z *= inverse_members;
    std::vector<Vector3> offsets;
    float min_x = std::numeric_limits<float>::max(), max_x = -min_x;
    float min_z = min_x, max_z = max_x;
    for (const auto &slot : slots) {
        auto p = quat_rotate(
            orientation, {slot.offset.x * spacing, 0, slot.offset.z * spacing});
        p.x *= largest_footprint + 2;
        p.z *= largest_footprint + 2;
        offsets.push_back(p);
        slot_centre.x += p.x;
        slot_centre.z += p.z;
        min_x = std::min(min_x, p.x);
        max_x = std::max(max_x, p.x);
        min_z = std::min(min_z, p.z);
        max_z = std::max(max_z, p.z);
    }
    const float inverse_slots = 1.f / static_cast<float>(slots.size());
    slot_centre.x *= inverse_slots;
    slot_centre.z *= inverse_slots;
    const float extent = std::max({2.f, max_x - min_x, max_z - min_z});
    std::vector<float> keys;
    for (const auto &slot : slots) {
        const float x = slot.offset.x - slots.front().offset.x;
        const float z = slot.offset.z - (extent + slots.front().offset.z);
        keys.push_back(x * x + z * z);
    }
    std::vector<bool> assigned(members.size(), false);
    for (size_t s : formation_slot_order(keys)) {
        const float x = centre.x + offsets[s].x - slot_centre.x;
        const float z = centre.z + offsets[s].z - slot_centre.z;
        float best = std::numeric_limits<float>::max();
        size_t chosen = members.size();
        for (size_t m = 0; m < members.size(); ++m) {
            if (assigned[m] || std::find(slots[s].eligible_members.begin(),
                                         slots[s].eligible_members.end(),
                                         m) == slots[s].eligible_members.end())
                continue;
            const float dx = x - members[m].x, dz = z - members[m].z;
            const float distance = std::sqrt(dx * dx + dz * dz);
            if (distance < best) {
                best = distance;
                chosen = m;
            }
        }
        if (chosen == members.size())
            continue;
        assigned[chosen] = true;
        result.push_back({chosen, s, offsets[s], slots[s].row});
    }
    return result;
}
} // namespace osc::sim
