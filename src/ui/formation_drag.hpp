#pragma once

#include "core/types.hpp"
#include "core/math_types.hpp"
#include <memory>
#include <string>
#include <vector>

struct lua_State;
namespace osc::sim { class SimState; struct UnitCommand; }
namespace osc::ui {

struct FormationPreviewLocation {
    u32 entity_id;
    Vector3 position;
    Vector3 authored_position;
};

// Only on this computer: nothing of it is in the simulation until the button is let go of.
class FormationDrag {
public:
    FormationDrag();
    ~FormationDrag();
    void begin(sim::UnitCommand command, std::vector<u32> members, i32 army,
               int button, bool append, double now,
               std::vector<std::string> choices = {});
    void cycle(double now);
    void update(lua_State* ui_L, const sim::SimState& sim, Vector3 cursor,
                double now);
    void cancel();
    bool active() const { return button_ >= 0; }
    bool visible() const { return ready_ && !locations_.empty(); }
    int button() const { return button_; }
    i32 army() const { return army_; }
    bool append() const { return append_; }
    const sim::UnitCommand& command() const;
    f32 heading() const;
    const std::vector<u32>& members() const { return members_; }
    const std::vector<FormationPreviewLocation>& locations() const {
        return locations_;
    }
    bool ready() const { return ready_; }
private:
    std::unique_ptr<sim::UnitCommand> command_;
    std::vector<u32> members_;
    std::vector<u32> layout_members_;
    std::vector<std::string> choices_;
    std::vector<FormationPreviewLocation> locations_;
    Vector3 last_direction_point_{};
    double began_ = 0;
    i32 army_ = -1;
    int button_ = -1;
    bool append_ = false;
    bool ready_ = false;
    bool layout_dirty_ = true;
};
} // namespace osc::ui
