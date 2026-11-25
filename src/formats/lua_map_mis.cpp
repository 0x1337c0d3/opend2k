#include "formats/lua_map_mis.hpp"

#include "formats/language.hpp"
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

namespace fs = std::filesystem;

namespace {

constexpr const char* kHouseNames[8] = {
    "Atreides", "Harkonnen", "Ordos", "Emperor", "Fremen", "Smugglers", "Mercenaries", "Sandworm",
};

constexpr const char* kDiplomacyNames[3] = {"Ally", "Enemy", "Neutral"};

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

std::uint32_t rdU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::int32_t rdI32(const std::uint8_t* p) { return static_cast<std::int32_t>(rdU32(p)); }

void wrU32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xff);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xff);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xff);
}

int houseIdFromLua(lua_State* L, int idx, int def = 0) {
    if (lua_isinteger(L, idx)) return static_cast<int>(lua_tointeger(L, idx));
    if (const char* s = lua_tostring(L, idx)) {
        const std::string u = upperStr(s);
        for (int i = 0; i < 8; ++i)
            if (u == upperStr(kHouseNames[i])) return i;
    }
    return def;
}

int diplomacyFromLua(lua_State* L, int idx, int def = 1) {
    if (lua_isinteger(L, idx)) return static_cast<int>(lua_tointeger(L, idx));
    if (const char* s = lua_tostring(L, idx)) {
        const std::string u = upperStr(s);
        if (u == "ALLY" || u == "0") return 0;
        if (u == "ENEMY" || u == "1") return 1;
        if (u == "NEUTRAL" || u == "2") return 2;
    }
    return def;
}

struct IdName {
    int id;
    const char* name;
};

constexpr IdName kConditionTypes[] = {
    {0, "BuildingExists"},    {1, "UnitExists"},        {2, "Interval"},          {3, "Timer"},
    {4, "Casualties"},        {5, "BaseDestroyed"},     {6, "UnitsDestroyed"},    {7, "Revealed"},
    {8, "Credits"},           {9, "Flag"},              {10, "RandomChance"},     {11, "RandomInterval"},
    {12, "Diplomacy"},        {13, "Difficulty"},       {14, "CheckUnits"},       {15, "CheckBuildings"},
    {16, "CheckCrates"},      {17, "CheckTiles"},       {18, "SpiceInArea"},      {19, "DamageInArea"},
    {20, "Power"},            {21, "BuildingUpgrades"}, {22, "StarportStock"},    {23, "StarportCost"},
    {24, "StarportPick"},     {25, "StarportDelivery"}, {27, "BuildingIcon"},     {28, "UnitIcon"},
    {29, "UpgradeIcon"},      {30, "SpiceHarvested"},   {31, "UnitsBuilt"},       {32, "BuildingsBuilt"},
    {33, "UnitsLost"},        {34, "BuildingsLost"},    {35, "UnitsKilled"},      {36, "BuildingsKilled"},
    {37, "SideProperty"},     {38, "AiProperty"},       {39, "MemoryValue"},      {40, "VariableValue"},
    {41, "VariableChanged"},
};

constexpr IdName kEventTypes[] = {
    {0, "Reinforcement"},          {1, "StarportDelivery"},       {2, "Allegiance"},
    {3, "Leave"},                  {4, "Beserk"},                 {5, "PlaySound"},
    {6, "SetBuildRate"},           {7, "SetAttackBuildingRate"},  {8, "SetCash"},
    {9, "SetTech"},                {10, "Win"},                   {11, "Lose"},
    {12, "SwitchMySide"},          {13, "HideMap"},               {14, "Reveal"},
    {15, "SetTimer"},              {16, "HideTimer"},             {17, "ShowMessage"},
    {18, "UnitSpawn"},             {19, "SetFlag"},               {20, "UnBlockEvent"},
    {21, "PlayMusic"},             {22, "DamageTiles"},           {23, "AddUnit"},
    {24, "AddBuilding"},           {25, "AddBullet"},             {26, "AddExplosion"},
    {27, "AddCrate"},              {28, "AddConcrete"},           {29, "SpiceBloom"},
    {30, "ShakeScreen"},           {31, "ChangeViewport"},        {32, "ChangeMapBlock"},
    {33, "TransformTiles"},        {34, "AddBuildingDestruct"},   {35, "AddHomingBullet"},
    {36, "ActivateTimer"},         {37, "RemoveMessage"},         {38, "SetMessageColor"},
    {39, "SetTooltip"},            {40, "TransferCredits"},       {41, "SetBuildingUpgrades"},
    {42, "SetStarportStock"},      {43, "SetStarportCost"},       {44, "ChangeStarportUnit"},
    {46, "SetAiProperty"},         {50, "DestroyUnit"},           {51, "DamageHealUnit"},
    {52, "ChangeUnitOwner"},       {53, "ChangeUnitType"},        {54, "SetUnitFlag"},
    {55, "SetUnitProperty"},       {56, "SelectUnit"},            {57, "AirliftUnit"},
    {60, "DestroyBuilding"},       {61, "DamageHealBuilding"},    {62, "ChangeBuildingOwner"},
    {63, "ChangeBuildingType"},    {64, "SetBuildingFlag"},       {65, "SetBuildingProperty"},
    {66, "SelectBuilding"},        {70, "RemoveCrate"},           {71, "PickupCrate"},
    {74, "ChangeTile"},            {75, "SetTileAttribute"},      {76, "SetTileProperty"},
    {77, "RevealTile"},            {78, "HideTile"},              {80, "OrderUnitMove"},
    {84, "OrderUnitAttackUnit"},   {85, "OrderUnitAttackBuilding"},{86, "OrderUnitAttackTile"},
    {87, "OrderUnitGuard"},        {88, "OrderUnitScatter"},      {89, "OrderUnitRetreat"},
    {90, "OrderUnitDeploy"},       {96, "OrderStop"},             {120, "SetVariable"},
    {121, "GetVariable"},          {122, "SetFloatVariable"},     {125, "GetRandomValue"},
    {130, "GetUnitCount"},         {131, "GetBuildingCount"},     {160, "GetGameTicks"},
    {161, "GetMySideId"},          {162, "GetDifficulty"},        {233, "CallableBlockStart"},
    {234, "HookBlockStart"},       {235, "ExecuteBlock"},         {236, "ExitFromBlock"},
    {237, "If"},                   {238, "ElseIf"},               {239, "Else"},
    {240, "LoopWhile"},            {241, "LoopValuesFromRange"},  {242, "LoopCoordsFromArea"},
    {246, "LoopUnits"},            {247, "LoopBuildings"},        {252, "LoopSides"},
    {253, "BreakLoop"},            {254, "ContinueLoop"},         {255, "End"},
};

