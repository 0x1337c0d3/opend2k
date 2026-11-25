#include "formats/lua_rules.hpp"

#include "formats/io.hpp"
#include "formats/lua_vm.hpp"

#include "lua.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace d2k::formats {

std::string_view unitGroupName(int unitIndex) {
    static constexpr const char* kNames[30] = {
        "LightInfantry", "Trooper",       "Engineer",        "Thumper",       "Sardaukar",
        "Trike",         "Raider",        "Quad",            "Harvester",     "CombatTankA",
        "CombatTankH",   "CombatTankO",   "Mcv",             "MissileTank",   "Deviator",
        "SiegeTank",     "SonicTank",     "Devastator",      "Carryall",      "CarryallFrigate",
        "Ornithopter",   "StealthFremen", "Fremen",          "Saboteur",      "DeathHand",
        "Sandworm",      "ChoamFrigate",  "Sandworm2",       "Grenadier",     "StealthRaider",
    };
    return (unitIndex >= 0 && unitIndex < 30) ? kNames[unitIndex] : std::string_view{};
}

std::string_view buildingGroupName(int buildingIndex) {
    static constexpr const char* kNames[62] = {
        "AtreidesConYard",       "HarkonnenConYard",      "OrdosConYard",          "ConcreteA",
        "ConcreteH",             "ConcreteO",             "ConcreteLargeA",        "ConcreteLargeH",
        "ConcreteLargeO",        "AtreidesWindtrap",      "HarkonnenWindtrap",     "OrdosWindtrap",
        "AtreidesBarracks",      "HarkonnenBarracks",     "OrdosBarracks",         "AtreidesWall",
        "HarkonnenWall",         "OrdosWall",             "AtreidesRefinery",      "HarkonnenRefinery",
        "OrdosRefinery",         "AtreidesGunTurret",     "HarkonnenGunTurret",    "OrdosGunTurret",
        "AtreidesOutpost",       "HarkonnenOutpost",      "OrdosOutpost",          "AtreidesRocketTurret",
        "HarkonnenRocketTurret", "OrdosRocketTurret",     "AtreidesHiTechFactory", "HarkonnenHiTechFactory",
        "OrdosHiTechFactory",    "AtreidesLightFactory",  "HarkonnenLightFactory", "OrdosLightFactory",
        "AtreidesSilo",          "HarkonnenSilo",         "OrdosSilo",             "AtreidesHeavyFactory",
        "HarkonnenHeavyFactory", "OrdosHeavyFactory",     "AtreidesStarport",      "HarkonnenStarport",
        "OrdosStarport",         "AtreidesRepairPad",     "HarkonnenRepairPad",    "OrdosRepairPad",
        "AtreidesIxResearch",    "HarkonnenIxResearch",   "OrdosIxResearch",       "AtreidesPalace",
        "HarkonnenPalace",       "OrdosPalace",           "OrdBarracksUnused",     "HarkWor",
        "OrdWorUnused",          "ImperialConYard",       "ImperialPalace",        "ImperialStarport",
        "ModifiedOutpost",       "Sietch",
    };
    return (buildingIndex >= 0 && buildingIndex < 62) ? kNames[buildingIndex] : std::string_view{};
}

namespace fs = std::filesystem;

namespace {

constexpr const char* kHouses[8] = {
    "Atreides", "Harkonnen", "Ordos", "Emperor", "Fremen", "Smugglers", "Mercenaries", "Sandworm",
};

std::string upperStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

void writeTextFile(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + path);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) throw std::runtime_error("write failed: " + path);
}

int houseIndexByName(std::string_view name) {
    for (int i = 0; i < 8; ++i) {
        if (upperStr(std::string(name)) == upperStr(kHouses[i])) return i;
    }
    return -1;
}

std::string formatHousesMask(std::uint8_t mask) {
    if (mask == 0) return "{}";
    if (mask == 0xFF) return "{ \"All\" }";
    std::string out = "{ ";
    bool first = true;
    for (int h = 0; h < 8; ++h) {
        if (mask & (1u << h)) {
            if (!first) out += ", ";
            out += luaQuote(kHouses[h]);
            first = false;
        }
    }
    out += " }";
    return out;
}

std::uint8_t readHousesMask(lua_State* L, int idx, std::uint8_t def = 0) {
    if (lua_isnoneornil(L, idx)) return def;
    if (lua_isinteger(L, idx)) return static_cast<std::uint8_t>(lua_tointeger(L, idx) & 0xFF);
    if (!lua_istable(L, idx)) return def;
    idx = lua_absindex(L, idx);
    std::uint8_t mask = 0;
    const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, idx));
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, idx, i);
        if (lua_isinteger(L, -1)) {
            const int h = static_cast<int>(lua_tointeger(L, -1));
            if (h >= 0 && h < 8) mask |= static_cast<std::uint8_t>(1u << h);
        } else if (const char* s = lua_tostring(L, -1)) {
            if (upperStr(s) == "ALL") mask = 0xFF;
            else if (const int h = houseIndexByName(s); h >= 0) mask |= static_cast<std::uint8_t>(1u << h);
        }
        lua_pop(L, 1);
    }
    return mask;
}

std::string formatFootprint4x4(std::uint32_t mask) {
    // 4x4 bitmask: bit (y*4 + x). Write as 4 strings of 4 chars ('#' = 1, '.' = 0); preserve high bits if any.
    if ((mask >> 16) != 0) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "0x%08X", mask);
        return hex;
    }
    std::string out = "{ ";
    for (int y = 0; y < 4; ++y) {
        if (y > 0) out += ", ";
        out += '"';
        for (int x = 0; x < 4; ++x) out += ((mask >> (y * 4 + x)) & 1u) ? '#' : '.';
        out += '"';
    }
    out += " }";
    return out;
}

std::uint32_t readFootprint4x4(lua_State* L, int idx, std::uint32_t def = 0) {
    if (lua_isnoneornil(L, idx)) return def;
    if (lua_isinteger(L, idx)) return static_cast<std::uint32_t>(lua_tointeger(L, idx));
    if (!lua_istable(L, idx)) return def;
    idx = lua_absindex(L, idx);
    std::uint32_t mask = 0;
    for (int y = 0; y < 4; ++y) {
        lua_rawgeti(L, idx, y + 1);
        if (const char* row = lua_tostring(L, -1)) {
            for (int x = 0; x < 4 && row[x]; ++x) {
                if (row[x] == '#' || row[x] == '1' || row[x] == 'X' || row[x] == 'x')
                    mask |= (1u << (y * 4 + x));
            }
        }
        lua_pop(L, 1);
    }
    return mask;
}

std::string hexRgbaShort(Rgba c) {
    char buf[16];
    const unsigned r = c & 0xffu, g = (c >> 8) & 0xffu, b = (c >> 16) & 0xffu, a = (c >> 24) & 0xffu;
    if (a == 0xffu) std::snprintf(buf, sizeof buf, "#%02X%02X%02X", r, g, b);
    else std::snprintf(buf, sizeof buf, "#%02X%02X%02X%02X", r, g, b, a);
    return buf;
}

Rgba parseHexRgbaShort(std::string_view s) {
    if (!s.empty() && s[0] == '#') s.remove_prefix(1);
    auto nib = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') return unsigned(c - '0');
        if (c >= 'a' && c <= 'f') return unsigned(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return unsigned(c - 'A' + 10);
        return 0;
    };
    if (s.size() == 6) {
        const unsigned r = (nib(s[0]) << 4) | nib(s[1]);
        const unsigned g = (nib(s[2]) << 4) | nib(s[3]);
        const unsigned b = (nib(s[4]) << 4) | nib(s[5]);
        return 0xFF000000u | (b << 16) | (g << 8) | r;
    }
    if (s.size() == 8) {
        const unsigned r = (nib(s[0]) << 4) | nib(s[1]);
        const unsigned g = (nib(s[2]) << 4) | nib(s[3]);
        const unsigned b = (nib(s[4]) << 4) | nib(s[5]);
        const unsigned a = (nib(s[6]) << 4) | nib(s[7]);
        return (a << 24) | (b << 16) | (g << 8) | r;
    }
    return 0xFF000000u;
}

int getFieldInt(lua_State* L, int tbl, const char* k, int def = 0) {
    lua_getfield(L, tbl, k);
    int v = def;
    if (lua_isinteger(L, -1)) v = static_cast<int>(lua_tointeger(L, -1));
    else if (lua_isnumber(L, -1)) v = static_cast<int>(lua_tonumber(L, -1));
    else if (lua_isboolean(L, -1)) v = lua_toboolean(L, -1) ? 1 : 0;
    lua_pop(L, 1);
    return v;
}

std::uint32_t getFieldU32(lua_State* L, int tbl, const char* k, std::uint32_t def = 0) {
    lua_getfield(L, tbl, k);
    std::uint32_t v = def;
    if (lua_isinteger(L, -1)) v = static_cast<std::uint32_t>(lua_tointeger(L, -1));
    else if (lua_isnumber(L, -1)) v = static_cast<std::uint32_t>(lua_tonumber(L, -1));
    else if (lua_isboolean(L, -1)) v = lua_toboolean(L, -1) ? 1u : 0u;
    lua_pop(L, 1);
    return v;
}

std::string getFieldStr(lua_State* L, int tbl, const char* k, std::string def = {}) {
    lua_getfield(L, tbl, k);
    std::size_t len = 0;
    const char* s = lua_tolstring(L, -1, &len);
    std::string out = s ? std::string(s, len) : std::move(def);
    lua_pop(L, 1);
    return out;
}

void copyFixedStr(char* dst, std::size_t cap, const std::string& s) {
    std::memset(dst, 0, cap);
    if (!s.empty() && cap > 1) std::memcpy(dst, s.data(), std::min(s.size(), cap - 1));
}

std::string readFixedStr(const char* src, std::size_t cap) {
    return std::string(src, strnlen(src, cap));
}

bool allZero(const std::uint8_t* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i)
        if (p[i] != 0) return false;
    return true;
}

void writeByteSliceField(std::ostream& o, const char* indent, const char* name, const std::uint8_t* p, std::size_t n) {
    if (allZero(p, n)) return;
    o << indent << name << " = { ";
    for (std::size_t i = 0; i < n; ++i) {
        if (i) o << ", ";
        o << unsigned(p[i]);
    }
    o << " },\n";
}

