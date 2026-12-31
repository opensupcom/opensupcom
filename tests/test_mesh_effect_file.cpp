// The table of techniques against the game's own effects/mesh.fx: the render stage, parameter,
// environment and depth technique, and the states of each `pass`. We have them as rows.
// Whatever the file says is what the row must say, in vanilla and in the FAF that is installed.
#include <catch2/catch_test_macros.hpp>

#include "blueprints/technique_table.hpp"
#include "core/game_profile.hpp"
#include "renderer/terrain_technique.hpp"
#include "vfs/zip_mount.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace osc;
using namespace osc::blueprints;
namespace fs = std::filesystem;

namespace {

using Fields = std::map<std::string, std::string>;

struct FxTechnique {
    std::string name;        ///< abstractTechnique, or the technique's own
    int fidelity = -1;       ///< -1 = the same for every fidelity
    Fields annotations;
    std::vector<Fields> passes; ///< state -> value, keys in lower case
};

std::string lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\n") - first + 1);
}

/// Without comments, carriage returns and the DIRECT3D10 half.
std::string d3d9_text(const std::string& source) {
    std::string plain;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source.compare(i, 2, "//") == 0) {
            i = std::min(source.find('\n', i), source.size()) - 1;
        } else if (source.compare(i, 2, "/*") == 0) {
            i = std::min(source.find("*/", i + 2), source.size() - 2) + 1;
        } else if (source[i] != '\r') {
            plain += source[i];
        }
    }
    std::string out;
    std::vector<bool> kept;
    for (size_t at = 0; at < plain.size();) {
        const size_t end = std::min(plain.find('\n', at), plain.size());
        const std::string line = trimmed(plain.substr(at, end - at));
        at = end + 1;
        if (line.rfind("#ifdef", 0) == 0)
            kept.push_back(line.find("DIRECT3D10") == std::string::npos);
        else if (line.rfind("#if", 0) == 0) // #ifndef DIRECT3D10, #if 0, #if 1
            kept.push_back(line != "#if 0");
        else if (line.rfind("#else", 0) == 0) {
            REQUIRE(!kept.empty());
            kept.back() = !kept.back();
        } else if (line.rfind("#endif", 0) == 0) {
            REQUIRE(!kept.empty());
            kept.pop_back();
        }
        else if (std::all_of(kept.begin(), kept.end(), [](bool b) { return b; }))
            out += line + '\n';
    }
    return out;
}

/// `#define Name \ State = value; \ ...` of d3d9states.compat.
Fields state_macros(const std::string& source) {
    Fields macros;
    const std::string text = d3d9_text(source);
    for (size_t at = text.find("#define "); at != std::string::npos;
         at = text.find("#define ", at + 1)) {
        size_t end = text.find('\n', at);
        while (end != std::string::npos && text[end - 1] == '\\')
            end = text.find('\n', end + 1);
        std::string body = text.substr(at + 8, end - at - 8);
        std::replace(body.begin(), body.end(), '\\', ' ');
        const auto name_end = body.find_first_of(" \t\n(");
        if (name_end == std::string::npos || body[name_end] == '(') continue;
        macros[body.substr(0, name_end)] = body.substr(name_end);
    }
    return macros;
}

/// Every `key = value;`, optionally after a type name.
Fields assignments(const std::string& text) {
    Fields out;
    for (size_t at = 0;;) {
        const size_t end = text.find(';', at);
        if (end == std::string::npos) return out;
        const std::string statement = text.substr(at, end - at);
        at = end + 1;
        const size_t equals = statement.find('=');
        if (equals == std::string::npos) continue;
        std::string key = trimmed(statement.substr(0, equals));
        key = key.substr(key.find_last_of(" \t\n") + 1);
        std::string value = trimmed(statement.substr(equals + 1));
        std::erase(value, '"');
        out[lower(key)] = value;
    }
}

