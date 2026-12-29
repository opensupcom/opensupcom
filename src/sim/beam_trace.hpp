#pragma once

#include "core/types.hpp"
#include <functional>
#include <map>
#include <string>
#include <vector>

struct lua_State;
namespace osc::sim {
class Unit;
class IEffect;
class EntityRegistry;
class IEffectRegistry;

// An observer for logs. Its tokens tell apart two engagements with the same builder and target.
class BeamTrace {
public:
    using Sink = std::function<void(const std::string&)>;
    explicit BeamTrace(bool enabled = false, Sink sink = {});
    bool enabled() const { return enabled_; }
    void begin(const Unit& builder, u32 tick);
    void end(const Unit& builder, u32 tick);
    void created(const IEffect& effect, const EntityRegistry& entities,
                 u32 tick, lua_State* L);
    void destroyed(const IEffect& effect, u32 tick, lua_State* L);
    void poll(IEffectRegistry& effects, const EntityRegistry& entities, u32 tick);
private:
    struct Task {
        u32 builder = 0, target = 0, guard = 0, command = 0;
        u64 token = 0;
        std::string order;
    };
    struct Record {
        std::string label;
        std::vector<Task> owners;
        bool post_end_reported = false;
    };
    static std::string task_label(const Task& task);
    void emit(const std::string& text) const;
    bool enabled_;
    Sink sink_;
    u64 next_token_ = 1;
    std::map<u32, Task> active_;
    std::map<u32, Record> records_;
};
} // namespace osc::sim
