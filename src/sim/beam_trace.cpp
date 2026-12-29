#include "sim/beam_trace.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "sim/ieffect.hpp"
#include <set>
#include <sstream>
#include <spdlog/spdlog.h>
extern "C" {
#include <lua.h>
}

namespace osc::sim {
namespace {
std::string stack(lua_State* L) {
    if (!L) return "(no Lua stack)";
    std::ostringstream out;
    lua_Debug frame{};
    for (int depth = 0; depth < 24 && lua_getstack(L, depth, &frame); ++depth) {
        if (lua_getinfo(L, "Sln", &frame))
            out << '\n' << frame.short_src << ':' << frame.currentline << ' '
                << (frame.name ? frame.name : "<anonymous>");
    }
    return out.str();
}
bool beam(const IEffect& fx) {
    return fx.type() == EffectType::BEAM_ENTITY_TO_ENTITY ||
           fx.type() == EffectType::ATTACHED_BEAM ||
           fx.type() == EffectType::BEAM_EMITTER;
}
} // namespace

BeamTrace::BeamTrace(bool enabled, Sink sink)
    : enabled_(enabled), sink_(std::move(sink)) {}

void BeamTrace::emit(const std::string& text) const {
    if (sink_) sink_(text);
    else spdlog::info("[beam-owner] {}", text);
}

std::string BeamTrace::task_label(const Task& task) {
    return "task=" + task.order + " token=" + std::to_string(task.token) +
        " builder=" + std::to_string(task.builder) +
        " target=" + std::to_string(task.target) +
        " guard=" + std::to_string(task.guard) +
        " command=" + std::to_string(task.command);
}

void BeamTrace::begin(const Unit& builder, u32 tick) {
    if (!enabled_) return;
    const auto& queue = builder.command_queue();
    const bool helps = !queue.empty() && queue.front().type == CommandType::Guard;
    Task task{builder.entity_id(), builder.task().target, helps ? queue.front().target_id : 0,
              queue.empty() ? 0 : queue.front().command_id, next_token_++,
              builder.task().build_order};
    active_[builder.entity_id()] = task;
    emit("begin tick=" + std::to_string(tick) + " " + task_label(task));
}

void BeamTrace::end(const Unit& builder, u32 tick) {
    if (!enabled_) return;
    const auto found = active_.find(builder.entity_id());
    if (found == active_.end()) return;
    emit("end tick=" + std::to_string(tick) + " " + task_label(found->second));
    active_.erase(found);
}

void BeamTrace::created(const IEffect& fx, const EntityRegistry& entities,
                        u32 tick, lua_State* L) {
    if (!enabled_ || !beam(fx)) return;
    Record record;
    record.label = "fx=" + std::to_string(fx.id()) + " path=" + fx.blueprint_path() +
        " source=" + std::to_string(fx.entity_id()) + "/" + std::to_string(fx.bone_index()) +
        " target=" + std::to_string(fx.target_entity_id()) + "/" +
        std::to_string(fx.target_bone_index());
    // The endpoint that builds, else the nearest of its creators that does, else whoever has
    // the target as build focus. Several matches stay candidates.
    std::set<u32> builders;
    for (const bool ancestry : {false, true}) {
        if (!builders.empty()) break;
        for (u32 endpoint : {fx.entity_id(), fx.target_entity_id()}) {
            std::set<u32> seen;
            for (u32 id = endpoint; id && seen.insert(id).second;) {
                if (active_.contains(id)) {
                    builders.insert(id);
                    break;
                }
                const auto* e = entities.find(id);
                if (!ancestry || !e || !e->is_unit()) break;
                id = static_cast<const Unit*>(e)->creator_id();
            }
        }
    }
    for (const auto& [id, task] : active_)
        if (builders.contains(id)) record.owners.push_back(task);
    std::string attribution = "endpoint/creator";
    if (record.owners.empty() && L) {
        // A FAF repair bot may have no creator, but its caller has the builder as an argument.
        // Compared by table identity through the raw API, so no metamethod runs.
        attribution = "lua-stack-candidate";
        std::set<u32> candidates;
        lua_Debug frame{};
        for (int depth = 0; depth < 24 && lua_getstack(L, depth, &frame); ++depth) {
            for (int local = 1; local <= 64; ++local) {
                if (!lua_getlocal(L, &frame, local)) break;
                if (lua_istable(L, -1)) {
                    for (const auto& [id, task] : active_) {
                        const auto* entity = entities.find(id);
                        if (!entity || entity->lua_table_ref() < 0) continue;
                        lua_rawgeti(L, LUA_REGISTRYINDEX, entity->lua_table_ref());
                        if (lua_rawequal(L, -1, -2)) candidates.insert(id);
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
        }
        for (u32 id : candidates) record.owners.push_back(active_.at(id));
    }
    if (record.owners.empty()) {
        attribution = "focus-candidate";
        for (const auto& [id, task] : active_)
            if (task.target == fx.entity_id() || task.target == fx.target_entity_id())
                record.owners.push_back(task);
    }
    std::string owners;
    for (const auto& task : record.owners) owners += " [" + task_label(task) + "]";
    if (owners.empty()) owners = " task=UNRESOLVED (creation stack follows)";
    record.label += " association=" + attribution + owners;
    emit("create tick=" + std::to_string(tick) + " " + record.label + stack(L));
    records_[fx.id()] = std::move(record);
}

void BeamTrace::destroyed(const IEffect& fx, u32 tick, lua_State* L) {
    if (!enabled_ || !beam(fx)) return;
    emit("Destroy tick=" + std::to_string(tick) + " fx=" + std::to_string(fx.id()) + stack(L));
}

void BeamTrace::poll(IEffectRegistry& effects, const EntityRegistry& entities, u32 tick) {
    if (!enabled_) return;
    for (auto it = active_.begin(); it != active_.end();) {
        const auto* e = entities.find(it->first);
        if (!e || e->destroyed()) {
            emit("owner-gone tick=" + std::to_string(tick) + " " + task_label(it->second));
            it = active_.erase(it);
        } else ++it;
    }
    for (auto it = records_.begin(); it != records_.end();) {
        auto& record = it->second;
        if (!effects.find(it->first)) {
            emit("gone tick=" + std::to_string(tick) + " " + record.label);
            it = records_.erase(it);
            continue;
        }
        bool ended = false;
        for (const auto& task : record.owners) {
            const auto owner = active_.find(task.builder);
            ended |= owner == active_.end() || owner->second.token != task.token;
        }
        if (ended && !record.post_end_reported) {
            emit("ALIVE_AFTER_TASK_END tick=" + std::to_string(tick) + " " + record.label);
            record.post_end_reported = true;
        }
        ++it;
    }
}
} // namespace osc::sim
