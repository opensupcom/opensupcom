#include "lua/init_loader.hpp"
#include "lua/loader_trace.hpp"
#include "lua/lua_state.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/blueprint_bindings.hpp"
#include "core/log.hpp"
#include "vfs/virtual_file_system.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/zip_mount.hpp"
#include "blueprints/blueprint_store.hpp"
#include "scripts/game.hpp"

#include <algorithm>
#include <filesystem>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

namespace {

/// The installation itself, or the font folder in it. Not an archive: a mod can come as one.
bool is_game_folder(const std::filesystem::path& dir,
                    const std::filesystem::path& fa_path) {
    std::error_code ec;
    return !fa_path.empty() &&
           (std::filesystem::equivalent(dir, fa_path, ec) ||
            std::filesystem::equivalent(dir, fa_path / "fonts", ec));
}

void report_mounted_game_tree(const std::filesystem::path& faf_data_path) {
    // The log says which copy of the game this is, by the size of units.nx2: there may be
    // several on one computer.
    namespace fs = std::filesystem;
    std::error_code ec;
    if (faf_data_path.empty()) return;
    const fs::path units = faf_data_path / "gamedata" / "units.nx2";
    if (!fs::exists(units, ec)) return;   // vanilla-only run: nothing to name
    const auto bytes = fs::file_size(units, ec);
    if (ec) return;
    spdlog::info("game tree: {} (units.nx2 {} bytes)", units.parent_path().string(),
                 static_cast<unsigned long long>(bytes));
}

/// Whether the global `name` is a folder that is here.
bool names_a_folder(lua_State* L, const char* name) {
    lua_getglobal(L, name);
    const char* folder = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
    std::error_code ec;
    const bool here = folder && *folder && std::filesystem::is_directory(folder, ec);
    lua_pop(L, 1);
    return here;
}

/// The dofile of the init file, with the shipped one as upvalue 1. FAF's init file runs ../fa_path.lua, where
/// FAF's client writes what the original needs to know. OpenSupcom writes nothing there: it has the folder of
/// the game in its own settings, and puts it in here. All else counts as it stands, but for a folder of maps
/// that is not on this computer. The file may be missing, or half written, for the client can be at work.
int l_dofile_of_init(lua_State* L) {
    lua_settop(L, 1);
    bool of_client = false;
    if (const char* asked = lua_isstring(L, 1) ? lua_tostring(L, 1) : nullptr) {
        std::string path(asked);
        std::replace(path.begin(), path.end(), '\\', '/');
        of_client = path.ends_with("/fa_path.lua");
        if (of_client) {
            lua_pushstring(L, path.c_str());
            lua_replace(L, 1);
        }
    }
    if (!of_client) {
        lua_pushvalue(L, lua_upvalueindex(1));
        lua_insert(L, 1);
        lua_call(L, 1, LUA_MULTRET);
        return lua_gettop(L);
    }

    lua_getglobal(L, "fa_path");           // at 2: ours
    lua_getglobal(L, "custom_vault_path"); // at 3: where we have found one
    std::error_code ec;
    if (!std::filesystem::exists(lua_tostring(L, 1), ec)) {
        spdlog::info("[init] There is no {}; the game is where our settings say", lua_tostring(L, 1));
        return 0;
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 1);
    if (lua_pcall(L, 1, 0, 0) != 0) {
        spdlog::warn("[init] {} is not read to its end: {}", lua_tostring(L, 1),
                     lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
    }
    if (lua_isstring(L, 2) && lua_strlen(L, 2) > 0) {
        lua_pushvalue(L, 2);
        lua_setglobal(L, "fa_path");
    }
    if (!names_a_folder(L, "custom_vault_path")) {
        lua_getglobal(L, "custom_vault_path");
        if (lua_isstring(L, -1) && !lua_equal(L, -1, 3))
            spdlog::warn("[init] {} names '{}' for maps, and there is no such folder here; it stays: {}",
                         lua_tostring(L, 1), lua_tostring(L, -1), lua_isstring(L, 3) ? lua_tostring(L, 3) : "none");
        lua_pushvalue(L, 3);
        lua_setglobal(L, "custom_vault_path");
    }
    return 0;
}

void keep_our_folders(lua_State* L) {
    lua_getglobal(L, "dofile");
    lua_pushcclosure(L, l_dofile_of_init, 1);
    lua_setglobal(L, "dofile");
}

} // namespace

Result<void> InitLoader::execute_init(LuaState& state,
                                        const InitConfig& config,
                                        vfs::VirtualFileSystem& vfs) {
    register_init_bindings(state);
    if (!config.user_dir.empty()) {
        std::error_code ec;
        fs::create_directories(config.user_dir, ec);
        lua_pushstring(state.raw(), "__osc_user_dir");
        lua_pushstring(state.raw(), config.user_dir.string().c_str());
        lua_rawset(state.raw(), LUA_REGISTRYINDEX);
    }

    auto init_dir = config.init_file.parent_path().string();
    std::replace(init_dir.begin(), init_dir.end(), '\\', '/');
    state.set_global_string("InitFileDir", init_dir.c_str());

    keep_our_folders(state.raw());
    auto fa_path_str = config.fa_path.string();
    std::replace(fa_path_str.begin(), fa_path_str.end(), '\\', '/');
    state.set_global_string("fa_path", fa_path_str.c_str());

    state.set_global_string("ClientVersion",
                            (std::string("OpenSupcom ") + osc::log::version()).c_str());
    state.set_global_string("GameVersion", "3831");
    state.set_global_string("GameType", "faf");

    // Where downloaded maps and mods are: <data>/user/My Games/Gas Powered Games/Supreme
    // Commander Forged Alliance if that exists, else the data folder itself if it has maps,
    // else nowhere, and then the log says so.
    if (!config.faf_data_path.empty()) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path user_vault =
            config.faf_data_path /
            "user/My Games/Gas Powered Games/Supreme Commander Forged "
            "Alliance";
        const fs::path root_maps = config.faf_data_path / "maps";
        std::filesystem::path chosen;
        if (fs::is_directory(user_vault, ec)) {
            chosen = user_vault;
        } else if (fs::is_directory(root_maps, ec)) {
            chosen = config.faf_data_path;
        } else {
            // No error: a player who has downloaded nothing has none.
            spdlog::warn(
                "[vault] no downloadable-content vault under '{}': probed "
                "'{}' and '{}' and neither exists. Downloaded maps and mods "
                "will NOT mount.",
                config.faf_data_path.string(), user_vault.string(),
                root_maps.string());
        }
        if (!chosen.empty()) {
            auto vault_path = chosen.string();
            std::replace(vault_path.begin(), vault_path.end(), '\\', '/');
            state.set_global_string("custom_vault_path", vault_path.c_str());
        }
    }