std::string nameForId(std::span<const IdName> table, int id) {
    for (const auto& e : table)
        if (e.id == id) return luaQuote(e.name);
    return std::to_string(id);
}

int idForLua(lua_State* L, int idx, std::span<const IdName> table, int def = 0) {
    if (lua_isinteger(L, idx)) return static_cast<int>(lua_tointeger(L, idx));
    if (const char* s = lua_tostring(L, idx)) {
        const std::string u = upperStr(s);
        for (const auto& e : table)
            if (u == upperStr(e.name)) return e.id;
        char* end = nullptr;
        const long n = std::strtol(s, &end, 10);
        if (end && *end == '\0') return static_cast<int>(n);
    }
    return def;
}

int fInt(lua_State* L, int tbl, const char* k, int def = 0) {
    lua_getfield(L, tbl, k);
    int v = def;
    if (lua_isinteger(L, -1)) v = static_cast<int>(lua_tointeger(L, -1));
    else if (lua_isnumber(L, -1)) v = static_cast<int>(lua_tonumber(L, -1));
    else if (lua_isboolean(L, -1)) v = lua_toboolean(L, -1) ? 1 : 0;
    lua_pop(L, 1);
    return v;
}

std::uint32_t fU32(lua_State* L, int tbl, const char* k, std::uint32_t def = 0) {
    lua_getfield(L, tbl, k);
    std::uint32_t v = def;
    if (lua_isinteger(L, -1)) v = static_cast<std::uint32_t>(lua_tointeger(L, -1));
    else if (lua_isnumber(L, -1)) v = static_cast<std::uint32_t>(lua_tonumber(L, -1));
    else if (lua_isboolean(L, -1)) v = lua_toboolean(L, -1) ? 1u : 0u;
    lua_pop(L, 1);
    return v;
}

std::string fStr(lua_State* L, int tbl, const char* k, std::string def = {}) {
    lua_getfield(L, tbl, k);
    std::size_t len = 0;
    const char* s = lua_tolstring(L, -1, &len);
    std::string out = s ? std::string(s, len) : std::move(def);
    lua_pop(L, 1);
    return out;
}

std::string describeSpecial(std::uint16_t special, const TileData* td, const Templates* tmpl) {
    if (special == 0) return {};
    if (special == 1) return "Thin spice";
    if (special == 2) return "Thick spice";
    if (special < kTileDataEntries && td) {
        const auto& e = (*td)[special];
        if (e.type == SpecialType::Unit) {
            std::string n = (tmpl && e.index < kMaxUnitTypes)
                                ? std::string(tmpl->bin.unitGroupNames[e.index], strnlen(tmpl->bin.unitGroupNames[e.index], 50))
                                : ("group " + std::to_string(e.index));
            return "Unit: " + n + " (side " + std::to_string(e.side) + ")";
        }
        if (e.type == SpecialType::Building) {
            std::string n =
                (tmpl && e.index < kMaxBuildingTypes)
                    ? std::string(tmpl->bin.buildingGroupNames[e.index], strnlen(tmpl->bin.buildingGroupNames[e.index], 50))
                    : ("group " + std::to_string(e.index));
            return "Building: " + n + " (side " + std::to_string(e.side) + ")";
        }
        if (e.type == SpecialType::MiscObject)
            return "Misc/Spawn #" + std::to_string(e.index) + " (side " + std::to_string(e.side) + ")";
    }
    if ((special & 0xC000u) == 0x4000u)
        return "Extended Unit type " + std::to_string(special & 63) + " (side " + std::to_string((special >> 6) & 7) + ")";
    if ((special & 0xE000u) == 0x2000u)
        return "Extended Building type " + std::to_string(special & 127) + " (side " + std::to_string((special >> 7) & 7) + ")";
    return {};
}

}  // namespace

// ---- MultiplayerMaps.ini <-> maps/multiplayer.lua ---------------------------------------

void exportMultiplayerMapsToLua(const std::vector<std::pair<std::string, std::string>>& maps, const std::string& path) {
    std::ostringstream o;
    o << "-- Skirmish / Multiplayer map catalog (originally data/maps/MultiplayerMaps.ini).\n"
      << "return {\n";
    for (const auto& [stem, name] : maps)
        o << "  { stem = " << luaQuote(stem) << ", name = " << luaQuote(name) << " },\n";
    o << "}\n";
    writeTextFile(path, o.str());
}

