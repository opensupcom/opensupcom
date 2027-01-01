#include "lua/category_utils.hpp"
#include "core/category_index.hpp"
#include "lua/lua_shape.hpp"
#include "sim/entity.hpp"

#include <cctype>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

/// Against endless nesting. It has to be generous: an army's build restrictions come as one
/// deep tree, and beyond the limit a term would count as false.
static constexpr int kMaxCategoryDepth = 512;

// -- The category object --
// Userdata and no table, because the scripts test for that. See the header.

namespace {

const char* const kCategoryMetamethods[] = {"__add", "__sub", "__mul",
                                            "__tostring"};

int category_compound(lua_State* L, const char* op);
int category_add(lua_State* L)  { return category_compound(L, "union"); }
int category_sub(lua_State* L)  { return category_compound(L, "difference"); }
int category_mul(lua_State* L)  { return category_compound(L, "intersection"); }

int category_tostring(lua_State* L) {
    push_category_field(L, 1, "__name");
    if (lua_isstring(L, -1)) return 1;
    lua_pop(L, 1);
    lua_pushstring(L, "EntityCategory");
    return 1;
}

int category_compound(lua_State* L, const char* op) {
    push_category_op(L, op, 1, 2);
    return 1;
}

/// What the userdata holds: the number of its expression in the index of its side, so that its
/// fields need not be read for every unit; 0 when an operand is a table made by hand. `self` tells
/// it from the userdata of others.
struct CategoryTag {
    const CategoryTag* self;
    CategoryIndex* index;
    u32 expression;
};

constexpr const char* kCategoryIndex = "osc_category_index";

CategoryIndex& index_of(lua_State* L) {
    lua_pushstring(L, kCategoryIndex);
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* index = static_cast<CategoryIndex*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return index ? *index : CategoryIndex::of(Side::Match);
}

const CategoryTag* category_tag(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TUSERDATA) return nullptr;
    const auto* tag = static_cast<const CategoryTag*>(lua_touserdata(L, idx));
    return tag && tag->self == tag ? tag : nullptr;
}

u32 expression_of(lua_State* L, int idx, CategoryIndex& index) {
    if (lua_type(L, idx) == LUA_TSTRING)
        return index.name({lua_tostring(L, idx), lua_strlen(L, idx)});
    const auto* tag = category_tag(L, idx);
    return tag ? tag->expression : 0;
}

/// Makes the table of fields on the stack the metatable of a new category object, with the
/// operators added.
void box_fields_as_category(lua_State* L, CategoryIndex& index, u32 expression) {
    lua_pushstring(L, "osc_category_mt");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isnil(L, -1)) { // a test may use a state that was not set up in full
        lua_pop(L, 1);
        install_category_metatable(L);
        lua_pushstring(L, "osc_category_mt");
        lua_rawget(L, LUA_REGISTRYINDEX);
    }
    if (lua_istable(L, -1)) {
        for (const char* k : kCategoryMetamethods) {
            lua_pushstring(L, k);
            lua_rawget(L, -2);      // fields, proto, proto[k]
            lua_pushstring(L, k);   // fields, proto, proto[k], k
            lua_insert(L, -2);      // fields, proto, k, proto[k]
            lua_rawset(L, -4);      // fields[k] = proto[k]
        }
    }
    lua_pop(L, 1);                  // proto (or whatever was there)
    auto* tag = static_cast<CategoryTag*>(lua_newuserdata(L, sizeof(CategoryTag))); // fields, ud
    tag->self = tag;
    tag->index = &index;
    tag->expression = expression;
    lua_pushvalue(L, -2);           // fields, ud, fields
    lua_setmetatable(L, -2);        // fields, ud
    lua_remove(L, -2);              // ud
}

} // namespace