    spdlog::info("Executing init file: {}", config.init_file.string());

    auto result = state.do_file(config.init_file);
    if (!result) {
        return Error("Failed to execute init file: " + result.error().message);
    }

    auto vfs_result = build_vfs_from_path_table(state.raw(), vfs, config.fa_path);
    report_mounted_game_tree(config.faf_data_path);
    if (!vfs_result) return vfs_result;

    return {};
}

Result<void> InitLoader::build_vfs_from_path_table(
    lua_State* L, vfs::VirtualFileSystem& vfs, const fs::path& fa_path) {
    // An init file can have found another copy of the game than the one we were started with.
    lua_getglobal(L, "fa_path");
    const fs::path script_fa_path = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);

    lua_getglobal(L, "path");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return Error("'path' global is not a table after init.lua execution");
    }

    int count = 0;
    int vault_maps = 0;
    for (int i = 1;; i++) {
        lua_rawgeti(L, -1, i);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            break;
        }

        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }

        lua_pushstring(L, "dir");
        lua_gettable(L, -2);
        const char* dir = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;

        lua_pushstring(L, "mountpoint");
        lua_gettable(L, -3);
        const char* mountpoint =
            lua_isstring(L, -1) ? lua_tostring(L, -1) : "/";

        if (dir) {
            std::string dir_str(dir);
            std::string mp_str(mountpoint);

            std::replace(dir_str.begin(), dir_str.end(), '\\', '/');

            fs::path dir_path(dir_str);
            std::error_code ec;

            if (fs::exists(dir_path, ec)) {
                std::string ext_lower = dir_path.extension().string();
                std::transform(ext_lower.begin(), ext_lower.end(),
                               ext_lower.begin(),
                               [](unsigned char c) { return std::tolower(c); });

                if (ext_lower == ".scd" || ext_lower == ".nx2" ||
                    ext_lower == ".nx5" || ext_lower == ".zip") {
                    vfs.mount(mp_str,
                              std::make_unique<vfs::ZipMount>(dir_path));
                } else if (fs::is_directory(dir_path, ec)) {
                    vfs.mount(mp_str,
                              std::make_unique<vfs::DirectoryMount>(dir_path),
                              is_game_folder(dir_path, fa_path) ||
                                  is_game_folder(dir_path, script_fa_path));
                } else {
                    spdlog::warn("Skipping unknown mount type: {}", dir_str);
                }
                count++;
                // Counted, so that the log shows if no map was mounted.
                if (mp_str.rfind("/maps/", 0) == 0 && mp_str.size() > 6) {
                    vault_maps++;
                    spdlog::info("[vault] mounted map: {} -> {}",
                                 dir_str, mp_str);
                }
            } else {
                spdlog::debug("Mount path does not exist, skipping: {}",
                              dir_str);
            }
        }

        lua_pop(L, 3); // pop dir, mountpoint, entry table
    }

    lua_pop(L, 1); // pop path table

    spdlog::info("VFS: {} mount points active", count);
    spdlog::info("[vault] vault maps mounted: {}", vault_maps);
    return {};
}