size_t closing_brace(const std::string& text, size_t open) {
    int depth = 0;
    for (size_t i = open; i < text.size(); ++i) {
        if (text[i] == '{') ++depth;
        if (text[i] == '}' && --depth == 0) return i;
    }
    return text.size();
}

std::vector<FxTechnique> parse_effect(const std::string& source,
                                      const Fields& macros) {
    const std::string text = d3d9_text(source);
    static const std::regex head(R"(\btechnique\s+(\w+)\s*)");
    static const std::regex state(
        R"(\b(?:AlphaState|DepthState|RasterizerState)\s*\(\s*(\w+)\s*\))");
    std::vector<FxTechnique> out;
    for (std::sregex_iterator it(text.begin(), text.end(), head), none;
         it != none; ++it) {
        FxTechnique technique;
        technique.name = (*it)[1];
        size_t at = static_cast<size_t>(it->position() + it->length());
        if (text[at] == '<') {
            // An environment is called "<aeon>", so skip what is quoted.
            size_t end = at + 1;
            for (bool quoted = false;
                 end < text.size() && (quoted || text[end] != '>'); ++end)
                if (text[end] == '"') quoted = !quoted;
            REQUIRE(end < text.size());
            technique.annotations = assignments(text.substr(at + 1, end - at - 1));
            at = text.find('{', end);
        }
        REQUIRE(text[at] == '{');
        const std::string body = text.substr(at, closing_brace(text, at) - at);
        for (size_t open = body.find('{', 1); open != std::string::npos;) {
            const size_t close = closing_brace(body, open);
            std::string pass = body.substr(open + 1, close - open - 1);
            std::smatch use;
            while (std::regex_search(pass, use, state)) {
                INFO(technique.name << " uses state " << use[1]);
                REQUIRE(macros.contains(use[1]));
                pass = use.prefix().str() + macros.at(use[1]) + use.suffix().str();
            }
            technique.passes.push_back(assignments(pass));
            open = body.find('{', close);
        }
        const auto& notes = technique.annotations;
        if (const auto f = notes.find("fidelity"); f != notes.end())
            technique.fidelity = f->second == "FIDELITY_HIGH"     ? 2
                                 : f->second == "FIDELITY_MEDIUM" ? 1
                                                                  : 0;
        if (const auto a = notes.find("abstracttechnique"); a != notes.end())
            technique.name = a->second;
        out.push_back(std::move(technique));
    }
    return out;
}

/// What the engine draws at full fidelity, by lower-case ShaderName. Techniques
/// without a render stage are the engine's own (depth, minimap, previews).
std::map<std::string, FxTechnique> drawn_techniques(
    const std::vector<FxTechnique>& all) {
    std::map<std::string, FxTechnique> out;
    for (const auto& technique : all) {
        const auto stage = technique.annotations.find("renderstage");
        if (stage == technique.annotations.end() || stage->second == "0")
            continue;
        auto [slot, added] = out.try_emplace(lower(technique.name), technique);
        if (!added && technique.fidelity > slot->second.fidelity)
            slot->second = technique;
    }
    return out;
}

std::string field(const Fields& fields, const char* key, const char* missing) {
    const auto found = fields.find(key);
    return found == fields.end() ? missing : found->second;
}

int stage_mask(const std::string& text) {
    static const std::map<std::string, int> bits{
        {"STAGE_DEPTH", STAGE_DEPTH},
        {"STAGE_REFLECTION", STAGE_REFLECTION},
        {"STAGE_PREEFFECT", STAGE_PRE_EFFECT},
        {"STAGE_POSTEFFECT", STAGE_POST_EFFECT},
        {"STAGE_PREWATER", STAGE_PRE_WATER},
        {"STAGE_POSTWATER", STAGE_POST_WATER}};
    int mask = 0;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('+', at), text.size());
        mask |= bits.at(trimmed(text.substr(at, end - at)));
        at = end + 1;
    }
    return mask;
}