void readByteSliceField(lua_State* L, int tbl, const char* name, std::uint8_t* dst, std::size_t n) {
    lua_getfield(L, tbl, name);
    if (lua_istable(L, -1)) {
        const std::size_t len = std::min<std::size_t>(n, lua_rawlen(L, -1));
        for (std::size_t i = 0; i < len; ++i) {
            lua_rawgeti(L, -1, static_cast<lua_Integer>(i + 1));
            dst[i] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0) & 0xff);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
}

int resolveNamedOrIndex(lua_State* L, int idx, const std::unordered_map<std::string, int>& byUpper, int def = -1) {
    if (lua_isnoneornil(L, idx)) return def;
    if (lua_isinteger(L, idx)) return static_cast<int>(lua_tointeger(L, idx));
    if (const char* s = lua_tostring(L, idx)) {
        const std::string up = upperStr(s);
        if (auto it = byUpper.find(up); it != byUpper.end()) return it->second;
        if (up.empty() || up == "NONE") return -1;
        char* end = nullptr;
        const long parsed = std::strtol(s, &end, 10);
        if (end && *end == '\0') return static_cast<int>(parsed);
        throw LuaError(std::string("unknown symbolic reference '") + s + "'");
    }
    return def;
}

}  // namespace

void writeRulesCommonLua(const std::string& rulesDir) {
    std::ostringstream o;
    o << "-- Shared constants & helpers for OpenD2K Lua rule files.\n"
      << "-- Note: `extend(baseTable, overridesTable)` is also built into the sandbox globally.\n"
      << "local M = {}\n\n"
      << "M.Houses = {\n"
      << "  Atreides = 0, Harkonnen = 1, Ordos = 2, Emperor = 3,\n"
      << "  Fremen = 4, Smugglers = 5, Mercenaries = 6, Sandworm = 7,\n"
      << "}\n\n"
      << "M.UnitBehavior = {\n"
      << "  Normal = 0, Harvester = 1, Carryall = 2, Engineer = 3, Saboteur = 4,\n"
      << "  Sandworm = 5, MCV = 6, Devastator = 7, Ornithopter = 8, Fremen = 9,\n"
      << "  DeathHand = 10, Sardaukar = 11, Frigate = 12, Deviator = 13, SonicTank = 14,\n"
      << "}\n\n"
      << "M.BuildingBehavior = {\n"
      << "  Default = 0, Outpost = 1, ConstructionYard = 2, Refinery = 3,\n"
      << "  RepairPad = 5, Starport = 6, Silo = 7, Concrete = 15, Wall = 16, Turret = 17,\n"
      << "}\n\n"
      << "M.extend = extend\n"
      << "return M\n";
    writeTextFile((fs::path(rulesDir) / "common.lua").string(), o.str());
}

// ---- VARS.BIN ---------------------------------------------------------------------------

void exportVarsToLua(const Vars& v, const std::string& path) {
    std::ostringstream o;
    o << "-- Global gameplay & economy rules (originally data/bin/VARS.BIN).\n"
      << "return {\n"
      << "  harvestUnloadDelay = " << v.harvestUnloadDelay << ",           -- ticks per spice blob unloaded\n"
      << "  harvestBlobValue = " << v.harvestBlobValue << ",            -- credits per spice blob\n"
      << "  harvestLoadSpiceDelay = " << v.harvestLoadSpiceDelay << ",       -- ticks per spice blob harvested\n"
      << "  starportUpdateDelay = " << v.starportUpdateDelay << ",\n"
      << "  starportStockIncreaseDelay = " << v.starportStockIncreaseDelay << ",\n"
      << "  starportStockIncreaseProb = " << v.starportStockIncreaseProb << ",\n"
      << "  starportCostVariationPercent = " << v.starportCostVariationPercent << ",\n"
      << "  starportFrigateDelay = " << v.starportFrigateDelay << ",\n"
      << "  refineryExplosionOffsetX = " << v.refineryExplosionOffsetX << ",\n"
      << "  refineryExplosionOffsetY = " << v.refineryExplosionOffsetY << ",\n"
      << "  harvesterDriveDistance = " << v.harvesterDriveDistance << ",      -- tiles squared\n"
      << "  repairDriveDistance = " << v.repairDriveDistance << ",\n"
      << "  buildingRepairValue = " << v.buildingRepairValue << ",         -- HP per repair step\n"
      << "  unitRepairValue = " << v.unitRepairValue << ",\n"
      << "  singlePlayerDelay = " << v.singlePlayerDelay << ",\n"
      << "  numberOfFremen = " << unsigned(v.numberOfFremen) << ",\n"
      << "  sandWormAppetite = " << unsigned(v.sandWormAppetite) << ",\n"
      << "  sandWormInitialSleep = " << unsigned(v.sandWormInitialSleep) << ",\n"
      << "  sandWormFedSleep = " << unsigned(v.sandWormFedSleep) << ",\n"
      << "  sandWormShotSleep = " << unsigned(v.sandWormShotSleep) << ",\n"
      << "  numberOfCrates = " << unsigned(v.numberOfCrates) << ",\n"
      << "  cratesPerPlayer = " << (v.cratesPerPlayer ? "true" : "false") << ",\n"
      << "  devastatorExplodeDelay = " << unsigned(v.devastatorExplodeDelay) << ",\n"
      << "  ignoreDistance = " << v.ignoreDistance << ",\n"
      << "  crateCash = " << v.crateCash << ",\n"
      << "  showWarnings = " << (v.showWarnings ? "true" : "false") << ",\n"
      << "  deathHandAccuracy = " << unsigned(v.deathHandAccuracy) << ",\n"
      << "}\n";
    writeTextFile(path, o.str());
}

Vars loadVarsFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    Vars v;
    v.harvestUnloadDelay = getFieldU32(L, -1, "harvestUnloadDelay", v.harvestUnloadDelay);
    v.harvestBlobValue = getFieldU32(L, -1, "harvestBlobValue", v.harvestBlobValue);
    v.harvestLoadSpiceDelay = getFieldU32(L, -1, "harvestLoadSpiceDelay", v.harvestLoadSpiceDelay);
    v.starportUpdateDelay = getFieldU32(L, -1, "starportUpdateDelay", v.starportUpdateDelay);
    v.starportStockIncreaseDelay = getFieldU32(L, -1, "starportStockIncreaseDelay", v.starportStockIncreaseDelay);
    v.starportStockIncreaseProb = getFieldU32(L, -1, "starportStockIncreaseProb", v.starportStockIncreaseProb);
    v.starportCostVariationPercent = getFieldU32(L, -1, "starportCostVariationPercent", v.starportCostVariationPercent);
    v.starportFrigateDelay = getFieldU32(L, -1, "starportFrigateDelay", v.starportFrigateDelay);
    v.refineryExplosionOffsetX = getFieldInt(L, -1, "refineryExplosionOffsetX", v.refineryExplosionOffsetX);
    v.refineryExplosionOffsetY = getFieldInt(L, -1, "refineryExplosionOffsetY", v.refineryExplosionOffsetY);
    v.harvesterDriveDistance = getFieldU32(L, -1, "harvesterDriveDistance", v.harvesterDriveDistance);
    v.repairDriveDistance = getFieldU32(L, -1, "repairDriveDistance", v.repairDriveDistance);
    v.buildingRepairValue = getFieldU32(L, -1, "buildingRepairValue", v.buildingRepairValue);
    v.unitRepairValue = getFieldU32(L, -1, "unitRepairValue", v.unitRepairValue);
    v.singlePlayerDelay = getFieldU32(L, -1, "singlePlayerDelay", v.singlePlayerDelay);
    v.numberOfFremen = static_cast<std::uint8_t>(getFieldU32(L, -1, "numberOfFremen", v.numberOfFremen));
    v.sandWormAppetite = static_cast<std::uint8_t>(getFieldU32(L, -1, "sandWormAppetite", v.sandWormAppetite));
    v.sandWormInitialSleep = static_cast<std::uint8_t>(getFieldU32(L, -1, "sandWormInitialSleep", v.sandWormInitialSleep));
    v.sandWormFedSleep = static_cast<std::uint8_t>(getFieldU32(L, -1, "sandWormFedSleep", v.sandWormFedSleep));
    v.sandWormShotSleep = static_cast<std::uint8_t>(getFieldU32(L, -1, "sandWormShotSleep", v.sandWormShotSleep));
    v.numberOfCrates = static_cast<std::uint8_t>(getFieldU32(L, -1, "numberOfCrates", v.numberOfCrates));
    v.cratesPerPlayer = static_cast<std::uint8_t>(getFieldU32(L, -1, "cratesPerPlayer", v.cratesPerPlayer));
    v.devastatorExplodeDelay = static_cast<std::uint8_t>(getFieldU32(L, -1, "devastatorExplodeDelay", v.devastatorExplodeDelay));
    v.ignoreDistance = getFieldU32(L, -1, "ignoreDistance", v.ignoreDistance);
    v.crateCash = getFieldU32(L, -1, "crateCash", v.crateCash);
    v.showWarnings = static_cast<std::uint8_t>(getFieldU32(L, -1, "showWarnings", v.showWarnings));
    v.deathHandAccuracy = static_cast<std::uint8_t>(getFieldU32(L, -1, "deathHandAccuracy", v.deathHandAccuracy));
    lua_pop(L, 1);
    return v;
}

// ---- ARMOUR.BIN -------------------------------------------------------------------------

void exportArmourToLua(const ArmourTable& a, const std::string& path) {
    std::ostringstream o;
    o << "-- Warhead damage percentages vs armour types (originally data/bin/ARMOUR.BIN).\n"
      << "return {\n"
      << "  warheadCount = " << a.warheadCount << ",\n"
      << "  armourTypeCount = " << a.armourTypeCount << ",\n"
      << "  armourTypes = {\n";
    for (int i = 0; i < kOrigArmourTypes; ++i)
        o << "    [" << i << "] = " << luaQuote(a.armourNames[i]) << ",\n";
    o << "  },\n"
      << "  warheads = {\n";
    for (int w = 0; w < kOrigWarheads; ++w) {
        const Warhead& wh = a.warheads[w];
        bool empty = wh.name.empty() && wh.radius == 0 && wh.infantryDeath == 0;
        if (empty) {
            for (auto p : wh.versusArmour)
                if (p != 0) empty = false;
        }
        if (empty && w >= a.warheadCount) continue;
        o << "    [" << w << "] = {\n"
          << "      name = " << luaQuote(wh.name) << ",\n"
          << "      radius = " << wh.radius << ",\n"
          << "      infantryDeath = " << wh.infantryDeath << ",\n"
          << "      versus = { ";
        bool first = true;
        for (int j = 0; j < kOrigArmourTypes; ++j) {
            const bool named = j < a.armourTypeCount && !a.armourNames[j].empty();
            if (!named && wh.versusArmour[j] == 0) continue;
            if (!first) o << ", ";
            first = false;
            if (named) o << luaKey(a.armourNames[j]) << " = " << unsigned(wh.versusArmour[j]);
            else o << "[" << j << "] = " << unsigned(wh.versusArmour[j]);
        }
        o << " },\n    },\n";
    }
    o << "  },\n}\n";
    writeTextFile(path, o.str());
}