void set_category_side(lua_State* L, Side side) {
    lua_pushstring(L, kCategoryIndex);
    lua_pushlightuserdata(L, &CategoryIndex::of(side));
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void install_category_metatable(lua_State* L) {
    lua_pushstring(L, "osc_category_mt");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) { lua_pop(L, 1); return; }   // already installed
    lua_pop(L, 1);
    set_category_side(L, index_of(L).side()); // written down, or each question would make the key anew

    lua_newtable(L);
    lua_pushstring(L, "__add");      lua_pushcfunction(L, category_add);
    lua_rawset(L, -3);
    lua_pushstring(L, "__sub");      lua_pushcfunction(L, category_sub);
    lua_rawset(L, -3);
    lua_pushstring(L, "__mul");      lua_pushcfunction(L, category_mul);
    lua_rawset(L, -3);
    lua_pushstring(L, "__tostring"); lua_pushcfunction(L, category_tostring);
    lua_rawset(L, -3);

    lua_pushstring(L, "osc_category_mt");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pop(L, 1);
}

void push_category_name(lua_State* L, const char* name) {
    lua_newtable(L);
    lua_pushstring(L, "__name");
    lua_pushstring(L, name ? name : "");
    lua_rawset(L, -3);
    CategoryIndex& index = index_of(L);
    box_fields_as_category(L, index, index.name(name ? name : ""));
}

void push_category_op(lua_State* L, const char* op, int left_idx,
                      int right_idx) {
    if (left_idx < 0)  left_idx  = lua_gettop(L) + left_idx + 1;
    if (right_idx < 0) right_idx = lua_gettop(L) + right_idx + 1;
    lua_newtable(L);
    lua_pushstring(L, "__op");    lua_pushstring(L, op);
    lua_rawset(L, -3);
    lua_pushstring(L, "__left");  lua_pushvalue(L, left_idx);
    lua_rawset(L, -3);
    lua_pushstring(L, "__right"); lua_pushvalue(L, right_idx);
    lua_rawset(L, -3);
    using Op = CategoryIndex::Op;
    const std::string_view what = op;
    CategoryIndex& index = index_of(L);
    const u32 left = expression_of(L, left_idx, index), right = expression_of(L, right_idx, index);
    box_fields_as_category(L, index,
                           left == 0 || right == 0 ? 0
                           : index.combine(what == "union"          ? Op::Union
                                           : what == "intersection" ? Op::Intersection
                                                                    : Op::Difference,
                                           left, right));
}

void push_category_field(lua_State* L, int idx, const char* key) {
    if (idx < 0) idx = lua_gettop(L) + idx + 1;
    if (lua_istable(L, idx)) {
        lua_pushstring(L, key);
        lua_rawget(L, idx);
        return;
    }
    if (lua_type(L, idx) == LUA_TUSERDATA && lua_getmetatable(L, idx)) {
        lua_pushstring(L, key);
        lua_rawget(L, -2);
        lua_remove(L, -2);      // the metatable
        return;
    }
    lua_pushnil(L);
}

bool is_category(lua_State* L, int idx) {
    if (lua_istable(L, idx) || category_tag(L, idx)) return true;
    if (lua_type(L, idx) != LUA_TUSERDATA) return false;
    // A category has __name or __op; other userdata has neither.
    push_category_field(L, idx, "__name");
    const bool named = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (named) return true;
    push_category_field(L, idx, "__op");
    const bool compound = !lua_isnil(L, -1);
    lua_pop(L, 1);
    return compound;
}