/// "compile ps_2_a P( true, 0x80 )" -> "ps_2_a P(true,0x80)".
std::string program(const std::string& text) {
    const auto at = text.find("compile ");
    if (at == std::string::npos) return text;
    const std::string rest = trimmed(text.substr(at + 8));
    const auto space = rest.find(' ');
    std::string out = rest.substr(0, space + 1);
    for (const char c : rest.substr(space))
        if (!std::isspace(static_cast<unsigned char>(c))) out += c;
    return out;
}

/// Both move the four textures of a dome alike, and the second hands the normal on besides. FAF 3841 has given
/// up the first.
std::string dome_program(std::string call) {
    const std::string former = "FourUVTexShiftScaleVS";
    if (const auto at = call.find(former); at != std::string::npos) call.replace(at, former.size(), "ShieldNormalVS");
    return call;
}

/// The vertex programs that pass texcoord0 through ComputeScrolledTexcoord.
std::set<std::string> scrolling_programs(const std::string& source) {
    static const std::regex head(R"(^\w+\s+(\w+)\s*\()");
    std::set<std::string> out;
    std::string current;
    std::istringstream lines(d3d9_text(source));
    for (std::string line; std::getline(lines, line);) {
        std::smatch found;
        if (std::regex_search(line, found, head)) current = found[1];
        if (line.find("? ComputeScrolledTexcoord( texcoord0") !=
            std::string::npos)
            out.insert(current);
    }
    return out;
}

/// FAF's own programs for units and for what is being built. Not done yet; those rows are drawn
/// with vanilla's program and its cube.
bool faf_program(const Fields& pass) {
    return field(pass, "pixelshader", "").find(" PBR_") != std::string::npos;
}

/// Whether a pixel program is compiled with the soft edge of shadows: the one parameter that says
/// so is the third where the first two are about the texture or the fading, and else the first.
bool soft_shadows(const Fields& pass) {
    const std::string call = program(field(pass, "pixelshader", ""));
    std::vector<std::string> given;
    std::istringstream list(call.substr(call.find('(') + 1, call.rfind(')') - call.find('(') - 1));
    for (std::string one; std::getline(list, one, ',');) given.push_back(one);
    const bool third = std::regex_search(call, std::regex("NormalMappedPS|FadePS"));
    return given.size() > (third ? 2u : 0u) && given[third ? 2 : 0] == "true";
}

