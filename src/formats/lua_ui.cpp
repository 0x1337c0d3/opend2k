#include "formats/lua_ui.hpp"

#include "formats/lua_vm.hpp"

#include "lua.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace d2k::formats {

namespace fs = std::filesystem;

namespace {

constexpr const char* kCampHouses[3] = {"Atreides", "Harkonnen", "Ordos"};

std::string lowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void writeTextFile(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + path);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) throw std::runtime_error("write failed: " + path);
}

std::uint32_t parseHexRgb24(std::string_view s) {
    if (!s.empty() && s[0] == '#') s.remove_prefix(1);
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.remove_prefix(2);
    std::uint32_t v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9') v |= unsigned(c - '0');
        else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
    }
    return v & 0x00FFFFFFu;
}

}  // namespace

// ---- .UIB String Tables (Text.UIB, samples.uib, TextFre.UIB, ...) -----------------------

void exportUibToLua(const StringTable& table, const std::string& comment, const std::string& path) {
    std::ostringstream o;
    o << "-- " << comment << "\n"
      << "-- `entries` keeps the exact original index order (needed for sample IDs, message IDs, and credits).\n"
      << "-- You can edit entries in-place OR add quick `overrides = { [\"Key\"] = \"New Value\" }` at the bottom.\n"
      << "return {\n"
      << "  entries = {\n";
    for (std::size_t i = 0; i < table.entries.size(); ++i) {
        const auto& [k, v] = table.entries[i];
        o << "    { " << luaQuote(k) << ", " << luaQuote(v) << " }, -- [" << i << "]\n";
    }
    o << "  },\n"
      << "  overrides = {\n"
      << "    -- Example: Ready = \"READY!\",\n"
      << "  },\n"
      << "}\n";
    writeTextFile(path, o.str());
}

StringTable loadUibFromLua(const std::string& path) {
    LuaVm vm({}, 30'000'000);
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");

    StringTable t;
    auto rebuildIndex = [&]() {
        t.index.clear();
        t.lowerIndex.clear();
        for (std::size_t i = 0; i < t.entries.size(); ++i) {
            t.index.emplace(t.entries[i].first, i);  // first occurrence wins (matches parseUib)
            t.lowerIndex.emplace(lowerStr(t.entries[i].first), i);
        }
    };

    lua_getfield(L, -1, "entries");
    const int entriesTbl = lua_istable(L, -1) ? lua_absindex(L, -1) : lua_absindex(L, -2);
    const std::size_t n = lua_rawlen(L, entriesTbl);
    t.entries.reserve(n);
    for (std::size_t i = 1; i <= n; ++i) {
        lua_rawgeti(L, entriesTbl, static_cast<lua_Integer>(i));
        if (lua_istable(L, -1)) {
            lua_rawgeti(L, -1, 1);
            std::size_t kl = 0;
            const char* ks = lua_tolstring(L, -1, &kl);
            std::string key = ks ? std::string(ks, kl) : "";
            lua_pop(L, 1);

            lua_rawgeti(L, -1, 2);
            std::size_t vl = 0;
            const char* vs = lua_tolstring(L, -1, &vl);
            std::string val = vs ? std::string(vs, vl) : "";
            lua_pop(L, 1);

            t.entries.emplace_back(std::move(key), std::move(val));
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);  // pop entries field
    rebuildIndex();

    lua_getfield(L, -1, "overrides");
    if (lua_istable(L, -1)) {
        std::vector<std::pair<std::string, std::string>> extra;
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_isstring(L, -1)) {
                std::size_t kl = 0, vl = 0;
                const char* ks = lua_tolstring(L, -2, &kl);
                const char* vs = lua_tolstring(L, -1, &vl);
                std::string k(ks, kl), v(vs, vl);
                bool found = false;
                for (auto& [ek, ev] : t.entries) {
                    if (ek == k) {
                        ev = v;
                        found = true;
                    }
                }
                if (!found) extra.emplace_back(std::move(k), std::move(v));
            }
            lua_pop(L, 1);
        }
        std::sort(extra.begin(), extra.end());
        for (auto& kv : extra) t.entries.push_back(std::move(kv));
        rebuildIndex();
    }
    lua_pop(L, 2);
    return t;
}

// ---- menus.uib --------------------------------------------------------------------------

void exportMenusToLua(const std::vector<std::pair<std::string, std::string>>& orderedMenus, const std::string& path) {
    std::ostringstream o;
    o << "-- Menu name -> UIL page script stem (originally data/UI_DATA/menus.uib).\n"
      << "return {\n";
    for (const auto& [k, v] : orderedMenus)
        o << "  " << luaKey(k) << " = " << luaQuote(v) << ",\n";
    o << "}\n";
    writeTextFile(path, o.str());
}