/// `is_unit`: whether it is a unit or a unit's blueprint. ALLUNITS names every one of those and
/// nothing else.
static bool match_impl(lua_State* L, int cat_idx,
                        const std::unordered_set<std::string>& cats,
                        bool is_unit, int depth) {
    if (depth > kMaxCategoryDepth) return false;
    // Each level keeps two values on the stack.
    if (!lua_checkstack(L, 4)) return false;

    if (cat_idx < 0) cat_idx = lua_gettop(L) + cat_idx + 1;

    // Just a name: most scripts pass one.
    if (lua_type(L, cat_idx) == LUA_TSTRING) {
        const std::string name = lua_tostring(L, cat_idx);
        if (name == "ALLUNITS") return is_unit;
        return cats.count(name) > 0;
    }

    if (!is_category(L, cat_idx)) return false;

    push_category_field(L, cat_idx, "__name");
    if (lua_isstring(L, -1)) {
        std::string name = lua_tostring(L, -1);
        lua_pop(L, 1);
        if (name == "ALLUNITS") return is_unit;
        return cats.count(name) > 0;
    }
    lua_pop(L, 1);

    push_category_field(L, cat_idx, "__op");
    if (!lua_isstring(L, -1)) {
        lua_pop(L, 1);
        // A table that is no category. It matches nothing, and the log says so, for it is hard
        // to find otherwise.
        if (depth == 0 && lua_istable(L, cat_idx) &&
            table_has_entries(L, cat_idx)) {
            warn_bad_arg_at(L, "a category argument is not a category",
                            "expected a category name string, {__name=...}, "
                            "or {__op=...,__left=...,__right=...}");
        }
        return false;
    }
    std::string op = lua_tostring(L, -1);
    lua_pop(L, 1);

    push_category_field(L, cat_idx, "__left");
    int left_idx = lua_gettop(L);

    push_category_field(L, cat_idx, "__right");
    int right_idx = lua_gettop(L);

    bool result = false;
    if (op == "union") {
        result = match_impl(L, left_idx, cats, is_unit, depth + 1) ||
                 match_impl(L, right_idx, cats, is_unit, depth + 1);
    } else if (op == "intersection") {
        result = match_impl(L, left_idx, cats, is_unit, depth + 1) &&
                 match_impl(L, right_idx, cats, is_unit, depth + 1);
    } else if (op == "difference") {
        result = match_impl(L, left_idx, cats, is_unit, depth + 1) &&
                 !match_impl(L, right_idx, cats, is_unit, depth + 1);
    }

    lua_pop(L, 2); // pop left + right
    return result;
}

/// The same for what knows the number of its set, which every unit does.
static bool match_numbered(lua_State* L, int cat_idx, const CategorySet& cats,
                           bool is_unit) {
    if (const auto* tag = category_tag(L, cat_idx); tag && tag->expression != 0)
        return tag->index->matches(tag->expression, cats.number_in(*tag->index), is_unit);
    return match_impl(L, cat_idx, cats, is_unit, 0);
}

bool unit_matches_category(lua_State* L, int cat_idx,
                           const std::unordered_set<std::string>& unit_cats) {
    return match_impl(L, cat_idx, unit_cats, true, 0);
}

bool unit_matches_category(lua_State* L, int cat_idx, const CategorySet& unit_cats) {
    return match_numbered(L, cat_idx, unit_cats, true);
}

/// What its blueprint lists, and the two that every projectile has: ALLPROJECTILES and its own
/// id (exe 0x0052f790).
static std::unordered_set<std::string> projectile_categories(
    lua_State* L, const std::string& bp_id) {
    std::unordered_set<std::string> out{"ALLPROJECTILES"};
    if (!L || bp_id.empty()) return out;
    out.insert(bp_id);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return out; }
    lua_pushstring(L, bp_id.c_str());
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return out; }
    lua_pushstring(L, "Categories");
    lua_gettable(L, -2);
    if (lua_istable(L, -1)) {
        const int t = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, t) != 0) {
            if (lua_type(L, -1) == LUA_TSTRING)
                out.insert(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 3);
    return out;
}

bool entity_matches_category(lua_State* L, int cat_idx,
                             const sim::Entity& entity) {
    if (entity.is_projectile())
        return match_impl(L, cat_idx, projectile_categories(L, entity.blueprint_id()),
                          false, 0);
    return match_numbered(L, cat_idx, entity.categories(), entity.is_unit());
}

bool blueprint_matches_category(lua_State* L, int cat_idx, const std::string& bp_id,
                                CategoryOf kind) {
    return match_impl(L, cat_idx,
                      kind == CategoryOf::Projectile ? projectile_categories(L, bp_id)
                                                     : blueprint_categories(L, bp_id),
                      kind == CategoryOf::Unit, 0);
}

bool categories_match(lua_State* L, int cat_idx,
                      const std::unordered_set<std::string>& cats) {
    return match_impl(L, cat_idx, cats, true, 0);
}

bool categories_match(lua_State* L, int cat_idx, const CategorySet& cats) {
    return match_numbered(L, cat_idx, cats, true);
}