void compare(const TechniqueRecord& row, const FxTechnique& fx) {
    INFO("technique " << row.name);
    CHECK(row.render_stage ==
          stage_mask(field(fx.annotations, "renderstage", "0")));
    static const std::map<std::string, ParamRouting> routes{
        {"PARAM_UNUSED", ParamRouting::Default},
        {"PARAM_FRACTIONCOMPLETE", ParamRouting::FractionComplete},
        {"PARAM_FRACTIONHEALTH", ParamRouting::Health},
        {"PARAM_LIFETIME", ParamRouting::Lifetime},
        {"PARAM_AUXILIARY", ParamRouting::Auxiliary}};
    CHECK(row.parameter ==
          routes.at(field(fx.annotations, "parameter", "PARAM_UNUSED")));
    CHECK(row.depth_technique ==
          field(fx.annotations, "depthtechnique", "None"));
    if (std::none_of(fx.passes.begin(), fx.passes.end(), faf_program))
        CHECK(row.environment ==
              field(fx.annotations, "environment", "<default>"));

    REQUIRE(static_cast<size_t>(row.pass_count) == fx.passes.size());
    for (size_t i = 0; i < fx.passes.size(); ++i) {
        INFO("pass " << i);
        const Fields& is = fx.passes[i];
        const TechniquePass& ours = row.passes[i];
        if (!faf_program(is)) {
            CHECK(dome_program(ours.vertex) == dome_program(program(field(is, "vertexshader", ""))));
            CHECK(ours.pixel == program(field(is, "pixelshader", "")));
        }
        // What a pass leaves out is what the engine sets before every
        // technique (0x0092de80), the initial values of TechniquePass.
        const TechniquePass initial;
        const auto on = [&](const char* key, bool otherwise) {
            const std::string value = lower(field(is, key, ""));
            return value.empty() ? otherwise : value == "true";
        };
        PassBlend blend = initial.blend;
        if (on("alphablendenable", false)) {
            static const std::map<std::string, PassBlend> factors{
                {"SrcAlpha/InvSrcAlpha", PassBlend::Over},
                {"SrcAlpha/One", PassBlend::Add},
                {"One/InvSrcAlpha", PassBlend::Premul}};
            blend = factors.at(field(is, "srcblend", "?") + "/" +
                               field(is, "destblend", "?"));
        }
        CHECK(ours.blend == blend);
        const std::string mask = field(is, "colorwriteenable", "");
        CHECK(ours.color_write ==
              (mask.empty() ? initial.color_write
                            : std::stoi(mask, nullptr, 0)));
        PassDepth depth = PassDepth::ZOff;
        if (on("zenable", true)) {
            const std::string compare_with = field(is, "zfunc", "LessEqual");
            REQUIRE((compare_with == "Less" || compare_with == "LessEqual"));
            const bool less = compare_with == "Less";
            depth = on("zwriteenable", true)
                        ? (less ? PassDepth::ZLess : PassDepth::ZOn)
                        : (less ? PassDepth::ZLessTest : PassDepth::ZTest);
        }
        CHECK(ours.depth == depth);
        const std::string cull = field(is, "cullmode", "None");
        REQUIRE((cull == "None" || cull == "CW"));
        CHECK(ours.cull == (cull == "CW" ? PassCull::Cw : PassCull::NoCull));
        int alpha_ref = -1;
        if (on("alphatestenable", false)) {
            alpha_ref = std::stoi(field(is, "alpharef", "0"), nullptr, 0);
            CHECK(field(is, "alphafunc", "Greater") == "Greater");
        }
        CHECK(static_cast<int>(ours.alpha_ref) == alpha_ref);
        CHECK(ours.depth_bias == std::stof(field(is, "depthbias", "0")));
    }
}

std::string text_of(const vfs::ZipMount& archive, const std::string& path) {
    const auto data = archive.read_file(path);
    INFO("missing " << path);
    REQUIRE(data.has_value());
    return {data->begin(), data->end()};
}

/// Every `Shader = 'x'` / `ShaderName = "x"` in a blueprint or a script.
void collect_shader_names(const std::string& text, std::set<std::string>& out) {
    const std::string low = lower(text);
    const auto skip_space = [&](size_t at) {
        while (at < low.size() && std::isspace(static_cast<unsigned char>(low[at])))
            ++at;
        return at;
    };
    for (size_t at = low.find("shader"); at != std::string::npos;
         at = low.find("shader", at + 1)) {
        size_t next = at + 6;
        if (low.compare(next, 4, "name") == 0) next += 4;
        next = skip_space(next);
        if (next >= low.size() || low[next] != '=') continue;
        next = skip_space(next + 1);
        if (next >= low.size() || (low[next] != '\'' && low[next] != '"'))
            continue;
        const size_t end = low.find(low[next], next + 1);
        if (end == std::string::npos) return;
        out.insert(text.substr(next + 1, end - next - 1));
    }
}

std::set<std::string> shader_names(const fs::path& gamedata,
                                   const std::vector<std::string>& archives) {
    std::set<std::string> out;
    for (const auto& archive : archives) {
        INFO("archive " << archive);
        REQUIRE(fs::exists(gamedata / archive));
        const vfs::ZipMount zip(gamedata / archive);
        for (const char* pattern : {"*.bp", "*.lua"})
            for (const auto& path : zip.find_files("/", pattern))
                if (const auto data = zip.read_file(path))
                    collect_shader_names({data->begin(), data->end()}, out);
    }
    return out;
}

/// Only UI WorldMesh objects wear these, and no WorldMesh is drawn yet.
const std::set<std::string> kNoPresenter{"commandfeedback", "commandfeedback2",
                                         "rallypoint", "fakerings",
                                         "fakeringsnodepth"};