void exportMenusMapToLua(const std::unordered_map<std::string, std::string>& menus, const std::string& path) {
    std::vector<std::pair<std::string, std::string>> sorted(menus.begin(), menus.end());
    std::sort(sorted.begin(), sorted.end());
    exportMenusToLua(sorted, path);
}

std::unordered_map<std::string, std::string> loadMenusFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    std::unordered_map<std::string, std::string> out;
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING && lua_isstring(L, -1))
            out[lua_tostring(L, -2)] = lua_tostring(L, -1);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return out;
}

// ---- colours.uib ------------------------------------------------------------------------

void exportUiColoursToLua(const std::unordered_map<std::string, std::uint32_t>& colours, const std::string& path) {
    std::vector<std::pair<std::string, std::uint32_t>> sorted(colours.begin(), colours.end());
    std::sort(sorted.begin(), sorted.end());
    std::ostringstream o;
    o << "-- Named front-end UI colours (originally data/UI_DATA/colours.uib).\n"
      << "return {\n";
    for (const auto& [name, rgb] : sorted) {
        char hex[16];
        std::snprintf(hex, sizeof hex, "#%06X", rgb & 0x00FFFFFFu);
        o << "  " << luaKey(name) << " = " << luaQuote(hex) << ",\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

std::unordered_map<std::string, std::uint32_t> loadUiColoursFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    std::unordered_map<std::string, std::uint32_t> out;
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            const std::string k = lua_tostring(L, -2);
            if (lua_isinteger(L, -1)) out[k] = static_cast<std::uint32_t>(lua_tointeger(L, -1)) & 0x00FFFFFFu;
            else if (const char* s = lua_tostring(L, -1)) out[k] = parseHexRgb24(s);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return out;
}

// ---- *.uil Page Layouts -----------------------------------------------------------------

void exportUilToLua(const UilPage& page, const std::string& path) {
    std::ostringstream o;
    o << "-- UI page widget layout (originally data/UI_DATA/*.uil).\n"
      << "return {\n";
    for (const auto& w : page.widgets) {
        o << "  {\n"
          << "    kind = " << luaQuote(w.kind) << ",";
        if (!w.suffix.empty()) o << " suffix = " << luaQuote(w.suffix) << ",";
        o << " name = " << luaQuote(w.name) << ",\n"
          << "    x = " << w.x << ", y = " << w.y << ", w = " << w.w << ", h = " << w.h << ",\n"
          << "    fields = { ";
        for (std::size_t i = 0; i < w.fields.size(); ++i) {
            if (i) o << ", ";
            o << luaQuote(w.fields[i]);
        }
        o << " },\n  },\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

UilPage loadUilFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    UilPage page;
    const std::size_t n = lua_rawlen(L, -1);
    page.widgets.reserve(n);
    for (std::size_t i = 1; i <= n; ++i) {
        lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
        if (lua_istable(L, -1)) {
            UilWidget w;
            auto strF = [&](const char* k) {
                lua_getfield(L, -1, k);
                std::string s = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
                lua_pop(L, 1);
                return s;
            };
            auto intF = [&](const char* k) {
                lua_getfield(L, -1, k);
                const int v = static_cast<int>(luaL_optinteger(L, -1, 0));
                lua_pop(L, 1);
                return v;
            };
            w.kind = strF("kind");
            w.suffix = strF("suffix");
            w.name = strF("name");
            w.x = intF("x");
            w.y = intF("y");
            w.w = intF("w");
            w.h = intF("h");
            lua_getfield(L, -1, "fields");
            if (lua_istable(L, -1)) {
                const std::size_t nf = lua_rawlen(L, -1);
                w.fields.reserve(nf);
                for (std::size_t k = 1; k <= nf; ++k) {
                    lua_rawgeti(L, -1, static_cast<lua_Integer>(k));
                    w.fields.emplace_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
            page.widgets.push_back(std::move(w));
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return page;
}

// ---- campaign.uib -----------------------------------------------------------------------

void exportCampaignToLua(const game::CampaignTable& table, const std::string& path) {
    std::ostringstream o;
    o << "-- Campaign globe progression, territories, music, and score multipliers (originally UI_DATA/campaign.uib).\n"
      << "-- Step 0 = initial territories; steps 1..9 = missions 1..9.\n"
      << "return {\n";
    for (int h = 0; h < game::kCampaignHouses; ++h) {
        o << "  " << kCampHouses[h] << " = {\n";
        for (int s = 0; s < game::kCampaignRecords; ++s) {
            const auto& r = table.rec[h][s];
            char multBuf[32];
            std::snprintf(multBuf, sizeof multBuf, "%.9g", static_cast<double>(r.scoreMultiplier));
            o << "    [" << s << "] = {\n"
              << "      regions = { " << r.region[0] << ", " << r.region[1] << " },\n"
              << "      missions = { " << luaQuote(r.mission[0]) << ", " << luaQuote(r.mission[1]) << " },\n"
              << "      arrowDirs = { " << r.arrowDir[0] << ", " << r.arrowDir[1] << " },\n"
              << "      pointerX = { " << r.pointerX[0] << ", " << r.pointerX[1] << " },\n"
              << "      pointerY = { " << r.pointerY[0] << ", " << r.pointerY[1] << " },\n"
              << "      changes = {\n"
              << "        { " << r.changes[0][0] << ", " << r.changes[0][1] << ", " << r.changes[0][2] << " }, -- Atreides\n"
              << "        { " << r.changes[1][0] << ", " << r.changes[1][1] << ", " << r.changes[1][2] << " }, -- Harkonnen\n"
              << "        { " << r.changes[2][0] << ", " << r.changes[2][1] << ", " << r.changes[2][2] << " }, -- Ordos\n"
              << "      },\n"
              << "      scoreMultiplier = " << multBuf << ",\n"
              << "      revealHouses = { " << r.revealHouse[0] << ", " << r.revealHouse[1] << ", " << r.revealHouse[2] << " },\n"
              << "      revealSounds = { " << luaQuote(r.revealSound[0]) << ", " << luaQuote(r.revealSound[1]) << ", "
              << luaQuote(r.revealSound[2]) << " },\n"
              << "      music = " << luaQuote(r.music) << ",\n"
              << "      enemyHouse = " << r.enemyHouse << ",\n"
              << "    },\n";
        }
        o << "  },\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

game::CampaignTable loadCampaignFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    game::CampaignTable t;
    t.loaded = true;

    for (int h = 0; h < game::kCampaignHouses; ++h) {
        lua_getfield(L, -1, kCampHouses[h]);
        if (lua_istable(L, -1)) {
            for (int s = 0; s < game::kCampaignRecords; ++s) {
                lua_rawgeti(L, -1, s);
                if (lua_istable(L, -1)) {
                    auto& r = t.rec[h][s];
                    auto readIntArr = [&](const char* k, auto& arr) {
                        lua_getfield(L, -1, k);
                        if (lua_istable(L, -1)) {
                            for (std::size_t i = 0; i < arr.size(); ++i) {
                                lua_rawgeti(L, -1, static_cast<lua_Integer>(i + 1));
                                arr[i] = static_cast<int>(luaL_optinteger(L, -1, 0));
                                lua_pop(L, 1);
                            }
                        }
                        lua_pop(L, 1);
                    };
                    auto readStrArr = [&](const char* k, auto& arr) {
                        lua_getfield(L, -1, k);
                        if (lua_istable(L, -1)) {
                            for (std::size_t i = 0; i < arr.size(); ++i) {
                                lua_rawgeti(L, -1, static_cast<lua_Integer>(i + 1));
                                arr[i] = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
                                lua_pop(L, 1);
                            }
                        }
                        lua_pop(L, 1);
                    };
                    readIntArr("regions", r.region);
                    readStrArr("missions", r.mission);
                    readIntArr("arrowDirs", r.arrowDir);
                    readIntArr("pointerX", r.pointerX);
                    readIntArr("pointerY", r.pointerY);
                    lua_getfield(L, -1, "changes");
                    if (lua_istable(L, -1)) {
                        for (int ch = 0; ch < 3; ++ch) {
                            lua_rawgeti(L, -1, ch + 1);
                            if (lua_istable(L, -1)) {
                                for (int j = 0; j < 3; ++j) {
                                    lua_rawgeti(L, -1, j + 1);
                                    r.changes[ch][j] = static_cast<int>(luaL_optinteger(L, -1, 0));
                                    lua_pop(L, 1);
                                }
                            }
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);

                    lua_getfield(L, -1, "scoreMultiplier");
                    r.scoreMultiplier = static_cast<float>(luaL_optnumber(L, -1, 1.0));
                    lua_pop(L, 1);

                    readIntArr("revealHouses", r.revealHouse);
                    readStrArr("revealSounds", r.revealSound);

                    lua_getfield(L, -1, "music");
                    r.music = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
                    lua_pop(L, 1);

                    lua_getfield(L, -1, "enemyHouse");
                    r.enemyHouse = static_cast<int>(luaL_optinteger(L, -1, 0));
                    lua_pop(L, 1);
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return t;
}

}  // namespace d2k::formats