std::unordered_set<std::string> blueprint_categories(lua_State* L,
                                                     const std::string& bp_id) {
    std::unordered_set<std::string> out;
    if (!L || bp_id.empty()) return out;
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return out; }
    // The keys of __blueprints are in lower case.
    std::string key = bp_id;
    for (auto& ch : key) ch = static_cast<char>(std::tolower(
        static_cast<unsigned char>(ch)));
    lua_pushstring(L, key.c_str());
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return out; }
    const int bp_tbl = lua_gettop(L);
    // CategoriesHash if there is one, else Categories.
    lua_pushstring(L, "CategoriesHash");
    lua_rawget(L, bp_tbl);
    if (lua_istable(L, -1)) {
        const int hash_tbl = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, hash_tbl) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING)
                out.insert(lua_tostring(L, -2));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1); // hash value or non-table
    if (out.empty()) {
        lua_pushstring(L, "Categories");
        lua_rawget(L, bp_tbl);
        if (lua_istable(L, -1)) {
            const int cat_tbl = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, cat_tbl) != 0) {
                if (lua_type(L, -1) == LUA_TSTRING)
                    out.insert(lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 2); // __blueprints and the bp table
    out.insert(key);
    return out;
}

// -- Categories as text --
namespace {

/// The names that blueprints use, as a set on the stack; nil where none are loaded, and then
/// every name is taken. Made anew when __blueprints is another table.
void push_category_names(lua_State* L) {
    static constexpr const char* kNames = "osc_category_names";
    static constexpr const char* kSource = "osc_category_names_of";
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) {
        lua_settop(L, top);
        lua_pushnil(L);
        return;
    }
    const int blueprints = lua_gettop(L);
    lua_pushstring(L, kSource);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_rawequal(L, -1, blueprints)) {
        lua_settop(L, top);
        lua_pushstring(L, kNames);
        lua_rawget(L, LUA_REGISTRYINDEX);
        return;
    }
    lua_newtable(L);
    const int names = lua_gettop(L);
    const auto add = [&](int name) {
        lua_pushvalue(L, name);
        lua_pushboolean(L, 1);
        lua_rawset(L, names);
    };
    for (const char* every : {"ALLUNITS", "ALLPROJECTILES"}) {
        lua_pushstring(L, every);
        add(lua_gettop(L));
        lua_pop(L, 1);
    }
    lua_pushnil(L);
    while (lua_next(L, blueprints) != 0) {
        const int id = lua_gettop(L) - 1, blueprint = id + 1;
        if (lua_type(L, id) == LUA_TSTRING && lua_istable(L, blueprint)) {
            add(id);
            for (const char* field : {"CategoriesHash", "Categories"}) {
                lua_pushstring(L, field);
                lua_rawget(L, blueprint);
                if (lua_istable(L, -1)) {
                    const int list = lua_gettop(L);
                    lua_pushnil(L);
                    while (lua_next(L, list) != 0) {
                        // A set has them as keys, an array as values.
                        for (int at : {list + 1, list + 2})
                            if (lua_type(L, at) == LUA_TSTRING) add(at);
                        lua_settop(L, list + 1);
                    }
                }
                lua_settop(L, blueprint);
            }
        }
        lua_settop(L, id);
    }
    lua_pushstring(L, kNames);
    lua_pushvalue(L, names);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, kSource);
    lua_pushvalue(L, blueprints);
    lua_rawset(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, names);
    lua_replace(L, top + 1);
    lua_settop(L, top + 1);
}

struct Tok {
    enum Kind { Name, LParen, RParen, Comma, Plus, Minus, End } kind;
    std::string text;
};

std::vector<Tok> tokenize(const char* raw) {
    std::vector<Tok> out;
    std::string word;
    auto flush = [&] {
        if (!word.empty()) { out.push_back({Tok::Name, word}); word.clear(); }
    };
    for (const char* p = raw; *p; ++p) {
        char c = *p;
        switch (c) {
        case '(': flush(); out.push_back({Tok::LParen, "("}); break;
        case ')': flush(); out.push_back({Tok::RParen, ")"}); break;
        case ',': flush(); out.push_back({Tok::Comma, ","}); break;
        case '+': flush(); out.push_back({Tok::Plus, "+"}); break;
        case '-': flush(); out.push_back({Tok::Minus, "-"}); break;
        case '*': flush(); break; // retail also writes intersection as '*'
        case ' ': case '\t': case '\n': case '\r': flush(); break;
        default:
            word += c;
        }
    }
    flush();
    out.push_back({Tok::End, ""});
    return out;
}