struct Game {
    const char* name;
    GameProfile profile;
    const char* path_variable;
    const char* effects;
    std::vector<std::string> content;
};
const Game kGames[] = {
    {"vanilla", GameProfile::VanillaExe, "OSC_FA_PATH", "effects.scd",
     {"units.scd", "projectiles.scd", "effects.scd", "env.scd", "meshes.scd",
      "lua.scd", "mohodata.scd"}},
    {"FAF", GameProfile::FafExe, "OSC_FAF_PATH", "effects.nx2",
     {"units.nx2", "projectiles.nx2", "effects.nx2", "env.nx2", "lua.nx2"}},
};

struct ProfileGuard {
    GameProfile saved = game_profile();
    ~ProfileGuard() { set_game_profile(saved); }
};

} // namespace

TEST_CASE("every technique row says what the game's own mesh.fx says",
          "[technique][corpus]") {
    const ProfileGuard guard;
    int compared = 0;
    std::string missing;
    for (const auto& game : kGames) {
        const char* root = std::getenv(game.path_variable);
        const fs::path gamedata = fs::path(root ? root : "") / "gamedata";
        if (!root || !fs::exists(gamedata / game.effects)) {
            missing += std::string(" ") + game.name + " (" +
                       game.path_variable + ")";
            continue;
        }
        INFO("game " << game.name);
        const vfs::ZipMount effects(gamedata / game.effects);
        const auto all = parse_effect(
            text_of(effects, "/effects/mesh.fx"),
            state_macros(text_of(effects, "/effects/d3d9states.compat")));
        const auto techniques = drawn_techniques(all);
        int at_medium = 0;
        for (const auto& technique : all) {
            if (technique.fidelity != 1 || technique.passes.empty() ||
                !technique.annotations.contains("fidelity"))
                continue;
            INFO("at medium " << technique.name);
            const bool faf = game.profile == GameProfile::FafExe;
            if (!find_technique(technique.name)) continue;
            CHECK(soft_shadows_at_medium(technique.name, faf) == soft_shadows(technique.passes[0]));
            ++at_medium;
        }
        CHECK(at_medium > 20);
        // The parser read the file, not a fragment of it.
        REQUIRE(techniques.size() > 40);
        const auto scrolling =
            scrolling_programs(text_of(effects, "/effects/mesh.fx"));
        REQUIRE(scrolling.contains("NormalMappedVS"));

        const auto names = shader_names(gamedata, game.content);
        REQUIRE(names.size() > 40);

        set_game_profile(game.profile);
        for (const auto* row :
             technique_rows(game.profile == GameProfile::FafExe)) {
            INFO("row " << row->name);
            CHECK(find_technique(row->name) == row);
            const auto fx = techniques.find(lower(row->name));
            if (fx == techniques.end()) {
                // An older FAF has not all that a newer one has. Then nothing in it asks for it.
                CHECK(game.profile == GameProfile::FafExe);
                CHECK(std::ranges::none_of(names, [&](const auto& name) { return lower(name) == lower(row->name); }));
                continue;
            }
            compare(*row, fx->second);
            for (size_t i = 0; i < static_cast<size_t>(row->pass_count); ++i) {
                const std::string call = program(
                    field(fx->second.passes[i], "vertexshader", ""));
                const auto at = call.find(' ') + 1;
                INFO("scrolls: " << call);
                CHECK(scrolls_texture(row->passes[i]) ==
                      scrolling.contains(call.substr(at, call.find('(') - at)));
            }
            ++compared;
        }

        for (const auto& name : names) {
            INFO("shipped ShaderName " << name);
            const auto* row = find_technique(name);
            // A name the file does not have resolves to nothing in retail too
            // (the engine sends TMeshShield to a technique `Shield`).
            if (!row) {
                CHECK_FALSE(techniques.contains(lower(name)));
                continue;
            }
            if (!kNoPresenter.contains(lower(row->name)))
                CHECK(material_family_is_implemented(row->material));
        }
    }
    if (!missing.empty())
        WARN("no game files to compare with:" << missing);
    if (compared == 0) SKIP("neither OSC_FA_PATH nor OSC_FAF_PATH has a mesh.fx");
}

