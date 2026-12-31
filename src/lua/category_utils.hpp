#pragma once

#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/side.hpp"

struct lua_State;

namespace osc {
class CategorySet;
} // namespace osc

namespace osc::sim {
class Entity;
} // namespace osc::sim

namespace osc::lua {

/// Whose scripts run in this state, for the numbers that its categories get. Before it makes the
/// first one; without it they are the match's.
void set_category_side(lua_State* L, Side side);

/// The operators of categories, kept in the registry under `osc_category_mt`. Safe to call
/// again.
void install_category_metatable(lua_State* L);

/// Pushes a category by its name, as `categories.TECH2`. Userdata and no table, because the
/// scripts test for that. Each object has a metatable of its own with its fields and the
/// operators, since Lua 5.0 does not look for operators through __index.
void push_category_name(lua_State* L, const char* name);

/// `op` is "union", "intersection" or "difference".
void push_category_op(lua_State* L, const char* op, int left_idx,
                      int right_idx);

/// A category object, or a table with the same fields, which tests make by hand.
bool is_category(lua_State* L, int idx);

/// Or nil. For an object as for a table.
void push_category_field(lua_State* L, int idx, const char* key);

/// `cat_idx` may be a name, a category or a tree of them.
bool unit_matches_category(lua_State* L, int cat_idx,
                           const std::unordered_set<std::string>& unit_cats);
/// Looked up and not worked out: the one that a unit's categories() take.
bool unit_matches_category(lua_State* L, int cat_idx, const CategorySet& unit_cats);

/// For any entity. A projectile's categories are in its blueprint. ALLPROJECTILES is every
/// projectile and ALLUNITS every unit; a prop is in neither (exe 0x0052f781, 0x0052f7b8,
/// 0x0052f618).
bool entity_matches_category(lua_State* L, int cat_idx,
                             const sim::Entity& entity);

/// The same of a blueprint named by its id.
enum class CategoryOf { Unit, Projectile, Other };
bool blueprint_matches_category(lua_State* L, int cat_idx, const std::string& bp_id,
                                CategoryOf kind);

/// For a blueprint's categories, without a unit.
bool categories_match(lua_State* L, int cat_idx,
                      const std::unordered_set<std::string>& cats);
bool categories_match(lua_State* L, int cat_idx, const CategorySet& cats);

/// The categories of a loaded blueprint, its own id among them (exe 0x0052f4d0). Empty for an
/// unknown one.
std::unordered_set<std::string> blueprint_categories(lua_State* L,
                                                     const std::string& bp_id);

/// Pushes the category that a string of the game means (exe 0x0055bdc0), as ParseEntityCategory
/// does: ',' is either and a space is both. A name that no blueprint has is passed over, and
/// there are no other operators.
void push_parsed_category(lua_State* L, const char* text);

/// ParseEntityCategory(text), of the sim and of the interface. What is no text is an error
/// and no category without anybody in it (exe 0x00760e8a, 0x008bf930, FAF 0x00759904).
int parse_entity_category(lua_State* L);
/// The same as names: any of the parts, each with all of its names.
std::vector<std::vector<std::string>> parsed_category(lua_State* L, const char* text);

/// Push what `category_expression` below wrote: names, + - * and parentheses.
void push_category_expression(lua_State* L, const char* expr);

/// Does Economy.BuildableCategory of blueprint `builder` name something with
/// these categories?
bool blueprint_builds(lua_State* L, const std::string& builder,
                      const std::unordered_set<std::string>& cats);

/// The category as text, which push_category_expression reads back; "" for what is none. Fully
/// in parentheses, so that the same category gives the same text.
std::string category_expression(lua_State* L, int idx);

/// Goes through (restricted, expression) in order; the last that matches decides. See
/// sim/build_restrictions.hpp.
bool restriction_ops_match(
    lua_State* L, const std::vector<std::pair<bool, std::string>>& ops,
    const std::unordered_set<std::string>& cats);

/// The same as one category for the scripts. False and nothing pushed when there is no
/// restriction.
bool push_restriction_expression(
    lua_State* L, const std::vector<std::pair<bool, std::string>>& ops);

} // namespace osc::lua