/// Each parse_* leaves one category on the stack.
struct Parser {
    lua_State* L;
    const std::vector<Tok>& t;
    size_t pos = 0;

    const Tok& peek() const { return t[pos]; }
    void push_named(const std::string& n) {
        push_category_name(L, n.c_str());
    }
    void combine(const char* op) {
        push_category_op(L, op, -2, -1);
        lua_remove(L, -2); // right
        lua_remove(L, -2); // left
    }

    void atom() {
        if (peek().kind == Tok::LParen) {
            ++pos;
            expr();
            if (peek().kind == Tok::RParen) ++pos;
            return;
        }
        if (peek().kind == Tok::Name) { push_named(t[pos].text); ++pos; return; }
        // A stray operator: an empty name, which matches nothing.
        push_named("");
        if (peek().kind != Tok::End) ++pos;
    }

    /// A space binds tightest and means both.
    void product() {
        atom();
        while (peek().kind == Tok::Name || peek().kind == Tok::LParen) {
            atom();
            combine("intersection");
        }
    }

    void sum() {
        product();
        while (peek().kind == Tok::Plus || peek().kind == Tok::Minus) {
            const bool add = peek().kind == Tok::Plus;
            ++pos;
            product();
            combine(add ? "union" : "difference");
        }
    }

    void expr() {
        sum();
        while (peek().kind == Tok::Comma) {
            ++pos;
            sum();
            combine("union");
        }
    }
};

} // namespace

void push_category_expression(lua_State* L, const char* expr) {
    // An object with an empty name matches nothing and is still a category.
    if (!expr) { push_category_name(L, ""); return; }
    auto toks = tokenize(expr);
    if (toks.size() == 1) { push_category_name(L, ""); return; } // only End
    Parser p{L, toks};
    p.expr();
}

std::vector<std::vector<std::string>> parsed_category(lua_State* L, const char* text) {
    push_category_names(L);
    const int names = lua_gettop(L);
    const auto known = [&](const std::string& name) {
        if (!lua_istable(L, names)) return true;
        lua_pushstring(L, name.c_str());
        lua_rawget(L, names);
        const bool found = !lua_isnil(L, -1);
        lua_pop(L, 1);
        return found;
    };
    std::vector<std::vector<std::string>> any;
    std::istringstream parts(text ? text : "");
    for (std::string part; std::getline(parts, part, ',');) {
        std::vector<std::string> all;
        std::istringstream words(part);
        for (std::string word; std::getline(words, word, ' ');)
            if (!word.empty() && known(word)) all.push_back(word);
        if (!all.empty()) any.push_back(std::move(all));
    }
    lua_settop(L, names - 1);
    return any;
}

int parse_entity_category(lua_State* L) {
    const char* text = lua_tostring(L, 1);
    if (!text) return luaL_error(L, "attempt to use as string a %s value", lua_typename(L, lua_type(L, 1)));
    push_parsed_category(L, text);
    return 1;
}

void push_parsed_category(lua_State* L, const char* text) {
    push_category_names(L);
    const int names = lua_gettop(L);
    // The AI asks with the same few strings all the time, so the result is kept beside the
    // names.
    const bool keep = text && lua_istable(L, names);
    if (keep) {
        lua_rawgeti(L, names, 1);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_rawseti(L, names, 1);
        }
        lua_pushstring(L, text);
        lua_rawget(L, -2);
        if (!lua_isnil(L, -1)) {
            lua_replace(L, names);
            lua_settop(L, names);
            return;
        }
        lua_settop(L, names);
    }
    // Joins what lies at `at` and above it into one value there.
    const auto join = [&](const char* op, int at) {
        if (lua_gettop(L) == at) return;
        push_category_op(L, op, -2, -1);
        lua_replace(L, at);
        lua_settop(L, at);
    };
    for (const auto& all : parsed_category(L, text)) {
        const int part = lua_gettop(L) + 1;
        for (const auto& name : all) {
            push_category_name(L, name.c_str());
            join("intersection", part);
        }
        join("union", names + 1);
    }
    if (lua_gettop(L) == names) push_category_name(L, "");
    if (keep) {
        lua_rawgeti(L, names, 1);
        lua_pushstring(L, text);
        lua_pushvalue(L, names + 1);
        lua_rawset(L, -3);
        lua_pop(L, 1);
    }
    lua_remove(L, names);
}