TEST_CASE("the comparison itself notices a changed state",
          "[technique]") {
    // The parser over a made-up effect: annotations, a macro, a state spelled
    // out, the D3D10 half, and the higher of two fidelities.
    const Fields macros = state_macros(
        "#define AlphaState(p) p\n"
        "#define Blend_Over \\\n AlphaBlendEnable = true; \\\n"
        " SrcBlend = SrcAlpha; \\\n DestBlend = InvSrcAlpha; \\\n\n"
        "#define After 1\n");
    const auto drawn = drawn_techniques(parse_effect(
        "// technique Nothing { pass P0 { } }\n"
        "technique Low < int fidelity = FIDELITY_LOW;\n"
        " string abstractTechnique = \"Both\"; int renderStage = STAGE_DEPTH; >\n"
        "{ pass P0 { PixelShader = compile ps_2_0 LowPS( ); } }\n"
        "technique High < int fidelity = FIDELITY_HIGH;\n"
        " string abstractTechnique = \"Both\";\n"
        " int renderStage = STAGE_DEPTH + STAGE_PREWATER; >\n"
        "{ pass P0 { AlphaState( Blend_Over )\n"
        "#ifdef DIRECT3D10\n ZEnable = false;\n#else\n AlphaRef = 0x23;\n#endif\n"
        " PixelShader = compile ps_2_a HighPS( true, 3 ); }\n"
        " pass P1 { ZWriteEnable = false; } }\n"
        "technique Depth { pass P0 { } }\n",
        macros));
    REQUIRE(drawn.size() == 1);
    const auto& both = drawn.at("both");
    CHECK(stage_mask(both.annotations.at("renderstage")) ==
          (STAGE_DEPTH | STAGE_PRE_WATER));
    REQUIRE(both.passes.size() == 2);
    CHECK(both.passes[0].at("destblend") == "InvSrcAlpha");
    CHECK(both.passes[0].at("alpharef") == "0x23");
    CHECK_FALSE(both.passes[0].contains("zenable"));
    CHECK(program(both.passes[0].at("pixelshader")) == "ps_2_a HighPS(true,3)");
    CHECK(both.passes[1].at("zwriteenable") == "false");
}

TEST_CASE("each composite technique of terrain.fx is drawn or listed",
          "[technique][corpus]") {
    int compared = 0;
    for (const auto& game : kGames) {
        const char* root = std::getenv(game.path_variable);
        const fs::path archive =
            fs::path(root ? root : "") / "gamedata" / game.effects;
        if (!root || !fs::exists(archive)) {
            WARN("no " << game.name << " files to compare with ("
                       << game.path_variable << ")");
            continue;
        }
        INFO("game " << game.name);
        const vfs::ZipMount effects(archive);
        const auto techniques = parse_effect(
            text_of(effects, "/effects/terrain.fx"),
            state_macros(text_of(effects, "/effects/d3d9states.compat")));
        std::string pending;
        for (const auto& fx : techniques) {
            const auto choice = renderer::terrain_technique(fx.name);
            if (field(fx.annotations, "usage", "") != "composite") {
                CHECK_FALSE(choice.known);
                continue;
            }
            INFO("technique " << fx.name);
            ++compared;
            if (!choice.known) {
                pending += " " + fx.name;
                continue;
            }
            // The normal pass that goes with it: eight strata or four.
            CHECK((field(fx.annotations, "normals", "TTerrainNormals") ==
                   "TTerrainNormalsXP") ==
                  (choice.technique == renderer::TerrainTechnique::TTerrainXP));
        }
        if (game.profile == GameProfile::VanillaExe) CHECK(pending.empty());
        else if (!pending.empty()) WARN("not written yet:" << pending);
    }
    if (compared == 0) SKIP("neither OSC_FA_PATH nor OSC_FAF_PATH has a terrain.fx");
}