std::vector<std::pair<std::string, std::string>> loadMultiplayerMapsFromLua(const std::string& path) {
    LuaVm vm;
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");
    std::vector<std::pair<std::string, std::string>> out;
    const std::size_t n = lua_rawlen(L, -1);
    out.reserve(n);
    for (std::size_t i = 1; i <= n; ++i) {
        lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
        if (lua_istable(L, -1)) {
            out.emplace_back(fStr(L, -1, "stem"), fStr(L, -1, "name"));
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return out;
}

// ---- .MAP <-> maps/<STEM>.map.lua -------------------------------------------------------

void exportMapToLua(const MapFile& map, const TileData* tileDataHint, const Templates* templatesHint,
                    const std::string& path) {
    std::ostringstream o;
    o << "-- Editable map grid & object placements (" << map.width << "x" << map.height << ").\n"
      << "-- `tiles` holds base tileset indices (0..799) row by row.\n"
      << "-- `objects` places units, buildings, sandworms & spawn points (`special` ID from rules/tiledata.lua,\n"
      << "--   or explicit `{ x = ..., y = ..., unitType = <id>, side = <0..7> }` / `buildingType = <id>`).\n"
      << "return {\n"
      << "  width = " << map.width << ",\n"
      << "  height = " << map.height << ",\n"
      << "  tiles = {\n";
    for (int y = 0; y < map.height; ++y) {
        o << "    { ";
        for (int x = 0; x < map.width; ++x) {
            if (x) o << ",";
            o << (map.at(x, y).tile & 0x0FFFu);
        }
        o << " },\n";
    }
    o << "  },\n";

    // Pre-placed tile high-nibble flags (concrete bit 0x1000 / editor spice bits 13..15) if any exist.
    bool anyTileFlags = false;
    for (const auto& c : map.cells)
        if ((c.tile & 0xF000u) != 0) { anyTileFlags = true; break; }
    if (anyTileFlags) {
        o << "  tileHighBits = {\n";
        for (int y = 0; y < map.height; ++y) {
            for (int x = 0; x < map.width; ++x) {
                const std::uint16_t hi = map.at(x, y).tile & 0xF000u;
                if (!hi) continue;
                o << "    { x = " << x << ", y = " << y;
                if (hi & 0x1000u) o << ", concrete = true";
                if (hi >> 13) o << ", spiceBits = " << (hi >> 13);
                o << " },\n";
            }
        }
        o << "  },\n";
    }

    // Horizontal runs of thin spice (special == 1) and thick spice (special == 2) — compact & easy to edit!
    auto writeSpiceRuns = [&](std::uint16_t specVal, const char* fieldName) {
        o << "  " << fieldName << " = {\n";
        for (int y = 0; y < map.height; ++y) {
            int x = 0;
            while (x < map.width) {
                if (map.at(x, y).special != specVal) {
                    ++x;
                    continue;
                }
                int len = 1;
                while (x + len < map.width && map.at(x + len, y).special == specVal) ++len;
                o << "    { y = " << y << ", x = " << x << ", len = " << len << " },\n";
                x += len;
            }
        }
        o << "  },\n";
    };
    writeSpiceRuns(1, "thinSpice");
    writeSpiceRuns(2, "thickSpice");

    o << "  objects = {\n";
    for (int y = 0; y < map.height; ++y) {
        for (int x = 0; x < map.width; ++x) {
            const std::uint16_t sp = map.at(x, y).special;
            if (sp <= 2) continue;
            o << "    { x = " << x << ", y = " << y << ", special = " << sp << " },";
            if (const std::string desc = describeSpecial(sp, tileDataHint, templatesHint); !desc.empty())
                o << " -- " << desc;
            o << "\n";
        }
    }
    o << "  },\n}\n";
    writeTextFile(path, o.str());
}

MapFile loadMapFromLua(const std::string& path) {
    LuaVm vm({}, 50'000'000);
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");

    MapFile map;
    map.width = fInt(L, -1, "width", 0);
    map.height = fInt(L, -1, "height", 0);
    if (map.width <= 0 || map.height <= 0 || map.width > 512 || map.height > 512)
        throw LuaError(path + ": invalid map dimensions");
    map.cells.assign(static_cast<std::size_t>(map.width) * map.height, MapCell{});

    lua_getfield(L, -1, "tiles");
    if (lua_istable(L, -1)) {
        for (int y = 0; y < map.height; ++y) {
            lua_rawgeti(L, -1, y + 1);
            if (lua_istable(L, -1)) {
                for (int x = 0; x < map.width; ++x) {
                    lua_rawgeti(L, -1, x + 1);
                    map.cells[static_cast<std::size_t>(y) * map.width + x].tile =
                        static_cast<std::uint16_t>(luaL_optinteger(L, -1, 0) & 0xFFFF);
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "tileHighBits");
    if (lua_istable(L, -1)) {
        const std::size_t n = lua_rawlen(L, -1);
        for (std::size_t i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
            if (lua_istable(L, -1)) {
                const int x = fInt(L, -1, "x", -1), y = fInt(L, -1, "y", -1);
                if (x >= 0 && x < map.width && y >= 0 && y < map.height) {
                    std::uint16_t hi = 0;
                    if (fInt(L, -1, "concrete", 0)) hi |= 0x1000u;
                    hi |= static_cast<std::uint16_t>((fU32(L, -1, "spiceBits", 0) & 7u) << 13);
                    map.cells[static_cast<std::size_t>(y) * map.width + x].tile =
                        static_cast<std::uint16_t>((map.at(x, y).tile & 0x0FFFu) | hi);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    auto readSpiceRuns = [&](const char* fieldName, std::uint16_t specVal) {
        lua_getfield(L, -1, fieldName);
        if (lua_istable(L, -1)) {
            const std::size_t n = lua_rawlen(L, -1);
            for (std::size_t i = 1; i <= n; ++i) {
                lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
                if (lua_istable(L, -1)) {
                    const int x0 = fInt(L, -1, "x", -1), y = fInt(L, -1, "y", -1), len = fInt(L, -1, "len", 1);
                    if (y >= 0 && y < map.height) {
                        for (int k = 0; k < len; ++k) {
                            const int x = x0 + k;
                            if (x >= 0 && x < map.width)
                                map.cells[static_cast<std::size_t>(y) * map.width + x].special = specVal;
                        }
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    };
    readSpiceRuns("thinSpice", 1);
    readSpiceRuns("thickSpice", 2);

    lua_getfield(L, -1, "objects");
    if (lua_istable(L, -1)) {
        const std::size_t n = lua_rawlen(L, -1);
        for (std::size_t i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
            if (lua_istable(L, -1)) {
                const int x = fInt(L, -1, "x", -1), y = fInt(L, -1, "y", -1);
                if (x >= 0 && x < map.width && y >= 0 && y < map.height) {
                    std::uint16_t sp = static_cast<std::uint16_t>(fU32(L, -1, "special", 0));
                    if (sp == 0) {
                        const int side = fInt(L, -1, "side", 0) & 7;
                        const int ut = fInt(L, -1, "unitType", -1);
                        const int bt = fInt(L, -1, "buildingType", -1);
                        if (ut >= 0) sp = static_cast<std::uint16_t>(0x4000u | (side << 6) | (ut & 63));
                        else if (bt >= 0) sp = static_cast<std::uint16_t>(0x2000u | (side << 7) | (bt & 127));
                    }
                    map.cells[static_cast<std::size_t>(y) * map.width + x].special = sp;
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 2);
    return map;
}

// ---- .MIS + MissionIni <-> missions/<STEM>.mis.lua --------------------------------------

void exportMissionToLua(const MisFile& mis, const MissionIni* ini, const std::string& path) {
    std::ostringstream o;
    o << "-- Editable Dune 2000 mission definition & script (replaces _<STEM>.MIS + <STEM>.ini).\n"
      << "-- You can also add live runtime callbacks (`on_start`, `on_tick`, `on_unit_destroyed`,\n"
      << "-- `on_building_destroyed`, `on_tile_entered`) directly to this returned table!\n"
      << "return {\n";

    // 1. meta (MissionIni + tileset/tileAttributes/timeLimit)
    o << "  meta = {\n"
      << "    tileset = " << luaQuote(mis.tileset) << ",\n"
      << "    tileAttributes = " << luaQuote(mis.tileAttributes) << ",\n"
      << "    timeLimit = " << mis.timeLimit << ",\n"
      << "    extended = " << (mis.extended ? "true" : "false") << ",\n";
    if (ini && ini->present) {
        o << "    iniPresent = true,\n";
        if (!ini->name.empty()) o << "    name = " << luaQuote(ini->name) << ",\n";
        if (!ini->author.empty()) o << "    author = " << luaQuote(ini->author) << ",\n";
        if (!ini->music.empty()) o << "    music = " << luaQuote(ini->music) << ",\n";
        if (ini->sideId >= 0) o << "    sideId = " << ini->sideId << ",\n";
        if (ini->missionNumber != 0) o << "    missionNumber = " << ini->missionNumber << ",\n";
        if (!ini->textUib.empty()) o << "    textUib = " << luaQuote(ini->textUib) << ",\n";
        if (!ini->textUibBriefingKey.empty()) o << "    textUibBriefingKey = " << luaQuote(ini->textUibBriefingKey) << ",\n";
        if (!ini->briefing.empty()) o << "    briefing = " << luaQuote(ini->briefing) << ",\n";
        if (!ini->campaignFolder.empty()) o << "    campaignFolder = " << luaQuote(ini->campaignFolder) << ",\n";
        if (!ini->modsFolder.empty()) o << "    modsFolder = " << luaQuote(ini->modsFolder) << ",\n";
        if (!ini->coloursFile.empty()) o << "    coloursFile = " << luaQuote(ini->coloursFile) << ",\n";
        if (!ini->playersFile.empty()) o << "    playersFile = " << luaQuote(ini->playersFile) << ",\n";
        if (!ini->intelId.empty()) o << "    intelId = " << luaQuote(ini->intelId) << ",\n";
        if (!ini->vars.empty()) {
            o << "    vars = {\n";
            for (const auto& [k, v] : ini->vars)
                o << "      { " << luaQuote(k) << ", " << luaQuote(v) << " },\n";
            o << "    },\n";
        }
        if (!ini->text.empty()) {
            o << "    messages = {\n";
            for (const auto& [idx, txt] : ini->text)
                o << "      [" << idx << "] = " << luaQuote(txt) << ",\n";
            o << "    },\n";
        }
        bool anySideNames = false;
        for (const auto& sn : ini->sides)
            if (!sn.empty()) anySideNames = true;
        if (anySideNames) {
            o << "    sideNames = {\n";
            for (int i = 0; i < 8; ++i)
                if (!ini->sides[i].empty()) o << "      [" << i << "] = " << luaQuote(ini->sides[i]) << ",\n";
            o << "    },\n";
        }
    }
    o << "  },\n";

    // 2. sides[0..7] + diplomacy + AI segment
    o << "  sides = {\n";
    for (int s = 0; s < kMaxSides; ++s) {
        const std::uint8_t hid = mis.houseId[s];
        const std::string hstr = hid < 8 ? luaQuote(kHouseNames[hid]) : std::to_string(hid);
        o << "    [" << s << "] = {\n"
          << "      house = " << hstr << ",\n"
          << "      techLevel = " << unsigned(mis.techLevel[s]) << ",\n"
          << "      startingMoney = " << mis.startingMoney[s] << ",\n"
          << "      allegiance = { ";
        for (int other = 0; other < kMaxSides; ++other) {
            if (other) o << ", ";
            const std::uint8_t al = mis.allegiance[s][other];
            o << "[" << other << "] = " << (al < 3 ? luaQuote(kDiplomacyNames[al]) : std::to_string(al));
        }
        o << " },\n";
        if (static_cast<std::size_t>(s) < mis.aiSegments.size()) {
            const auto& ai = mis.aiSegments[s];
            const bool enabled = ai[0x01] != 0;
            const std::uint32_t buildRate = rdU32(&ai[0xf14]);
            const std::uint32_t attackBldRate = rdU32(&ai[0x1d2c]);
            o << "      ai = {\n"
              << "        aiSide = " << unsigned(ai[0x00]) << ",\n"
              << "        enabled = " << (enabled ? "true" : "false") << ",\n"
              << "        buyUnits = " << unsigned(ai[0x1e]) << ",\n"
              << "        buildRate = " << buildRate << ",\n"
              << "        attackBuildingRate = " << attackBldRate << ",\n"
              << "        raw = {";
            int count = 0;
            for (std::size_t off = 0; off < kMisAiSegmentSize; ++off) {
                if (off == 0x00 || off == 0x01 || off == 0x1e || (off >= 0xf14 && off < 0xf18) ||
                    (off >= 0x1d2c && off < 0x1d30))
                    continue;
                if (ai[off] == 0) continue;
                if (count % 10 == 0) o << "\n          ";
                else o << " ";
                o << "[" << off << "]=" << unsigned(ai[off]) << ",";
                ++count;
            }
            if (count > 0) o << "\n        ";
            o << "},\n      },\n";
        }
        o << "    },\n";
    }
    o << "  },\n";

    // 3. conditions (vanilla or extended)
    const auto& conds = mis.extended ? mis.extConditions : mis.conditions;
    o << "  conditions = {\n";
    for (std::size_t i = 0; i < conds.size(); ++i) {
        const auto& r = conds[i];
        const std::int32_t val2 = rdI32(&r[0]);
        const std::int32_t val1 = rdI32(&r[4]);
        const std::int32_t val3 = rdI32(&r[8]);
        const std::uint16_t coordX = static_cast<std::uint16_t>(r[12] | (r[13] << 8));
        const std::uint8_t coordVarFlags = r[14];
        const std::uint8_t argVarFlags = r[15];
        const std::int32_t coordY = rdI32(&r[16]);
        const std::uint32_t floatBits = rdU32(&r[20]);
        o << "    [" << i << "] = { type = " << nameForId(kConditionTypes, r[25]) << ", side = " << unsigned(r[24])
          << ", val1 = " << val1 << ", val2 = " << val2 << ", value = " << val3 << ", x = " << coordX
          << ", y = " << coordY;
        if (floatBits != 0) {
            char hex[20];
            std::snprintf(hex, sizeof hex, "0x%08X", floatBits);
            o << ", floatBits = " << hex;
        }
        if (r[26] != 0) o << ", arg1 = " << unsigned(r[26]);
        if (r[27] != 0) o << ", arg2 = " << unsigned(r[27]);
        if (coordVarFlags != 0) o << ", coordVarFlags = " << unsigned(coordVarFlags);
        if (argVarFlags != 0) o << ", argVarFlags = " << unsigned(argVarFlags);
        o << " },\n";
    }
    o << "  },\n";

    // 4. events (vanilla or extended)
    const auto& evs = mis.extended ? mis.extEvents : mis.events;
    o << "  events = {\n";
    for (std::size_t i = 0; i < evs.size(); ++i) {
        const auto& r = evs[i];
        const std::int32_t x = rdI32(&r[0]);
        const std::int32_t y = rdI32(&r[4]);
        const std::int32_t val = rdI32(&r[8]);
        const int numCond = r[12];
        o << "    [" << i << "] = {\n"
          << "      type = " << nameForId(kEventTypes, r[13]) << ", side = " << unsigned(r[15])
          << ", amount = " << unsigned(r[14]) << ", x = " << x << ", y = " << y << ", value = " << val;
        if (r[16] != 0) o << ", arg2 = " << unsigned(r[16]);
        if (r[17] != 0) o << ", arg3 = " << unsigned(r[17]);
        if (r[18] != 0) o << ", arg4 = " << unsigned(r[18]);
        if (r[46] != 0) o << ", flags = " << unsigned(r[46]);
        if (r[31] != 0) o << ", coordVarFlags = " << unsigned(r[31]);
        if (r[32] != 0) o << ", argVarFlags = " << unsigned(r[32]);
        if (r[45] != 0) o << ", filterSkip = " << unsigned(r[45]);
        o << ",\n      conditions = { ";
        for (int c = 0; c < std::min(numCond, 12); ++c) {
            if (c) o << ", ";
            if (r[33 + c] != 0)
                o << "{ id = " << unsigned(r[19 + c]) << ", neg = " << unsigned(r[33 + c]) << " }";
            else
                o << unsigned(r[19 + c]);
        }
        o << " },\n";
        // Preserve any unused condition slots (numCond..11) if non-zero so 72-byte record is 100% lossless
        bool extraCondBytes = (numCond > 12);
        for (int c = std::min(numCond, 12); c < 12; ++c)
            if (r[19 + c] != 0 || r[33 + c] != 0) extraCondBytes = true;
        if (extraCondBytes) {
            o << "      numConditionsRaw = " << numCond << ",\n      condIdxRaw = { ";
            for (int c = 0; c < 12; ++c) o << (c ? ", " : "") << unsigned(r[19 + c]);
            o << " },\n      condNegRaw = { ";
            for (int c = 0; c < 12; ++c) o << (c ? ", " : "") << unsigned(r[33 + c]);
            o << " },\n";
        }
        bool anyData = false;
        for (int d = 0; d < 25; ++d)
            if (r[47 + d] != 0) anyData = true;
        if (anyData) {
            o << "      data = { ";
            for (int d = 0; d < 25; ++d) o << (d ? ", " : "") << unsigned(r[47 + d]);
            o << " },\n";
        }
        o << "    },\n";
    }
    o << "  },\n}\n";
    writeTextFile(path, o.str());
}

LoadedLuaMission loadMissionFromLua(const std::string& path, const std::vector<std::string>& searchLuaRoots) {
    LuaVm vm(searchLuaRoots, 25'000'000);
    vm.runFile(path, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(path + ": expected table");

    LoadedLuaMission out;
    MisFile& mis = out.mis;
    MissionIni& ini = out.ini;
    mis.aiSegments.assign(kMaxSides, std::array<std::uint8_t, kMisAiSegmentSize>{});

    // Check if any live hooks are present on the returned table.
    for (const char* hook : {"on_start", "on_tick", "on_unit_destroyed", "on_building_destroyed", "on_tile_entered"}) {
        lua_getfield(L, -1, hook);
        if (lua_isfunction(L, -1)) out.hasLiveHooks = true;
        lua_pop(L, 1);
    }

    // 1. meta
    lua_getfield(L, -1, "meta");
    if (lua_istable(L, -1)) {
        mis.tileset = fStr(L, -1, "tileset", "BLOXBGBS");
        mis.tileAttributes = fStr(L, -1, "tileAttributes", "TILEATR3");
        mis.timeLimit = fInt(L, -1, "timeLimit", -1);
        mis.extended = fInt(L, -1, "extended", 0) != 0;

        ini.name = fStr(L, -1, "name");
        ini.author = fStr(L, -1, "author");
        ini.music = fStr(L, -1, "music");
        lua_getfield(L, -1, "sideId");
        if (!lua_isnil(L, -1)) ini.sideId = static_cast<int>(luaL_optinteger(L, -1, -1));
        lua_pop(L, 1);
        ini.missionNumber = fInt(L, -1, "missionNumber", 0);
        ini.textUib = fStr(L, -1, "textUib");
        ini.textUibBriefingKey = fStr(L, -1, "textUibBriefingKey");
        if (ini.textUibBriefingKey.empty()) ini.textUibBriefingKey = fStr(L, -1, "briefingKey");
        ini.briefing = fStr(L, -1, "briefing");
        ini.campaignFolder = fStr(L, -1, "campaignFolder");
        ini.modsFolder = fStr(L, -1, "modsFolder");
        ini.coloursFile = fStr(L, -1, "coloursFile");
        ini.playersFile = fStr(L, -1, "playersFile");
        ini.intelId = fStr(L, -1, "intelId");

        lua_getfield(L, -1, "vars");
        if (lua_istable(L, -1)) {
            const std::size_t nv = lua_rawlen(L, -1);
            if (nv > 0) {
                for (std::size_t i = 1; i <= nv; ++i) {
                    lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
                    if (lua_istable(L, -1)) {
                        lua_rawgeti(L, -1, 1);
                        std::string k = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
                        lua_pop(L, 1);
                        lua_rawgeti(L, -1, 2);
                        std::string v = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
                        lua_pop(L, 1);
                        if (!k.empty()) ini.vars.emplace_back(std::move(k), std::move(v));
                    }
                    lua_pop(L, 1);
                }
            } else {
                // Also support key = value map style in meta.vars!
                lua_pushnil(L);
                while (lua_next(L, -2) != 0) {
                    if (lua_type(L, -2) == LUA_TSTRING) {
                        std::string v;
                        if (lua_isboolean(L, -1)) v = lua_toboolean(L, -1) ? "Yes" : "No";
                        else if (const char* s = lua_tostring(L, -1)) v = s;
                        ini.vars.emplace_back(lua_tostring(L, -2), std::move(v));
                    }
                    lua_pop(L, 1);
                }
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "messages");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_isinteger(L, -2) && lua_isstring(L, -1))
                    ini.text[static_cast<int>(lua_tointeger(L, -2))] = lua_tostring(L, -1);
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "sideNames");
        if (lua_istable(L, -1)) {
            for (int i = 0; i < 8; ++i) {
                lua_rawgeti(L, -1, i);
                if (const char* s = lua_tostring(L, -1)) ini.sides[i] = s;
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        ini.present = fInt(L, -1, "iniPresent", 0) != 0 || !ini.name.empty() || ini.sideId >= 0 ||
                      !ini.briefing.empty() || !ini.textUibBriefingKey.empty() || !ini.vars.empty() || !ini.text.empty();
        std::string all = ini.name + ' ' + ini.author + ' ' + ini.briefing;
        for (const auto& [_, txt] : ini.text) all += ' ' + txt;
        for (const auto& sn : ini.sides) all += ' ' + sn;
        ini.codepage = lang::detectCodepage(all);
    }
    lua_pop(L, 1);

    // 2. sides
    lua_getfield(L, -1, "sides");
    if (lua_istable(L, -1)) {
        for (int s = 0; s < kMaxSides; ++s) {
            lua_rawgeti(L, -1, s);
            if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "house");
                mis.houseId[s] = static_cast<std::uint8_t>(houseIdFromLua(L, -1, s));
                lua_pop(L, 1);
                mis.techLevel[s] = static_cast<std::uint8_t>(fU32(L, -1, "techLevel", 1));
                mis.startingMoney[s] = fU32(L, -1, "startingMoney", fU32(L, -1, "credits", 0));

                for (int o = 0; o < kMaxSides; ++o) mis.allegiance[s][o] = (s == o) ? 0 : 1;
                lua_getfield(L, -1, "allegiance");
                if (lua_istable(L, -1)) {
                    for (int o = 0; o < kMaxSides; ++o) {
                        lua_rawgeti(L, -1, o);
                        if (lua_isnil(L, -1)) {
                            lua_pop(L, 1);
                            lua_rawgeti(L, -1, o + 1);
                        }
                        if (!lua_isnil(L, -1))
                            mis.allegiance[s][o] = static_cast<std::uint8_t>(diplomacyFromLua(L, -1, mis.allegiance[s][o]));
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "ai");
                if (lua_istable(L, -1)) {
                    auto& ai = mis.aiSegments[s];
                    lua_getfield(L, -1, "raw");
                    if (lua_istable(L, -1)) {
                        lua_pushnil(L);
                        while (lua_next(L, -2) != 0) {
                            if (lua_isinteger(L, -2)) {
                                const auto off = static_cast<std::size_t>(lua_tointeger(L, -2));
                                if (off < kMisAiSegmentSize)
                                    ai[off] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0) & 0xff);
                            }
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                    ai[0x00] = static_cast<std::uint8_t>(fU32(L, -1, "aiSide", s));
                    ai[0x01] = static_cast<std::uint8_t>(fInt(L, -1, "enabled", 0) ? 1 : 0);
                    ai[0x1e] = static_cast<std::uint8_t>(fU32(L, -1, "buyUnits", ai[0x1e]));
                    wrU32(&ai[0xf14], fU32(L, -1, "buildRate", rdU32(&ai[0xf14])));
                    wrU32(&ai[0x1d2c], fU32(L, -1, "attackBuildingRate", rdU32(&ai[0x1d2c])));
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    // 3. conditions
    std::vector<std::array<std::uint8_t, kMisConditionSize>> allConds;
    lua_getfield(L, -1, "conditions");
    if (lua_istable(L, -1)) {
        int maxIdx = -1;
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            if (lua_isinteger(L, -2)) maxIdx = std::max(maxIdx, static_cast<int>(lua_tointeger(L, -2)));
            lua_pop(L, 1);
        }
        // Support 1-based pure Lua array `{ { type = ... }, ... }` when index 0 is absent!
        lua_rawgeti(L, -1, 0);
        const bool zeroBased = !lua_isnil(L, -1);
        lua_pop(L, 1);

        const int count = zeroBased ? (maxIdx + 1) : maxIdx;
        if (count > 0) {
            allConds.assign(static_cast<std::size_t>(std::min(count, kMisExtMaxConditions)), {});
            for (int i = 0; i < static_cast<int>(allConds.size()); ++i) {
                lua_rawgeti(L, -1, zeroBased ? i : (i + 1));
                if (lua_istable(L, -1)) {
                    auto& r = allConds[static_cast<std::size_t>(i)];
                    wrU32(&r[0], static_cast<std::uint32_t>(fInt(L, -1, "val2", 0)));
                    wrU32(&r[4], static_cast<std::uint32_t>(fInt(L, -1, "val1", 0)));
                    wrU32(&r[8], static_cast<std::uint32_t>(fInt(L, -1, "value", 0)));
                    const std::uint16_t cx = static_cast<std::uint16_t>(fU32(L, -1, "x", 0));
                    r[12] = static_cast<std::uint8_t>(cx & 0xff);
                    r[13] = static_cast<std::uint8_t>(cx >> 8);
                    r[14] = static_cast<std::uint8_t>(fU32(L, -1, "coordVarFlags", 0));
                    r[15] = static_cast<std::uint8_t>(fU32(L, -1, "argVarFlags", 0));
                    wrU32(&r[16], static_cast<std::uint32_t>(fInt(L, -1, "y", 0)));
                    lua_getfield(L, -1, "floatBits");
                    if (!lua_isnil(L, -1)) {
                        wrU32(&r[20], static_cast<std::uint32_t>(luaL_optinteger(L, -1, 0)));
                    } else {
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "floatVal");
                        if (lua_isnumber(L, -1)) {
                            const float fv = static_cast<float>(lua_tonumber(L, -1));
                            std::uint32_t bits = 0;
                            std::memcpy(&bits, &fv, 4);
                            wrU32(&r[20], bits);
                        }
                    }
                    lua_pop(L, 1);
                    r[24] = static_cast<std::uint8_t>(fU32(L, -1, "side", 0));
                    lua_getfield(L, -1, "type");
                    r[25] = static_cast<std::uint8_t>(idForLua(L, -1, kConditionTypes, 0));
                    lua_pop(L, 1);
                    r[26] = static_cast<std::uint8_t>(fU32(L, -1, "arg1", 0));
                    r[27] = static_cast<std::uint8_t>(fU32(L, -1, "arg2", 0));
                }
                lua_pop(L, 1);
            }
        }
    }
    lua_pop(L, 1);

    // 4. events
    std::vector<std::array<std::uint8_t, kMisEventSize>> allEvents;
    lua_getfield(L, -1, "events");
    if (lua_istable(L, -1)) {
        int maxIdx = -1;
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            if (lua_isinteger(L, -2)) maxIdx = std::max(maxIdx, static_cast<int>(lua_tointeger(L, -2)));
            lua_pop(L, 1);
        }
        lua_rawgeti(L, -1, 0);
        const bool zeroBased = !lua_isnil(L, -1);
        lua_pop(L, 1);

        const int count = zeroBased ? (maxIdx + 1) : maxIdx;
        if (count > 0) {
            allEvents.assign(static_cast<std::size_t>(std::min(count, kMisExtMaxEvents)), {});
            for (int i = 0; i < static_cast<int>(allEvents.size()); ++i) {
                lua_rawgeti(L, -1, zeroBased ? i : (i + 1));
                if (lua_istable(L, -1)) {
                    auto& r = allEvents[static_cast<std::size_t>(i)];
                    wrU32(&r[0], static_cast<std::uint32_t>(fInt(L, -1, "x", 0)));
                    wrU32(&r[4], static_cast<std::uint32_t>(fInt(L, -1, "y", 0)));
                    wrU32(&r[8], static_cast<std::uint32_t>(fInt(L, -1, "value", 0)));
                    lua_getfield(L, -1, "type");
                    r[13] = static_cast<std::uint8_t>(idForLua(L, -1, kEventTypes, 0));
                    lua_pop(L, 1);
                    r[14] = static_cast<std::uint8_t>(fU32(L, -1, "amount", 0));
                    r[15] = static_cast<std::uint8_t>(fU32(L, -1, "side", 0));
                    r[16] = static_cast<std::uint8_t>(fU32(L, -1, "arg2", 0));
                    r[17] = static_cast<std::uint8_t>(fU32(L, -1, "arg3", 0));
                    r[18] = static_cast<std::uint8_t>(fU32(L, -1, "arg4", 0));
                    r[31] = static_cast<std::uint8_t>(fU32(L, -1, "coordVarFlags", 0));
                    r[32] = static_cast<std::uint8_t>(fU32(L, -1, "argVarFlags", 0));
                    r[45] = static_cast<std::uint8_t>(fU32(L, -1, "filterSkip", 0));
                    r[46] = static_cast<std::uint8_t>(fU32(L, -1, "flags", 0));

                    lua_getfield(L, -1, "conditions");
                    if (lua_istable(L, -1)) {
                        const int nc = std::min<int>(12, static_cast<int>(lua_rawlen(L, -1)));
                        r[12] = static_cast<std::uint8_t>(nc);
                        for (int c = 0; c < nc; ++c) {
                            lua_rawgeti(L, -1, c + 1);
                            if (lua_istable(L, -1)) {
                                r[19 + c] = static_cast<std::uint8_t>(fU32(L, -1, "id", 0));
                                r[33 + c] = static_cast<std::uint8_t>(fU32(L, -1, "neg", fInt(L, -1, "negated", 0)));
                            } else {
                                r[19 + c] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0));
                            }
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);

                    lua_getfield(L, -1, "numConditionsRaw");
                    if (lua_isinteger(L, -1)) r[12] = static_cast<std::uint8_t>(lua_tointeger(L, -1));
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "condIdxRaw");
                    if (lua_istable(L, -1)) {
                        for (int c = 0; c < 12; ++c) {
                            lua_rawgeti(L, -1, c + 1);
                            r[19 + c] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, r[19 + c]));
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "condNegRaw");
                    if (lua_istable(L, -1)) {
                        for (int c = 0; c < 12; ++c) {
                            lua_rawgeti(L, -1, c + 1);
                            r[33 + c] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, r[33 + c]));
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);

                    lua_getfield(L, -1, "data");
                    if (lua_istable(L, -1)) {
                        for (int d = 0; d < 25; ++d) {
                            lua_rawgeti(L, -1, d + 1);
                            r[47 + d] = static_cast<std::uint8_t>(luaL_optinteger(L, -1, 0));
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                }
                lua_pop(L, 1);
            }
        }
    }
    lua_pop(L, 2);

    if (allConds.size() > kMisOrigConditions || allEvents.size() > kMisOrigEvents) mis.extended = true;
    if (mis.extended) {
        mis.extendedConditions = static_cast<int>(allConds.size());
        mis.extendedEvents = static_cast<int>(allEvents.size());
        mis.extConditions = allConds;
        mis.extEvents = allEvents;
        mis.conditions.assign(allConds.begin(), allConds.begin() + std::min<std::size_t>(allConds.size(), kMisOrigConditions));
        mis.events.assign(allEvents.begin(), allEvents.begin() + std::min<std::size_t>(allEvents.size(), kMisOrigEvents));
    } else {
        mis.conditions = std::move(allConds);
        mis.events = std::move(allEvents);
    }
    return out;
}

}  // namespace d2k::formats