bool blueprint_builds(lua_State* L, const std::string& builder,
                      const std::unordered_set<std::string>& cats) {
    const int top = lua_gettop(L);
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    for (const char* key : {"__blueprints", builder.c_str(), "Economy",
                            "BuildableCategory"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
    }
    bool builds = false;
    const int list = lua_gettop(L);
    const auto names = [&] {
        push_parsed_category(L, lua_tostring(L, -1));
        builds = categories_match(L, -1, cats);
        lua_settop(L, list);
    };
    if (list == top + 5 && lua_type(L, list) == LUA_TSTRING) names();
    if (list == top + 5 && lua_istable(L, list))
        for (int i = 1, n = luaL_getn(L, list); i <= n && !builds; ++i) {
            lua_rawgeti(L, list, i);
            if (lua_type(L, -1) == LUA_TSTRING) names();
            lua_settop(L, list);
        }
    lua_settop(L, top);
    return builds;
}

// -- Categories back to text, and restrictions --

namespace {

std::string serialize(lua_State* L, int idx, int depth) {
    if (depth > kMaxCategoryDepth) return "";
    if (idx < 0) idx = lua_gettop(L) + idx + 1;
    if (!lua_checkstack(L, 4)) return "";

    if (lua_type(L, idx) == LUA_TSTRING) return lua_tostring(L, idx);
    if (!is_category(L, idx)) return "";

    push_category_field(L, idx, "__name");
    if (lua_isstring(L, -1)) {
        std::string name = lua_tostring(L, -1);
        lua_pop(L, 1);
        return name;
    }
    lua_pop(L, 1);

    push_category_field(L, idx, "__op");
    if (!lua_isstring(L, -1)) { lua_pop(L, 1); return ""; }
    const std::string op = lua_tostring(L, -1);
    lua_pop(L, 1);

    const char* sym = op == "union"        ? " + "
                    : op == "intersection" ? " * "
                    : op == "difference"   ? " - "
                                           : nullptr;
    if (!sym) return "";

    push_category_field(L, idx, "__left");
    const std::string left = serialize(L, -1, depth + 1);
    lua_pop(L, 1);

    push_category_field(L, idx, "__right");
    const std::string right = serialize(L, -1, depth + 1);
    lua_pop(L, 1);

    if (left.empty() || right.empty()) return "";
    return "(" + left + sym + right + ")";
}

} // namespace

std::string category_expression(lua_State* L, int idx) {
    return serialize(L, idx, 0);
}

bool restriction_ops_match(
    lua_State* L, const std::vector<std::pair<bool, std::string>>& ops,
    const std::unordered_set<std::string>& cats) {
    // One expression after the other, not as a tree, so the depth does not grow with the number
    // of restrictions. The last one that matches decides.
    bool restricted = false;
    for (const auto& [restrict, expression] : ops) {
        push_category_expression(L, expression.c_str());
        const bool hit = match_impl(L, -1, cats, true, 0);
        lua_pop(L, 1);
        if (hit) restricted = restrict;
    }
    return restricted;
}

bool push_restriction_expression(
    lua_State* L, const std::vector<std::pair<bool, std::string>>& ops) {
    if (ops.empty()) return false;
    if (!lua_checkstack(L, 8)) return false;

    bool have = false;
    for (const auto& [restrict, expression] : ops) {
        push_category_expression(L, expression.c_str());
        if (!have) {
            if (!restrict) {
                lua_pop(L, 1);
                continue;
            }
            have = true;
            continue;
        }
        push_category_op(L, restrict ? "union" : "difference", -2, -1);
        lua_remove(L, -2); // term
        lua_remove(L, -2); // accumulated
    }
    return have;
}

} // namespace osc::lua