ArmourTable loadArmourFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    ArmourTable a;
    a.warheadCount = getFieldInt(L, -1, "warheadCount", 0);
    a.armourTypeCount = getFieldInt(L, -1, "armourTypeCount", 0);

    std::unordered_map<std::string, int> armourIdx;
    lua_getfield(L, -1, "armourTypes");
    if (lua_istable(L, -1)) {
        for (int i = 0; i < kOrigArmourTypes; ++i) {
            lua_rawgeti(L, -1, i);
            if (const char* s = lua_tostring(L, -1)) {
                a.armourNames[i] = s;
                if (!a.armourNames[i].empty()) armourIdx[upperStr(a.armourNames[i])] = i;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "warheads");
    if (lua_istable(L, -1)) {
        for (int w = 0; w < kOrigWarheads; ++w) {
            lua_rawgeti(L, -1, w);
            if (lua_istable(L, -1)) {
                Warhead& wh = a.warheads[w];
                wh.name = getFieldStr(L, -1, "name");
                wh.radius = getFieldU32(L, -1, "radius");
                wh.infantryDeath = getFieldU32(L, -1, "infantryDeath");
                lua_getfield(L, -1, "versus");
                if (lua_istable(L, -1)) {
                    lua_pushnil(L);
                    while (lua_next(L, -2) != 0) {
                        int j = -1;
                        if (lua_isinteger(L, -2)) j = static_cast<int>(lua_tointeger(L, -2));
                        else if (const char* k = lua_tostring(L, -2)) {
                            if (auto it = armourIdx.find(upperStr(k)); it != armourIdx.end()) j = it->second;
                        }
                        if (j >= 0 && j < kOrigArmourTypes)
                            wh.versusArmour[j] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0) & 0xff);
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 2);
    return a;
}

// ---- SPEED.BIN --------------------------------------------------------------------------

void exportSpeedToLua(const SpeedTable& s, const std::string& path) {
    std::ostringstream o;
    o << "-- Terrain speed multipliers [row 0..7][speedType] (originally data/bin/SPEED.BIN).\n"
      << "return {\n"
      << "  speedTypes = { ";
    for (int i = 0; i < 4; ++i) {
        if (i) o << ", ";
        o << "[" << i << "] = " << luaQuote(s.speedTypeNames[i]);
    }
    o << " },\n"
      << "  rows = {\n";
    for (int r = 0; r < 8; ++r) {
        o << "    [" << r << "] = { ";
        for (int c = 0; c < 4; ++c) {
            if (c) o << ", ";
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(s.values[r][c]));
            o << buf;
        }
        o << " },\n";
    }
    o << "  },\n}\n";
    writeTextFile(path, o.str());
}

SpeedTable loadSpeedFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    SpeedTable s;
    lua_getfield(L, -1, "speedTypes");
    if (lua_istable(L, -1)) {
        for (int i = 0; i < 4; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_rawgeti(L, -1, i + 1);
            }
            if (const char* name = lua_tostring(L, -1)) s.speedTypeNames[i] = name;
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "rows");
    if (lua_istable(L, -1)) {
        for (int r = 0; r < 8; ++r) {
            lua_rawgeti(L, -1, r);
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_rawgeti(L, -1, r + 1);
            }
            if (lua_istable(L, -1)) {
                for (int c = 0; c < 4; ++c) {
                    lua_rawgeti(L, -1, c + 1);
                    s.values[r][c] = static_cast<float>(luaL_optnumber(L, -1, 0.0));
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 2);
    return s;
}

// ---- COLOURS.BIN ------------------------------------------------------------------------

void exportColoursToLua(const HouseColours& c, const std::string& path) {
    std::ostringstream o;
    o << "-- House colour palettes for sprite palette indices 240..255 (originally data/bin/COLOURS.BIN).\n"
      << "return {\n";
    for (int h = 0; h < kHouseCount; ++h) {
        o << "  " << kHouses[h] << " = {\n    ";
        for (int i = 0; i < 16; ++i) {
            if (i == 8) o << "\n    ";
            else if (i > 0) o << ", ";
            o << luaQuote(hexRgbaShort(c[h][i]));
            if (i == 7) o << ",";
        }
        o << "\n  },\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

HouseColours loadColoursFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    HouseColours out{};
    for (int h = 0; h < kHouseCount; ++h) {
        lua_getfield(L, -1, kHouses[h]);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, h + 1);
        }
        if (lua_istable(L, -1)) {
            for (int i = 0; i < 16; ++i) {
                lua_rawgeti(L, -1, i + 1);
                if (const char* s = lua_tostring(L, -1)) out[h][i] = parseHexRgbaShort(s);
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return out;
}

// ---- TECHPOS.BIN ------------------------------------------------------------------------

void exportTechPosToLua(const TechPos& tp, const std::string& path) {
    std::ostringstream o;
    o << "-- Skirmish starting unit formations by tech level 0..9 (originally data/bin/TECHPOS.BIN).\n"
      << "-- groups = { AtreidesUnitGroup, HarkonnenUnitGroup, OrdosUnitGroup } (-1 = unused).\n"
      << "return {\n";
    for (int tl = 0; tl < 10; ++tl) {
        o << "  [" << tl << "] = {\n";
        for (int k = 0; k < 10; ++k) {
            const auto& e = tp.entries[tl][k];
            o << "    { groups = { " << int(e.unitGroup[0]) << ", " << int(e.unitGroup[1]) << ", "
              << int(e.unitGroup[2]) << " }, dx = " << int(e.dx) << ", dy = " << int(e.dy) << " },\n";
        }
        o << "  },\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

TechPos loadTechPosFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    TechPos tp;
    for (int tl = 0; tl < 10; ++tl) {
        lua_rawgeti(L, -1, tl);
        if (lua_istable(L, -1)) {
            for (int k = 0; k < 10; ++k) {
                lua_rawgeti(L, -1, k + 1);
                if (lua_istable(L, -1)) {
                    auto& e = tp.entries[tl][k];
                    e.dx = static_cast<std::int8_t>(getFieldInt(L, -1, "dx", 0));
                    e.dy = static_cast<std::int8_t>(getFieldInt(L, -1, "dy", 0));
                    lua_getfield(L, -1, "groups");
                    if (lua_istable(L, -1)) {
                        for (int h = 0; h < 3; ++h) {
                            lua_rawgeti(L, -1, h + 1);
                            e.unitGroup[h] = static_cast<std::int8_t>(luaL_optinteger(L, -1, -1));
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return tp;
}

// ---- TILEDATA.BIN -----------------------------------------------------------------------

void exportTileDataToLua(const TileData& td, const Templates* namesHint, const std::string& path) {
    std::ostringstream o;
    o << "-- Map special-value lookup table < 1000 (originally data/bin/TILEDATA.BIN).\n"
      << "-- Omitted entries default to { type = \"Nothing\", index = 0, side = 0 }.\n"
      << "return {\n";
    for (int i = 0; i < kTileDataEntries; ++i) {
        const auto& e = td[i];
        if (e.type == SpecialType::Nothing && e.index == 0 && e.side == 0) continue;
        const char* tname = "Nothing";
        std::string note;
        switch (e.type) {
        case SpecialType::Unit:
            tname = "Unit";
            if (namesHint && e.index < kMaxUnitTypes)
                note = readFixedStr(namesHint->bin.unitGroupNames[e.index], 50);
            break;
        case SpecialType::MiscObject: tname = "MiscObject"; break;
        case SpecialType::Explosion: tname = "Explosion"; break;
        case SpecialType::Building:
            tname = "Building";
            if (namesHint && e.index < kMaxBuildingTypes)
                note = readFixedStr(namesHint->bin.buildingGroupNames[e.index], 50);
            break;
        case SpecialType::Nothing: tname = "Nothing"; break;
        }
        o << "  [" << i << "] = { type = " << luaQuote(tname) << ", index = " << e.index
          << ", side = " << unsigned(e.side) << " },";
        if (!note.empty()) o << " -- " << note;
        o << "\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

TileData loadTileDataFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    TileData td{};
    for (auto& e : td) e = TileDataEntry{};

    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
            const int i = static_cast<int>(lua_tointeger(L, -2));
            if (i >= 0 && i < kTileDataEntries) {
                auto& e = td[i];
                e.index = static_cast<std::uint16_t>(getFieldU32(L, -1, "index", 0));
                e.side = static_cast<std::uint8_t>(getFieldU32(L, -1, "side", 0));
                const std::string tn = upperStr(getFieldStr(L, -1, "type", "NOTHING"));
                if (tn == "UNIT" || tn == "0") e.type = SpecialType::Unit;
                else if (tn == "MISCOBJECT" || tn == "1") e.type = SpecialType::MiscObject;
                else if (tn == "EXPLOSION" || tn == "2") e.type = SpecialType::Explosion;
                else if (tn == "BUILDING" || tn == "128") e.type = SpecialType::Building;
                else e.type = SpecialType::Nothing;
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return td;
}

// ---- TILEATR*.BIN -----------------------------------------------------------------------

void exportTileAtrToLua(const TileAtr& ta, const std::string& path) {
    constexpr std::uint32_t kKnownBits = 0x2000u | 0x4000u | 0x8000u | 0x10000u | (7u << 29);
    std::ostringstream o;
    o << "-- Per-tile terrain flags & tooltip text IDs for tiles 0..799 (originally TILEATR*.BIN).\n"
      << "return {\n";
    for (int i = 0; i < kTileAtrEntries; ++i) {
        const std::uint32_t f = ta.flags[i];
        const std::int32_t tip = ta.tooltips[i];
        if (f == 0 && tip == -1) continue;
        o << "  [" << i << "] = { ";
        if (f & 0x2000u) o << "drive = true, ";
        if (f & 0x4000u) o << "walk = true, ";
        if (f & 0x8000u) o << "build = true, ";
        if (f & 0x10000u) o << "sand = true, ";
        const unsigned terrain = (f >> 29) & 7u;
        if (terrain != 0) o << "terrain = " << terrain << ", ";
        const std::uint32_t extra = f & ~kKnownBits;
        if (extra != 0) {
            char hex[20];
            std::snprintf(hex, sizeof hex, "0x%08X", extra);
            o << "extraFlags = " << hex << ", ";
        }
        if (tip != -1) o << "tooltip = " << tip << ", ";
        o << "},\n";
    }
    o << "}\n";
    writeTextFile(path, o.str());
}

TileAtr loadTileAtrFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    TileAtr ta;
    ta.flags.fill(0);
    ta.tooltips.fill(-1);

    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
            const int i = static_cast<int>(lua_tointeger(L, -2));
            if (i >= 0 && i < kTileAtrEntries) {
                std::uint32_t f = getFieldU32(L, -1, "extraFlags", 0);
                if (getFieldInt(L, -1, "drive", 0)) f |= 0x2000u;
                if (getFieldInt(L, -1, "walk", 0)) f |= 0x4000u;
                if (getFieldInt(L, -1, "build", 0)) f |= 0x8000u;
                if (getFieldInt(L, -1, "sand", 0)) f |= 0x10000u;
                const std::uint32_t terrain = getFieldU32(L, -1, "terrain", 0) & 7u;
                f |= (terrain << 29);
                ta.flags[i] = f;
                ta.tooltips[i] = getFieldInt(L, -1, "tooltip", -1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return ta;
}

// ---- Raw Byte Tables (BUILEXP.BIN, CIRCLES.BIN) -----------------------------------------

void exportByteTableToLua(std::span<const std::uint8_t> bytes, const std::string& comment, int perRow,
                          const std::string& path) {
    std::ostringstream o;
    o << "-- " << comment << "\nreturn {\n  ";
    const int cols = std::max(1, perRow);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i > 0) {
            if (static_cast<int>(i) % cols == 0) o << ",\n  ";
            else o << ", ";
        }
        o << unsigned(bytes[i]);
    }
    o << "\n}\n";
    writeTextFile(path, o.str());
}

std::vector<std::uint8_t> loadByteTableFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    const std::size_t n = lua_rawlen(L, -1);
    std::vector<std::uint8_t> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        lua_rawgeti(L, -1, static_cast<lua_Integer>(i + 1));
        out[i] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0) & 0xff);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return out;
}

// ---- Templates.bin <-> rules/{templates,roles,art,weapons,explosions,buildings,units}.lua --

void exportTemplatesToLuaDir(const Templates& t, const ArmourTable* armourHint, const SpeedTable* speedHint,
                             const std::string& rulesDir) {
    fs::create_directories(rulesDir);
    writeRulesCommonLua(rulesDir);
    const auto& b = t.bin;

    auto armourNameOf = [&](int idx) -> std::string {
        if (armourHint && idx >= 0 && idx < kOrigArmourTypes && !armourHint->armourNames[idx].empty()) {
            const std::string u = upperStr(armourHint->armourNames[idx]);
            for (int j = 0; j < idx; ++j)
                if (upperStr(armourHint->armourNames[j]) == u) return std::to_string(idx);
            return luaQuote(armourHint->armourNames[idx]);
        }
        return std::to_string(idx);
    };
    auto warheadNameOf = [&](int idx) -> std::string {
        if (armourHint && idx >= 0 && idx < kOrigWarheads && !armourHint->warheads[idx].name.empty()) {
            const std::string u = upperStr(armourHint->warheads[idx].name);
            for (int j = 0; j < idx; ++j)
                if (upperStr(armourHint->warheads[j].name) == u) return std::to_string(idx);
            return luaQuote(armourHint->warheads[idx].name);
        }
        return std::to_string(idx);
    };
    auto speedNameOf = [&](int idx) -> std::string {
        if (speedHint && idx >= 0 && idx < 4 && !speedHint->speedTypeNames[idx].empty())
            return luaQuote(speedHint->speedTypeNames[idx]);
        return std::to_string(idx);
    };
    auto weaponRefOf = [&](int idx) -> std::string {
        if (idx < 0) return "nil";
        if (idx < b.weaponCount) {
            const std::string n = readFixedStr(b.weaponNames[idx], 50);
            if (!n.empty()) {
                const std::string u = upperStr(n);
                for (int j = 0; j < idx; ++j)
                    if (upperStr(readFixedStr(b.weaponNames[j], 50)) == u) return std::to_string(idx);
                return luaQuote(n);
            }
        }
        return std::to_string(idx);
    };
    auto explosionRefOf = [&](int idx) -> std::string {
        if (idx < 0) return "nil";
        if (static_cast<std::size_t>(idx) < t.explosionNames.size() && !t.explosionNames[idx].empty()) {
            const std::string u = upperStr(t.explosionNames[idx]);
            for (int j = 0; j < idx; ++j)
                if (upperStr(t.explosionNames[j]) == u) return std::to_string(idx);
            return luaQuote(t.explosionNames[idx]);
        }
        return std::to_string(idx);
    };
    auto bldGroupRefOf = [&](int idx) -> std::string {
        if (idx < 0) return "nil";
        if (idx < kMaxBuildingTypes) {
            const std::string n = readFixedStr(b.buildingGroupNames[idx], 50);
            if (!n.empty()) {
                const std::string u = upperStr(n);
                for (int j = 0; j < idx; ++j)
                    if (upperStr(readFixedStr(b.buildingGroupNames[j], 50)) == u) return std::to_string(idx);
                return luaQuote(n);
            }
        }
        return std::to_string(idx);
    };
    auto unitGroupRefOf = [&](int idx) -> std::string {
        if (idx >= 0 && idx < kMaxUnitTypes) {
            const std::string n = readFixedStr(b.unitGroupNames[idx], 50);
            if (!n.empty()) {
                const std::string u = upperStr(n);
                for (int j = 0; j < idx; ++j)
                    if (upperStr(readFixedStr(b.unitGroupNames[j], 50)) == u) return std::to_string(idx);
                return luaQuote(n);
            }
        }
        return std::to_string(idx);
    };

    // 1. roles.lua: unitGroupNames, buildingGroupNames, groupIds[86]
    {
        std::ostringstream o;
        o << "-- Unit groups, building groups, and engine role IDs (from Templates.bin).\n"
          << "return {\n"
          << "  unitGroupCount = " << unsigned(b.unitGroupCount) << ",\n"
          << "  buildingGroupCount = " << unsigned(b.buildingGroupCount) << ",\n"
          << "  unitGroups = {\n";
        for (int i = 0; i < kMaxUnitTypes; ++i) {
            const std::string n = readFixedStr(b.unitGroupNames[i], 50);
            if (n.empty() && i >= b.unitGroupCount) continue;
            o << "    [" << i << "] = " << luaQuote(n) << ",\n";
        }
        o << "  },\n"
          << "  buildingGroups = {\n";
        for (int i = 0; i < kMaxBuildingTypes; ++i) {
            const std::string n = readFixedStr(b.buildingGroupNames[i], 50);
            if (n.empty() && i >= b.buildingGroupCount) continue;
            o << "    [" << i << "] = " << luaQuote(n) << ",\n";
        }
        o << "  },\n"
          << "  groupIds = {\n    ";
        for (int i = 0; i < 86; ++i) {
            if (i > 0) {
                if (i % 12 == 0) o << ",\n    ";
                else o << ", ";
            }
            o << int(b.groupIds[i]);
        }
        o << "\n  },\n}\n";
        writeTextFile((fs::path(rulesDir) / "roles.lua").string(), o.str());
    }

    // 2. art.lua: DATA.R16 frame layout counts per art slot
    {
        std::ostringstream o;
        o << "-- Sprite art frame counts in DATA.R16 (from Templates.bin).\n"
          << "return {\n"
          << "  unitArtCount = " << b.unitArtCount << ",\n"
          << "  buildingArtCount = " << b.buildingArtCount << ",\n"
          << "  projectileArtCount = " << unsigned(b.projectileArtCount) << ",\n"
          << "  animationArtCount = " << b.animationArtCount << ",\n"
          << "  unitArt = {\n";
        for (int i = 0; i < kMaxUnitArt; ++i) {
            if (i >= b.unitArtCount && b.unitArtAnimationFrames[i] == 0 && b.unitArtDirectionFrames[i] == 0) continue;
            o << "    [" << i << "] = { animFrames = " << b.unitArtAnimationFrames[i]
              << ", dirFrames = " << b.unitArtDirectionFrames[i] << " },\n";
        }
        o << "  },\n  buildingArtDirections = {\n";
        for (int i = 0; i < kMaxBuildingArt; ++i) {
            if (i >= b.buildingArtCount && b.buildingArtDirections[i] == 0) continue;
            o << "    [" << i << "] = " << b.buildingArtDirections[i] << ",\n";
        }
        o << "  },\n  projectileArtDirections = {\n";
        for (int i = 0; i < kMaxWeapons; ++i) {
            if (i >= b.projectileArtCount && b.projectileArtDirections[i] == 0) continue;
            o << "    [" << i << "] = " << b.projectileArtDirections[i] << ",\n";
        }
        o << "  },\n  buildupArtFrames = {\n    ";
        for (int i = 0; i < kMaxBuildingTypes; ++i) {
            if (i > 0) o << (i % 16 == 0 ? ",\n    " : ", ");
            o << unsigned(b.buildupArtFrames[i]);
        }
        o << "\n  },\n  buildingAnimationFrames = {\n    ";
        for (int i = 0; i < kMaxBuildingTypes; ++i) {
            if (i > 0) o << (i % 16 == 0 ? ",\n    " : ", ");
            o << unsigned(b.buildingAnimationFrames[i]);
        }
        o << "\n  },\n}\n";
        writeTextFile((fs::path(rulesDir) / "art.lua").string(), o.str());
    }

    // 3. explosions.lua (handles both 64 original and 128 extended)
    {
        std::ostringstream o;
        o << "-- Explosion & animation templates (from Templates.bin).\n"
          << "return {\n"
          << "  explosionCount = " << unsigned(b.explosionCount) << ",\n"
          << "  extended = " << (t.explosions.size() > kMaxOrigExplosions ? "true" : "false") << ",\n"
          << "  entries = {\n";
        for (std::size_t i = 0; i < t.explosions.size(); ++i) {
            const auto& e = t.explosions[i];
            const std::string& name = i < t.explosionNames.size() ? t.explosionNames[i] : "";
            const std::int32_t frames = i < t.animationArtFrames.size() ? t.animationArtFrames[i] : 0;
            const std::uint32_t flags = i < t.animationArtFlags.size() ? t.animationArtFlags[i] : 0;
            const bool empty = name.empty() && e.myIndex == 0 && e.muzzleFlashPattern == 0 && e.repeatCount == 0 &&
                               e.animationDelay == 0 && e.sound == 0 && frames == 0 && flags == 0;
            if (empty && i >= b.explosionCount) continue;
            o << "    [" << i << "] = { name = " << luaQuote(name) << ", myIndex = " << unsigned(e.myIndex)
              << ", muzzleFlashPattern = " << unsigned(e.muzzleFlashPattern)
              << ", repeatCount = " << unsigned(e.repeatCount) << ", animationDelay = " << unsigned(e.animationDelay)
              << ", sound = " << e.sound << ", frames = " << frames << ", flags = " << flags << " },\n";
        }
        o << "  },\n}\n";
        writeTextFile((fs::path(rulesDir) / "explosions.lua").string(), o.str());
    }

    // 4. weapons.lua
    {
        std::ostringstream o;
        o << "-- Weapon & projectile templates (from Templates.bin).\n"
          << "return {\n"
          << "  weaponCount = " << b.weaponCount << ",\n"
          << "  entries = {\n";
        for (int i = 0; i < kMaxWeapons; ++i) {
            const WeaponTemplate& w = b.weapons[i];
            const std::string name = readFixedStr(b.weaponNames[i], 50);
            if (i >= b.weaponCount && name.empty() && allZero(reinterpret_cast<const std::uint8_t*>(&w), sizeof w))
                continue;
            const std::string whRef = warheadNameOf(w.warhead);
            o << "    [" << i << "] = {\n"
              << "      name = " << luaQuote(name) << ",\n"
              << "      damage = " << w.damage << ",\n"
              << "      range = " << w.range << ",\n"
              << "      projectileSpeed = " << w.projectileSpeed << ",\n"
              << "      warhead = " << whRef << ",\n"
              << "      behavior = " << unsigned(w.behavior) << ",\n"
              << "      inaccuracy = " << unsigned(w.inaccuracy) << ",\n"
              << "      antiAircraft = "
              << (w.antiAircraft > 1 ? std::to_string(unsigned(w.antiAircraft)) : (w.antiAircraft ? "true" : "false"))
              << ",\n"
              << "      firingSound = " << w.firingSound << ",\n"
              << "      projectileArt = " << unsigned(w.projectileArt) << ",\n"
              << "      hitExplosion = " << explosionRefOf(w.hitExplosion) << ",\n"
              << "      trailExplosion = " << explosionRefOf(w.trailExplosion) << ",\n"
              << "      flags = " << w.flags << ",\n";
            if (w._unknown19 != 0) o << "      unknown19 = " << unsigned(w._unknown19) << ",\n";
            o << "    },\n";
        }
        o << "  },\n}\n";
        writeTextFile((fs::path(rulesDir) / "weapons.lua").string(), o.str());
    }

    // 5. buildings.lua
    {
        std::ostringstream o;
        o << "-- Building templates, upgrades & tech-tree prerequisites (from Templates.bin).\n"
          << "return {\n"
          << "  buildingCount = " << unsigned(b.buildingCount) << ",\n"
          << "  entries = {\n";
        for (int i = 0; i < kMaxBuildingTypes; ++i) {
            const BuildingTemplate& bt = b.buildings[i];
            const std::string name = readFixedStr(b.buildingNames[i], 450);
            if (i >= b.buildingCount && name.empty() && allZero(reinterpret_cast<const std::uint8_t*>(&bt), sizeof bt))
                continue;
            o << "    [" << i << "] = {\n"
              << "      name = " << luaQuote(name) << ",\n"
              << "      group = " << bldGroupRefOf(bt.buildingGroup) << ",\n"
              << "      houses = " << formatHousesMask(bt.ownerHouse) << ",\n"
              << "      hitPoints = " << bt.hitPoints << ",\n"
              << "      armor = " << armourNameOf(bt.armorType) << ",\n"
              << "      cost = " << bt.costBuild << ",\n"
              << "      buildSpeed = " << bt.buildSpeedBuild << ",\n"
              << "      techLevel = " << int(bt.techLevelBuild) << ",\n"
              << "      upgrades = {\n"
              << "        techLevels = { " << int(bt.techLevelUpgrade[0]) << ", " << int(bt.techLevelUpgrade[1]) << ", "
              << int(bt.techLevelUpgrade[2]) << " },\n"
              << "        costs = { " << bt.costUpgrade[0] << ", " << bt.costUpgrade[1] << ", " << bt.costUpgrade[2]
              << " },\n"
              << "        buildSpeeds = { " << bt.buildSpeedUpgrade[0] << ", " << bt.buildSpeedUpgrade[1] << ", "
              << bt.buildSpeedUpgrade[2] << " },\n"
              << "      },\n"
              << "      powerConsumption = " << bt.powerConsumption << ", -- negative = generates power\n"
              << "      requireEnoughPower = " << unsigned(bt.requireEnoughPower) << ",\n"
              << "      storageCapacity = " << bt.storageCapacity << ",\n"
              << "      sight = " << unsigned(bt.sightRadius) << ",\n"
              << "      prereq1 = { group = " << bldGroupRefOf(bt.prereq1BuildingGroup)
              << ", houses = " << formatHousesMask(bt.prereq1OwnerHouse)
              << ", upgrades = " << unsigned(bt.prereq1UpgradesNeeded) << " },\n"
              << "      prereq2 = { group = " << bldGroupRefOf(bt.prereq2BuildingGroup)
              << ", houses = " << formatHousesMask(bt.prereq2OwnerHouse)
              << ", upgrades = " << unsigned(bt.prereq2UpgradesNeeded) << " },\n"
              << "      footprintAll = " << formatFootprint4x4(bt.tilesOccupiedAll) << ",\n"
              << "      footprintSolid = " << formatFootprint4x4(bt.tilesOccupiedSolid) << ",\n"
              << "      exitPoint1 = { " << int(bt.exitPoint1X) << ", " << int(bt.exitPoint1Y) << " },\n"
              << "      exitPoint2 = { " << int(bt.exitPoint2X) << ", " << int(bt.exitPoint2Y) << " },\n"
              << "      specialBehavior = " << unsigned(bt.specialBehavior) << ",\n"
              << "      primaryWeapon = " << weaponRefOf(bt.primaryWeapon) << ",\n"
              << "      secondaryWeapon = " << weaponRefOf(bt.secondaryWeapon) << ",\n"
              << "      primaryWeaponLongDelay = " << unsigned(bt.primaryWeaponLongDelay) << ",\n"
              << "      barrelRotationSpeed = " << unsigned(bt.barrelRotationSpeed) << ",\n"
              << "      actLikeTurret = " << unsigned(bt.actLikeTurret) << ",\n"
              << "      screenShake = " << bt.screenShake << ",\n"
              << "      deathExplosion = " << explosionRefOf(bt.deathExplosion) << ",\n"
              << "      muzzleFlashExplosion = " << explosionRefOf(bt.muzzleFlashExplosion) << ",\n"
              << "      buildingArt = " << bt.buildingArt << ",\n"
              << "      barrelArt = " << bt.barrelArt << ",\n"
              << "      artWidth = " << unsigned(bt.artWidth) << ",\n"
              << "      artHeight = " << unsigned(bt.artHeight) << ",\n"
              << "      buildupFramesToShow = " << unsigned(bt.buildupFramesToShow) << ",\n"
              << "      buildupArt = " << unsigned(bt.buildupArt) << ",\n"
              << "      buildingAnimation = " << unsigned(bt.buildingAnimation) << ",\n"
              << "      animationSpeed = " << unsigned(bt.animationSpeed) << ",\n"
              << "      healthBarSize = " << unsigned(bt.healthBarSize) << ",\n"
              << "      sellPriority = " << unsigned(bt.sellPriority) << ",\n"
              << "      useName = " << unsigned(bt.useName) << ",\n"
              << "      flags = " << bt.flags << ",\n"
              << "      directionFrames = { ";
            for (int d = 0; d < 32; ++d) o << (d ? ", " : "") << unsigned(bt.directionFrames[d]);
            o << " },\n";
            if (bt._pad71 != 0) o << "      pad71 = " << unsigned(bt._pad71) << ",\n";
            if (bt._unused94 != 0) o << "      unused94 = " << unsigned(bt._unused94) << ",\n";
            if (bt._unused132 != 0) o << "      unused132 = " << unsigned(bt._unused132) << ",\n";
            writeByteSliceField(o, "      ", "modExtra", bt.modExtra, sizeof bt.modExtra);
            writeByteSliceField(o, "      ", "zeroTail", bt._zero, sizeof bt._zero);
            o << "    },\n";
        }
        o << "  },\n}\n";
        writeTextFile((fs::path(rulesDir) / "buildings.lua").string(), o.str());
    }

    // 6. units.lua
    {
        std::ostringstream o;
        o << "-- Unit templates & tech-tree prerequisites (from Templates.bin).\n"
          << "-- Note: prereq1.group also picks the factory building group the unit exits from!\n"
          << "return {\n"
          << "  unitCount = " << unsigned(b.unitCount) << ",\n"
          << "  entries = {\n";
        for (int i = 0; i < kMaxUnitTypes; ++i) {
            const UnitTemplate& ut = b.units[i];
            const std::string name = readFixedStr(b.unitNames[i], 450);
            if (i >= b.unitCount && name.empty() && allZero(reinterpret_cast<const std::uint8_t*>(&ut), sizeof ut))
                continue;
            o << "    [" << i << "] = {\n"
              << "      name = " << luaQuote(name) << ",\n"
              << "      group = " << unitGroupRefOf(ut.unitGroup) << ",\n"
              << "      houses = " << formatHousesMask(ut.ownerHouse) << ",\n"
              << "      isInfantry = " << unsigned(ut.isInfantry) << ",\n"
              << "      hitPoints = " << ut.hitPoints << ",\n"
              << "      armor = " << armourNameOf(ut.armorType) << ",\n"
              << "      speed = " << ut.speed << ",\n"
              << "      speedType = " << speedNameOf(ut.speedType) << ",\n"
              << "      unitRotationSpeed = " << unsigned(ut.unitRotationSpeed) << ",\n"
              << "      barrelRotationSpeed = " << unsigned(ut.barrelRotationSpeed) << ",\n"
              << "      sight = " << unsigned(ut.sightRadius) << ",\n"
              << "      cost = " << ut.cost << ",\n"
              << "      buildSpeed = " << ut.buildSpeed << ",\n"
              << "      techLevel = " << int(ut.techLevel) << ",\n"
              << "      availableInStarport = " << unsigned(ut.availableInStarport) << ",\n"
              << "      multiplayerOnly = " << unsigned(ut.multiplayerOnly) << ",\n"
              << "      prereq1 = { group = " << bldGroupRefOf(ut.prereq1BuildingGroup)
              << ", houses = " << formatHousesMask(ut.prereq1OwnerHouse)
              << ", upgrades = " << unsigned(ut.prereq1UpgradesNeeded) << " },\n"
              << "      prereq2 = { group = " << bldGroupRefOf(ut.prereq2BuildingGroup) << ", houses = "
              << formatHousesMask(t.unitPrereq2OwnerHouse[i])
              << ", upgrades = " << unsigned(t.unitPrereq2UpgradesNeeded[i]) << " },\n"
              << "      specialBehavior = " << unsigned(ut.specialBehavior) << ",\n"
              << "      canCrushInfantry = " << unsigned(ut.canCrushInfantry) << ",\n"
              << "      notEdible = " << unsigned(ut.notEdible) << ",\n"
              << "      storageCapacity = " << unsigned(ut.storageCapacity) << ",\n"
              << "      primaryWeapon = " << weaponRefOf(ut.primaryWeapon) << ",\n"
              << "      secondaryWeapon = " << weaponRefOf(ut.secondaryWeapon) << ",\n"
              << "      primaryWeaponLongDelay = " << unsigned(ut.primaryWeaponLongDelay) << ",\n"
              << "      primaryWeaponUseBarrel = " << unsigned(ut.primaryWeaponUseBarrel) << ",\n"
              << "      secondaryWeaponUseBarrel = " << unsigned(ut.secondaryWeaponUseBarrel) << ",\n"
              << "      primaryWeaponShootOffset = " << int(ut.primaryWeaponShootOffset) << ",\n"
              << "      primaryWeaponShootYOffset = " << int(ut.primaryWeaponShootYOffset) << ",\n"
              << "      secondaryWeaponShootYOffset = " << int(ut.secondaryWeaponShootYOffset) << ",\n"
              << "      weaponPriority = " << unsigned(ut.weaponPriority) << ",\n"
              << "      deathExplosion = " << explosionRefOf(ut.deathExplosion) << ",\n"
              << "      muzzleFlashExplosion = " << explosionRefOf(ut.muzzleFlashExplosion) << ",\n"
              << "      customDeathSound = " << ut.customDeathSound << ",\n"
              << "      unitArt = " << ut.unitArt << ",\n"
              << "      barrelArt = " << ut.barrelArt << ",\n"
              << "      healthBarSize = " << unsigned(ut.healthBarSize) << ",\n"
              << "      useName = " << unsigned(ut.useName) << ",\n"
              << "      flags = " << ut.flags << ",\n"
              << "      voicePriority = " << ut.voicePriority << ",\n"
              << "      voices = { ";
            for (int v = 0; v < 18; ++v) o << (v ? ", " : "") << ut.voices[v];
            o << " },\n"
              << "      directionFrames = { ";
            for (int d = 0; d < 32; ++d) o << (d ? ", " : "") << unsigned(ut.directionFrames[d]);
            o << " },\n";
            if (ut._pad19 != 0) o << "      pad19 = " << unsigned(ut._pad19) << ",\n";
            if (ut._unused46 != 0) o << "      unused46 = " << unsigned(ut._unused46) << ",\n";
            if (ut._unused52 != 0) o << "      unused52 = " << unsigned(ut._unused52) << ",\n";
            writeByteSliceField(o, "      ", "modExtra", ut.modExtra, sizeof ut.modExtra);
            writeByteSliceField(o, "      ", "zeroTail", ut._zero, sizeof ut._zero);
            o << "    },\n";
        }
        o << "  },\n}\n";
        writeTextFile((fs::path(rulesDir) / "units.lua").string(), o.str());
    }

    // 7. templates.lua master entry point
    {
        std::ostringstream o;
        o << "-- Master Templates entry point (loads roles, art, explosions, weapons, buildings, units).\n"
          << "return {\n"
          << "  roles      = require(\"rules.roles\"),\n"
          << "  art        = require(\"rules.art\"),\n"
          << "  explosions = require(\"rules.explosions\"),\n"
          << "  weapons    = require(\"rules.weapons\"),\n"
          << "  buildings  = require(\"rules.buildings\"),\n"
          << "  units      = require(\"rules.units\"),\n"
          << "}\n";
        writeTextFile((fs::path(rulesDir) / "templates.lua").string(), o.str());
    }
}

Templates loadTemplatesFromLua(const std::string& templatesLuaPath, const std::vector<std::string>& searchLuaRoots,
                               const ArmourTable* armourHint, const SpeedTable* speedHint) {
    LuaVm vm(searchLuaRoots, 25'000'000);
    vm.runFile(templatesLuaPath, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(templatesLuaPath + ": expected table");

    Templates t{};
    auto& b = t.bin;

    std::unordered_map<std::string, int> armourMap, warheadMap, speedMap, unitGroupMap, bldGroupMap, weaponMap, explosionMap;
    if (armourHint) {
        for (int i = 0; i < kOrigArmourTypes; ++i)
            if (!armourHint->armourNames[i].empty() && !armourMap.count(upperStr(armourHint->armourNames[i])))
                armourMap[upperStr(armourHint->armourNames[i])] = i;
        for (int i = 0; i < kOrigWarheads; ++i)
            if (!armourHint->warheads[i].name.empty() && !warheadMap.count(upperStr(armourHint->warheads[i].name)))
                warheadMap[upperStr(armourHint->warheads[i].name)] = i;
    }
    if (speedHint) {
        for (int i = 0; i < 4; ++i)
            if (!speedHint->speedTypeNames[i].empty()) speedMap[upperStr(speedHint->speedTypeNames[i])] = i;
    }

    // 1. roles
    lua_getfield(L, -1, "roles");
    if (lua_istable(L, -1)) {
        b.unitGroupCount = static_cast<std::uint8_t>(getFieldU32(L, -1, "unitGroupCount", 0));
        b.buildingGroupCount = static_cast<std::uint8_t>(getFieldU32(L, -1, "buildingGroupCount", 0));
        lua_getfield(L, -1, "unitGroups");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxUnitTypes && lua_isstring(L, -1)) {
                        const std::string s = lua_tostring(L, -1);
                        copyFixedStr(b.unitGroupNames[i], 50, s);
                        if (!s.empty() && !unitGroupMap.count(upperStr(s))) unitGroupMap[upperStr(s)] = i;
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "buildingGroups");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxBuildingTypes && lua_isstring(L, -1)) {
                        const std::string s = lua_tostring(L, -1);
                        copyFixedStr(b.buildingGroupNames[i], 50, s);
                        if (!s.empty() && !bldGroupMap.count(upperStr(s))) bldGroupMap[upperStr(s)] = i;
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "groupIds");
        if (lua_istable(L, -1)) {
            for (int i = 0; i < 86; ++i) {
                lua_rawgeti(L, -1, i + 1);
                b.groupIds[i] = static_cast<std::int8_t>(luaL_optinteger(L, -1, 0));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 2. art
    lua_getfield(L, -1, "art");
    if (lua_istable(L, -1)) {
        b.unitArtCount = getFieldInt(L, -1, "unitArtCount", 0);
        b.buildingArtCount = getFieldInt(L, -1, "buildingArtCount", 0);
        b.projectileArtCount = static_cast<std::uint8_t>(getFieldU32(L, -1, "projectileArtCount", 0));
        b.animationArtCount = getFieldInt(L, -1, "animationArtCount", 0);

        lua_getfield(L, -1, "unitArt");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxUnitArt) {
                        b.unitArtAnimationFrames[i] = getFieldInt(L, -1, "animFrames", 0);
                        b.unitArtDirectionFrames[i] = getFieldInt(L, -1, "dirFrames", 0);
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "buildingArtDirections");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxBuildingArt) b.buildingArtDirections[i] = static_cast<int>(luaL_optinteger(L, -1, 0));
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "projectileArtDirections");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxWeapons) b.projectileArtDirections[i] = static_cast<int>(luaL_optinteger(L, -1, 0));
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "buildupArtFrames");
        if (lua_istable(L, -1)) {
            for (int i = 0; i < kMaxBuildingTypes; ++i) {
                lua_rawgeti(L, -1, i + 1);
                b.buildupArtFrames[i] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "buildingAnimationFrames");
        if (lua_istable(L, -1)) {
            for (int i = 0; i < kMaxBuildingTypes; ++i) {
                lua_rawgeti(L, -1, i + 1);
                b.buildingAnimationFrames[i] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 3. explosions
    lua_getfield(L, -1, "explosions");
    if (lua_istable(L, -1)) {
        b.explosionCount = static_cast<std::uint8_t>(getFieldU32(L, -1, "explosionCount", 0));
        const bool ext = getFieldInt(L, -1, "extended", 0) != 0;
        const std::size_t cap = ext ? kMaxExplosions : kMaxOrigExplosions;
        t.explosions.assign(cap, ExplosionTemplate{});
        t.explosionNames.assign(cap, std::string{});
        t.animationArtFrames.assign(cap, 0);
        t.animationArtFlags.assign(cap, 0);

        lua_getfield(L, -1, "entries");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && static_cast<std::size_t>(i) < kMaxExplosions) {
                        if (static_cast<std::size_t>(i) >= t.explosions.size()) {
                            t.explosions.resize(kMaxExplosions);
                            t.explosionNames.resize(kMaxExplosions);
                            t.animationArtFrames.resize(kMaxExplosions, 0);
                            t.animationArtFlags.resize(kMaxExplosions, 0);
                        }
                        auto& e = t.explosions[i];
                        const std::string name = getFieldStr(L, -1, "name");
                        e.myIndex = static_cast<std::uint8_t>(getFieldU32(L, -1, "myIndex", i));
                        e.muzzleFlashPattern = static_cast<std::uint8_t>(getFieldU32(L, -1, "muzzleFlashPattern", 0));
                        e.repeatCount = static_cast<std::uint8_t>(getFieldU32(L, -1, "repeatCount", 0));
                        e.animationDelay = static_cast<std::uint8_t>(getFieldU32(L, -1, "animationDelay", 0));
                        e.sound = getFieldInt(L, -1, "sound", 0);
                        t.explosionNames[i] = name;
                        t.animationArtFrames[i] = getFieldInt(L, -1, "frames", 0);
                        t.animationArtFlags[i] = getFieldU32(L, -1, "flags", 0);
                        if (!name.empty() && !explosionMap.count(upperStr(name))) explosionMap[upperStr(name)] = i;
                        if (i < kMaxOrigExplosions) {
                            b.explosions[i] = e;
                            copyFixedStr(b.explosionNames[i], 50, name);
                            b.animationArtFrames[i] = t.animationArtFrames[i];
                            b.animationArtFlags[i] = t.animationArtFlags[i];
                        }
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 4. weapons
    lua_getfield(L, -1, "weapons");
    if (lua_istable(L, -1)) {
        b.weaponCount = getFieldInt(L, -1, "weaponCount", 0);
        lua_getfield(L, -1, "entries");
        if (lua_istable(L, -1)) {
            // Pass 1: weapon names so units/buildings can reference weapons by name.
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxWeapons) {
                        const std::string name = getFieldStr(L, -1, "name");
                        copyFixedStr(b.weaponNames[i], 50, name);
                        if (!name.empty() && !weaponMap.count(upperStr(name))) weaponMap[upperStr(name)] = i;
                    }
                }
                lua_pop(L, 1);
            }
            // Pass 2: weapon fields.
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxWeapons) {
                        WeaponTemplate& w = b.weapons[i];
                        w.damage = getFieldU32(L, -1, "damage", 0);
                        w.range = getFieldU32(L, -1, "range", 0);
                        w.projectileSpeed = getFieldU32(L, -1, "projectileSpeed", 0);
                        lua_getfield(L, -1, "warhead");
                        w.warhead = static_cast<std::uint8_t>(resolveNamedOrIndex(L, -1, warheadMap, 0));
                        lua_pop(L, 1);
                        w.behavior = static_cast<std::uint8_t>(getFieldU32(L, -1, "behavior", 0));
                        w.inaccuracy = static_cast<std::uint8_t>(getFieldU32(L, -1, "inaccuracy", 0));
                        w.antiAircraft = static_cast<std::uint8_t>(getFieldInt(L, -1, "antiAircraft", 0));
                        w.firingSound = getFieldInt(L, -1, "firingSound", -1);
                        w.projectileArt = static_cast<std::uint8_t>(getFieldU32(L, -1, "projectileArt", 0));
                        lua_getfield(L, -1, "hitExplosion");
                        w.hitExplosion = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, explosionMap, -1));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "trailExplosion");
                        w.trailExplosion = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, explosionMap, -1));
                        lua_pop(L, 1);
                        w.flags = getFieldU32(L, -1, "flags", 0);
                        w._unknown19 = static_cast<std::uint8_t>(getFieldU32(L, -1, "unknown19", 0));
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 5. buildings
    lua_getfield(L, -1, "buildings");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "buildingCount");
        const bool explicitBldCount = lua_isinteger(L, -1) != 0;
        if (explicitBldCount) b.buildingCount = static_cast<std::uint8_t>(lua_tointeger(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, -1, "entries");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxBuildingTypes) {
                        if (!explicitBldCount && i + 1 > b.buildingCount) b.buildingCount = static_cast<std::uint8_t>(i + 1);
                        BuildingTemplate& bt = b.buildings[i];
                        copyFixedStr(b.buildingNames[i], 450, getFieldStr(L, -1, "name"));
                        lua_getfield(L, -1, "group");
                        bt.buildingGroup = static_cast<std::uint8_t>(resolveNamedOrIndex(L, -1, bldGroupMap, 0));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "houses");
                        bt.ownerHouse = readHousesMask(L, -1, 0);
                        lua_pop(L, 1);
                        bt.hitPoints = getFieldU32(L, -1, "hitPoints", 0);
                        lua_getfield(L, -1, "armor");
                        bt.armorType = static_cast<std::uint8_t>(resolveNamedOrIndex(L, -1, armourMap, 0));
                        lua_pop(L, 1);
                        bt.costBuild = getFieldU32(L, -1, "cost", 0);
                        bt.buildSpeedBuild = getFieldU32(L, -1, "buildSpeed", 0);
                        bt.techLevelBuild = static_cast<std::int8_t>(getFieldInt(L, -1, "techLevel", -1));
                        bt.techLevelUpgrade[0] = bt.techLevelUpgrade[1] = bt.techLevelUpgrade[2] = -1;
                        lua_getfield(L, -1, "upgrades");
                        if (lua_istable(L, -1)) {
                            lua_getfield(L, -1, "techLevels");
                            if (lua_istable(L, -1)) {
                                for (int k = 0; k < 3; ++k) {
                                    lua_rawgeti(L, -1, k + 1);
                                    bt.techLevelUpgrade[k] = static_cast<std::int8_t>(luaL_optinteger(L, -1, -1));
                                    lua_pop(L, 1);
                                }
                            }
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "costs");
                            if (lua_istable(L, -1)) {
                                for (int k = 0; k < 3; ++k) {
                                    lua_rawgeti(L, -1, k + 1);
                                    bt.costUpgrade[k] = static_cast<std::uint32_t>(luaL_optinteger(L, -1, 0));
                                    lua_pop(L, 1);
                                }
                            }
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "buildSpeeds");
                            if (lua_istable(L, -1)) {
                                for (int k = 0; k < 3; ++k) {
                                    lua_rawgeti(L, -1, k + 1);
                                    bt.buildSpeedUpgrade[k] = static_cast<std::uint32_t>(luaL_optinteger(L, -1, 0));
                                    lua_pop(L, 1);
                                }
                            }
                            lua_pop(L, 1);
                        }
                        lua_pop(L, 1);

                        bt.powerConsumption = getFieldInt(L, -1, "powerConsumption", 0);
                        bt.requireEnoughPower = static_cast<std::uint8_t>(getFieldU32(L, -1, "requireEnoughPower", 0));
                        bt.storageCapacity = getFieldU32(L, -1, "storageCapacity", 0);
                        bt.sightRadius = static_cast<std::uint8_t>(getFieldU32(L, -1, "sight", 0));

                        bt.prereq1BuildingGroup = -1;
                        lua_getfield(L, -1, "prereq1");
                        if (lua_istable(L, -1)) {
                            lua_getfield(L, -1, "group");
                            bt.prereq1BuildingGroup = resolveNamedOrIndex(L, -1, bldGroupMap, -1);
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "houses");
                            bt.prereq1OwnerHouse = readHousesMask(L, -1, 0);
                            lua_pop(L, 1);
                            bt.prereq1UpgradesNeeded = static_cast<std::uint8_t>(getFieldU32(L, -1, "upgrades", 0));
                        }
                        lua_pop(L, 1);

                        bt.prereq2BuildingGroup = -1;
                        lua_getfield(L, -1, "prereq2");
                        if (lua_istable(L, -1)) {
                            lua_getfield(L, -1, "group");
                            bt.prereq2BuildingGroup = resolveNamedOrIndex(L, -1, bldGroupMap, -1);
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "houses");
                            bt.prereq2OwnerHouse = readHousesMask(L, -1, 0);
                            lua_pop(L, 1);
                            bt.prereq2UpgradesNeeded = static_cast<std::uint8_t>(getFieldU32(L, -1, "upgrades", 0));
                        }
                        lua_pop(L, 1);

                        lua_getfield(L, -1, "footprintAll");
                        bt.tilesOccupiedAll = readFootprint4x4(L, -1, 0);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "footprintSolid");
                        bt.tilesOccupiedSolid = readFootprint4x4(L, -1, 0);
                        lua_pop(L, 1);

                        lua_getfield(L, -1, "exitPoint1");
                        if (lua_istable(L, -1)) {
                            lua_rawgeti(L, -1, 1);
                            bt.exitPoint1X = static_cast<std::int8_t>(luaL_optinteger(L, -1, 0));
                            lua_pop(L, 1);
                            lua_rawgeti(L, -1, 2);
                            bt.exitPoint1Y = static_cast<std::int8_t>(luaL_optinteger(L, -1, 0));
                            lua_pop(L, 1);
                        }
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "exitPoint2");
                        if (lua_istable(L, -1)) {
                            lua_rawgeti(L, -1, 1);
                            bt.exitPoint2X = static_cast<std::int8_t>(luaL_optinteger(L, -1, 0));
                            lua_pop(L, 1);
                            lua_rawgeti(L, -1, 2);
                            bt.exitPoint2Y = static_cast<std::int8_t>(luaL_optinteger(L, -1, 0));
                            lua_pop(L, 1);
                        }
                        lua_pop(L, 1);

                        bt.specialBehavior = static_cast<std::uint8_t>(getFieldU32(L, -1, "specialBehavior", 0));
                        lua_getfield(L, -1, "primaryWeapon");
                        bt.primaryWeapon = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, weaponMap, -1));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "secondaryWeapon");
                        bt.secondaryWeapon = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, weaponMap, -1));
                        lua_pop(L, 1);
                        bt.primaryWeaponLongDelay = static_cast<std::uint8_t>(getFieldU32(L, -1, "primaryWeaponLongDelay", 0));
                        bt.barrelRotationSpeed = static_cast<std::uint8_t>(getFieldU32(L, -1, "barrelRotationSpeed", 0));
                        bt.actLikeTurret = static_cast<std::uint8_t>(getFieldU32(L, -1, "actLikeTurret", 0));
                        bt.screenShake = getFieldU32(L, -1, "screenShake", 0);
                        lua_getfield(L, -1, "deathExplosion");
                        bt.deathExplosion = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, explosionMap, -1));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "muzzleFlashExplosion");
                        bt.muzzleFlashExplosion = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, explosionMap, -1));
                        lua_pop(L, 1);
                        bt.buildingArt = getFieldInt(L, -1, "buildingArt", -1);
                        bt.barrelArt = getFieldInt(L, -1, "barrelArt", -1);
                        bt.artWidth = static_cast<std::uint8_t>(getFieldU32(L, -1, "artWidth", 0));
                        bt.artHeight = static_cast<std::uint8_t>(getFieldU32(L, -1, "artHeight", 0));
                        bt.buildupFramesToShow = static_cast<std::uint8_t>(getFieldU32(L, -1, "buildupFramesToShow", 0));
                        bt.buildupArt = static_cast<std::uint8_t>(getFieldU32(L, -1, "buildupArt", 0));
                        bt.buildingAnimation = static_cast<std::uint8_t>(getFieldU32(L, -1, "buildingAnimation", 0));
                        bt.animationSpeed = static_cast<std::uint8_t>(getFieldU32(L, -1, "animationSpeed", 0));
                        bt.healthBarSize = static_cast<std::uint8_t>(getFieldU32(L, -1, "healthBarSize", 0));
                        bt.sellPriority = static_cast<std::uint8_t>(getFieldU32(L, -1, "sellPriority", 0));
                        bt.useName = static_cast<std::uint8_t>(getFieldU32(L, -1, "useName", 0));
                        bt.flags = getFieldU32(L, -1, "flags", 0);
                        bt._pad71 = static_cast<std::uint8_t>(getFieldU32(L, -1, "pad71", 0));
                        bt._unused94 = static_cast<std::uint8_t>(getFieldU32(L, -1, "unused94", 0));
                        bt._unused132 = static_cast<std::uint8_t>(getFieldU32(L, -1, "unused132", 0));

                        lua_getfield(L, -1, "directionFrames");
                        if (lua_istable(L, -1)) {
                            for (int d = 0; d < 32; ++d) {
                                lua_rawgeti(L, -1, d + 1);
                                bt.directionFrames[d] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0));
                                lua_pop(L, 1);
                            }
                        }
                        lua_pop(L, 1);
                        readByteSliceField(L, -1, "modExtra", bt.modExtra, sizeof bt.modExtra);
                        readByteSliceField(L, -1, "zeroTail", bt._zero, sizeof bt._zero);
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 6. units
    lua_getfield(L, -1, "units");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "unitCount");
        const bool explicitUnitCount = lua_isinteger(L, -1) != 0;
        if (explicitUnitCount) b.unitCount = static_cast<std::uint8_t>(lua_tointeger(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, -1, "entries");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                    const int i = static_cast<int>(lua_tointeger(L, -2));
                    if (i >= 0 && i < kMaxUnitTypes) {
                        if (!explicitUnitCount && i + 1 > b.unitCount) b.unitCount = static_cast<std::uint8_t>(i + 1);
                        UnitTemplate& ut = b.units[i];
                        copyFixedStr(b.unitNames[i], 450, getFieldStr(L, -1, "name"));
                        lua_getfield(L, -1, "group");
                        ut.unitGroup = static_cast<std::uint8_t>(resolveNamedOrIndex(L, -1, unitGroupMap, 0));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "houses");
                        ut.ownerHouse = readHousesMask(L, -1, 0);
                        lua_pop(L, 1);
                        ut.isInfantry = static_cast<std::uint8_t>(getFieldU32(L, -1, "isInfantry", 0));
                        ut.hitPoints = getFieldU32(L, -1, "hitPoints", 0);
                        lua_getfield(L, -1, "armor");
                        ut.armorType = static_cast<std::uint8_t>(resolveNamedOrIndex(L, -1, armourMap, 0));
                        lua_pop(L, 1);
                        ut.speed = getFieldU32(L, -1, "speed", 0);
                        lua_getfield(L, -1, "speedType");
                        ut.speedType = static_cast<std::uint8_t>(resolveNamedOrIndex(L, -1, speedMap, 0));
                        lua_pop(L, 1);
                        ut.unitRotationSpeed = static_cast<std::uint8_t>(getFieldU32(L, -1, "unitRotationSpeed", 0));
                        ut.barrelRotationSpeed = static_cast<std::uint8_t>(getFieldU32(L, -1, "barrelRotationSpeed", 0));
                        ut.sightRadius = static_cast<std::uint8_t>(getFieldU32(L, -1, "sight", 0));
                        ut.cost = getFieldU32(L, -1, "cost", 0);
                        ut.buildSpeed = getFieldU32(L, -1, "buildSpeed", 0);
                        ut.techLevel = static_cast<std::int8_t>(getFieldInt(L, -1, "techLevel", -1));
                        ut.availableInStarport = static_cast<std::uint8_t>(getFieldU32(L, -1, "availableInStarport", 0));
                        ut.multiplayerOnly = static_cast<std::uint8_t>(getFieldU32(L, -1, "multiplayerOnly", 0));

                        ut.prereq1BuildingGroup = -1;
                        lua_getfield(L, -1, "prereq1");
                        if (lua_istable(L, -1)) {
                            lua_getfield(L, -1, "group");
                            ut.prereq1BuildingGroup = resolveNamedOrIndex(L, -1, bldGroupMap, -1);
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "houses");
                            ut.prereq1OwnerHouse = readHousesMask(L, -1, 0);
                            lua_pop(L, 1);
                            ut.prereq1UpgradesNeeded = static_cast<std::uint8_t>(getFieldU32(L, -1, "upgrades", 0));
                        }
                        lua_pop(L, 1);

                        ut.prereq2BuildingGroup = -1;
                        lua_getfield(L, -1, "prereq2");
                        if (lua_istable(L, -1)) {
                            lua_getfield(L, -1, "group");
                            ut.prereq2BuildingGroup = resolveNamedOrIndex(L, -1, bldGroupMap, -1);
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "houses");
                            t.unitPrereq2OwnerHouse[i] = readHousesMask(L, -1, 0);
                            lua_pop(L, 1);
                            t.unitPrereq2UpgradesNeeded[i] = static_cast<std::uint8_t>(getFieldU32(L, -1, "upgrades", 0));
                        }
                        lua_pop(L, 1);

                        ut.specialBehavior = static_cast<std::uint8_t>(getFieldU32(L, -1, "specialBehavior", 0));
                        ut.canCrushInfantry = static_cast<std::uint8_t>(getFieldU32(L, -1, "canCrushInfantry", 0));
                        ut.notEdible = static_cast<std::uint8_t>(getFieldU32(L, -1, "notEdible", 0));
                        ut.storageCapacity = static_cast<std::uint8_t>(getFieldU32(L, -1, "storageCapacity", 0));
                        lua_getfield(L, -1, "primaryWeapon");
                        ut.primaryWeapon = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, weaponMap, -1));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "secondaryWeapon");
                        ut.secondaryWeapon = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, weaponMap, -1));
                        lua_pop(L, 1);
                        ut.primaryWeaponLongDelay = static_cast<std::uint8_t>(getFieldU32(L, -1, "primaryWeaponLongDelay", 0));
                        ut.primaryWeaponUseBarrel = static_cast<std::uint8_t>(getFieldU32(L, -1, "primaryWeaponUseBarrel", 0));
                        ut.secondaryWeaponUseBarrel = static_cast<std::uint8_t>(getFieldU32(L, -1, "secondaryWeaponUseBarrel", 0));
                        ut.primaryWeaponShootOffset = static_cast<std::int8_t>(getFieldInt(L, -1, "primaryWeaponShootOffset", 0));
                        ut.primaryWeaponShootYOffset = static_cast<std::int8_t>(getFieldInt(L, -1, "primaryWeaponShootYOffset", 0));
                        ut.secondaryWeaponShootYOffset = static_cast<std::int8_t>(getFieldInt(L, -1, "secondaryWeaponShootYOffset", 0));
                        ut.weaponPriority = static_cast<std::uint8_t>(getFieldU32(L, -1, "weaponPriority", 0));
                        lua_getfield(L, -1, "deathExplosion");
                        ut.deathExplosion = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, explosionMap, -1));
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "muzzleFlashExplosion");
                        ut.muzzleFlashExplosion = static_cast<std::int8_t>(resolveNamedOrIndex(L, -1, explosionMap, -1));
                        lua_pop(L, 1);
                        ut.customDeathSound = getFieldU32(L, -1, "customDeathSound", 0);
                        ut.unitArt = getFieldInt(L, -1, "unitArt", -1);
                        ut.barrelArt = getFieldInt(L, -1, "barrelArt", -1);
                        ut.healthBarSize = static_cast<std::uint8_t>(getFieldU32(L, -1, "healthBarSize", 0));
                        ut.useName = static_cast<std::uint8_t>(getFieldU32(L, -1, "useName", 0));
                        ut.flags = getFieldU32(L, -1, "flags", 0);
                        ut.voicePriority = getFieldU32(L, -1, "voicePriority", 0);
                        ut._pad19 = static_cast<std::uint8_t>(getFieldU32(L, -1, "pad19", 0));
                        ut._unused46 = static_cast<std::uint8_t>(getFieldU32(L, -1, "unused46", 0));
                        ut._unused52 = static_cast<std::uint8_t>(getFieldU32(L, -1, "unused52", 0));

                        lua_getfield(L, -1, "voices");
                        if (lua_istable(L, -1)) {
                            for (int v = 0; v < 18; ++v) {
                                lua_rawgeti(L, -1, v + 1);
                                ut.voices[v] = static_cast<std::uint32_t>(luaL_optinteger(L, -1, 0));
                                lua_pop(L, 1);
                            }
                        }
                        lua_pop(L, 1);

                        lua_getfield(L, -1, "directionFrames");
                        if (lua_istable(L, -1)) {
                            for (int d = 0; d < 32; ++d) {
                                lua_rawgeti(L, -1, d + 1);
                                ut.directionFrames[d] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0));
                                lua_pop(L, 1);
                            }
                        }
                        lua_pop(L, 1);
                        readByteSliceField(L, -1, "modExtra", ut.modExtra, sizeof ut.modExtra);
                        readByteSliceField(L, -1, "zeroTail", ut._zero, sizeof ut._zero);
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 2);

    if (t.explosions.empty()) {
        t.explosions.resize(kMaxOrigExplosions);
        t.explosionNames.resize(kMaxOrigExplosions);
        t.animationArtFrames.resize(kMaxOrigExplosions, 0);
        t.animationArtFlags.resize(kMaxOrigExplosions, 0);
    }
    t.recomputeTables();
    return t;
}

}  // namespace d2k::formats