Result<void> InitLoader::load_blueprints(
    LuaState& state, const vfs::VirtualFileSystem& vfs,
    blueprints::BlueprintStore& store) {
    state.set_vfs(const_cast<vfs::VirtualFileSystem*>(&vfs));
    state.set_blueprint_store(&store);

    register_blueprint_bindings(state);
    register_blueprint_store_bindings(state);

    // The rules are loaded by the game's own /lua/RuleInit.lua, as in retail (exe 0x0052ff8e),
    // and the two games load different files there. These come first because our own code needs
    // them before globalInit.lua runs.
    const char* system_files[] = {
        "/lua/RuleInit.lua",
        "/lua/system/class.lua",
        "/lua/system/import.lua",
    };

    spdlog::info("Loading the game rules...");

    for (const char* file : system_files) {
        // Loads of the engine, not of a script.
        osc::lua::set_next_load_role(osc::lua::LoadRole::EnginePreload, "");
        auto data = vfs.read_file(file);
        if (!data) {
            return Error("Required system file not found in VFS: " +
                         std::string(file));
        }

        std::string chunk_name = std::string("@") + file;
        auto result =
            state.do_buffer(data->data(), data->size(), chunk_name.c_str());
        if (!result) {
            spdlog::error("Failed to load {}: {}", file,
                          result.error().message);
            return Error("Failed to load system file " + std::string(file) +
                         ": " + result.error().message);
        }
        spdlog::info("  Loaded: {}", file);
        // import is there from now on.
        if (std::string(file) == "/lua/system/import.lua")
            osc::lua::install_import_trace(state.raw());
    }

    // The scripts read __blueprints.
    store.expose_to_lua(state.raw());

    if (auto error = scripts::run(state.raw(), scripts::game::categories_hash, 1)) {
        spdlog::warn("CategoriesHash compat pass failed: {}", *error);
    } else {
        spdlog::info("CategoriesHash compat: patched {} blueprints from Categories arrays",
                     static_cast<int>(lua_tonumber(state.raw(), -1)));
        lua_pop(state.raw(), 1);
    }

    store.log_statistics();

    return {};
}

} // namespace osc::lua
