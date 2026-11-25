#include "game/lua_script.hpp"

#include "formats/lua_rules.hpp"
#include "game/savegame.hpp"
#include "game/world.hpp"

#include "lua.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <variant>

namespace d2k::game {

namespace {

bool eqNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

std::string_view trimNull(const char* s, std::size_t maxLen) {
    std::size_t n = 0;
    while (n < maxLen && s[n] != '\0') ++n;
    return {s, n};
}

int resolveUnitType(const World& world, int side, lua_State* L, int idx) {
    const auto* T = world.rules().templates;
    if (!T) return -1;
    const int count = std::min<int>(T->bin.unitCount, formats::kMaxUnitTypes);
    if (lua_isinteger(L, idx)) {
        const int t = static_cast<int>(lua_tointeger(L, idx));
        return (t >= 0 && t < count) ? t : -1;
    }
    if (lua_type(L, idx) != LUA_TSTRING) return -1;
    std::size_t len = 0;
    const char* raw = lua_tolstring(L, idx, &len);
    const std::string_view name(raw, len);
    const int house = (side >= 0 && side < kMaxSides) ? world.sides()[side].house : 0;
    const int houseBit = (house >= 0 && house < 8) ? (1 << house) : 0;

    // 1. Exact or case-insensitive match on unitGroupName or template internal name.
    int fallbackMatch = -1;
    for (int t = 0; t < count; ++t) {
        const std::string_view gname = formats::unitGroupName(t);
        const std::string_view tname = trimNull(T->bin.unitNames[t], sizeof(T->bin.unitNames[t]));
        if ((!gname.empty() && eqNoCase(name, gname)) || (!tname.empty() && eqNoCase(name, tname))) {
            return t;
        }
        // Prefix match without house suffix (e.g. "CombatTank" -> CombatTankA/H/O for `side`'s house).
        if (!gname.empty() && gname.size() == name.size() + 1 &&
            eqNoCase(gname.substr(0, name.size()), name)) {
            const char suf = static_cast<char>(std::toupper(static_cast<unsigned char>(gname.back())));
            if (suf == 'A' || suf == 'H' || suf == 'O') {
                if (fallbackMatch < 0) fallbackMatch = t;
                if ((T->bin.units[t].ownerHouse & houseBit) != 0) return t;
            }
        }
    }
    return fallbackMatch;
}

int resolveBuildingType(const World& world, int side, lua_State* L, int idx) {
    const auto* T = world.rules().templates;
    if (!T) return -1;
    const int count = std::min<int>(T->bin.buildingCount, formats::kMaxBuildingTypes);
    if (lua_isinteger(L, idx)) {
        const int t = static_cast<int>(lua_tointeger(L, idx));
        return (t >= 0 && t < count) ? t : -1;
    }
    if (lua_type(L, idx) != LUA_TSTRING) return -1;
    std::size_t len = 0;
    const char* raw = lua_tolstring(L, idx, &len);
    const std::string_view name(raw, len);
    const int house = (side >= 0 && side < kMaxSides) ? world.sides()[side].house : 0;
    const int houseBit = (house >= 0 && house < 8) ? (1 << house) : 0;

    int fallbackMatch = -1;
    for (int t = 0; t < count; ++t) {
        const std::string_view gname = formats::buildingGroupName(t);
        const std::string_view tname = trimNull(T->bin.buildingNames[t], sizeof(T->bin.buildingNames[t]));
        if ((!gname.empty() && eqNoCase(name, gname)) || (!tname.empty() && eqNoCase(name, tname))) {
            return t;
        }
        // Generic suffix match (e.g. "Refinery" -> "AtreidesRefinery" for `side`'s house).
        if (!gname.empty() && gname.size() > name.size() &&
            eqNoCase(gname.substr(gname.size() - name.size()), name)) {
            if (fallbackMatch < 0) fallbackMatch = t;
            if ((T->bin.buildings[t].ownerHouse & houseBit) != 0) return t;
        }
    }
    return fallbackMatch;
}

// Canonical deterministic serialization of Lua values in `world.state`.
enum class LuaValTag : std::uint8_t {
    Nil = 0,
    Bool = 1,
    Int = 2,
    Float = 3,
    String = 4,
    Table = 5,
};

constexpr int kMaxStateDepth = 16;
constexpr std::uint32_t kMaxStateEntries = 65536;

struct SortKey {
    LuaValTag tag = LuaValTag::Nil;
    bool b = false;
    std::int64_t i = 0;
    double d = 0.0;
    std::string s;
    int stackKeyCopyIdx = 0;  // unused; we re-push the key from SortKey itself!

    bool operator<(const SortKey& o) const {
        if (tag != o.tag) return static_cast<int>(tag) < static_cast<int>(o.tag);
        switch (tag) {
        case LuaValTag::Bool: return !b && o.b;
        case LuaValTag::Int: return i < o.i;
        case LuaValTag::Float:
            return std::bit_cast<std::uint64_t>(d) < std::bit_cast<std::uint64_t>(o.d);
        case LuaValTag::String: return s < o.s;
        default: return false;
        }
    }
};

bool isSerializableValue(lua_State* L, int idx) {
    const int t = lua_type(L, idx);
    return t == LUA_TBOOLEAN || t == LUA_TNUMBER || t == LUA_TSTRING || t == LUA_TTABLE;
}

bool extractKey(lua_State* L, int idx, SortKey& out) {
    const int t = lua_type(L, idx);
    if (t == LUA_TBOOLEAN) {
        out.tag = LuaValTag::Bool;
        out.b = lua_toboolean(L, idx) != 0;
        return true;
    }
    if (t == LUA_TNUMBER) {
        if (lua_isinteger(L, idx)) {
            out.tag = LuaValTag::Int;
            out.i = static_cast<std::int64_t>(lua_tointeger(L, idx));
        } else {
            double v = static_cast<double>(lua_tonumber(L, idx));
            if (std::isnan(v)) v = 0.0;
            if (v == 0.0) v = 0.0;  // canonicalize -0.0 -> +0.0
            out.tag = LuaValTag::Float;
            out.d = v;
        }
        return true;
    }
    if (t == LUA_TSTRING) {
        std::size_t len = 0;
        const char* p = lua_tolstring(L, idx, &len);
        out.tag = LuaValTag::String;
        out.s.assign(p, len);
        return true;
    }
    return false;
}

void pushSortKey(lua_State* L, const SortKey& k) {
    switch (k.tag) {
    case LuaValTag::Bool: lua_pushboolean(L, k.b ? 1 : 0); break;
    case LuaValTag::Int: lua_pushinteger(L, static_cast<lua_Integer>(k.i)); break;
    case LuaValTag::Float: lua_pushnumber(L, static_cast<lua_Number>(k.d)); break;
    case LuaValTag::String: lua_pushlstring(L, k.s.data(), k.s.size()); break;
    default: lua_pushnil(L); break;
    }
}

void writeKey(SaveWriter& out, const SortKey& k) {
    out.u8(static_cast<std::uint8_t>(k.tag));
    switch (k.tag) {
    case LuaValTag::Bool: out.u8(k.b ? 1 : 0); break;
    case LuaValTag::Int: out.i64(k.i); break;
    case LuaValTag::Float: out.u64(std::bit_cast<std::uint64_t>(k.d)); break;
    case LuaValTag::String: out.str(k.s); break;
    default: break;
    }
}

void readAndPushKey(SaveReader& in, lua_State* L) {
    const auto tag = static_cast<LuaValTag>(in.u8());
    switch (tag) {
    case LuaValTag::Bool: {
        const std::uint8_t b = in.u8();
        if (b > 1) throw SaveError("save game: bad lua boolean key");
        lua_pushboolean(L, b != 0);
        break;
    }
    case LuaValTag::Int:
        lua_pushinteger(L, static_cast<lua_Integer>(in.i64()));
        break;
    case LuaValTag::Float:
        lua_pushnumber(L, static_cast<lua_Number>(std::bit_cast<double>(in.u64())));
        break;
    case LuaValTag::String: {
        const std::string s = in.str();
        lua_pushlstring(L, s.data(), s.size());
        break;
    }
    default:
        throw SaveError("save game: bad lua table key tag");
    }
}

void writeValue(SaveWriter& out, lua_State* L, int idx, int depth) {
    if (depth > kMaxStateDepth) throw SaveError("lua world.state exceeds maximum table nesting depth (16)");
    const int absIdx = lua_absindex(L, idx);
    const int t = lua_type(L, absIdx);
    if (t == LUA_TNIL) {
        out.u8(static_cast<std::uint8_t>(LuaValTag::Nil));
    } else if (t == LUA_TBOOLEAN) {
        out.u8(static_cast<std::uint8_t>(LuaValTag::Bool));
        out.u8(lua_toboolean(L, absIdx) ? 1 : 0);
    } else if (t == LUA_TNUMBER) {
        if (lua_isinteger(L, absIdx)) {
            out.u8(static_cast<std::uint8_t>(LuaValTag::Int));
            out.i64(static_cast<std::int64_t>(lua_tointeger(L, absIdx)));
        } else {
            double v = static_cast<double>(lua_tonumber(L, absIdx));
            if (std::isnan(v)) v = 0.0;
            if (v == 0.0) v = 0.0;
            out.u8(static_cast<std::uint8_t>(LuaValTag::Float));
            out.u64(std::bit_cast<std::uint64_t>(v));
        }
    } else if (t == LUA_TSTRING) {
        std::size_t len = 0;
        const char* p = lua_tolstring(L, absIdx, &len);
        out.u8(static_cast<std::uint8_t>(LuaValTag::String));
        out.u32(static_cast<std::uint32_t>(len));
        out.bytes(p, len);
    } else if (t == LUA_TTABLE) {
        if (!lua_checkstack(L, 8)) throw SaveError("lua stack overflow while saving world.state");
        std::vector<SortKey> keys;
        lua_pushnil(L);
        while (lua_next(L, absIdx) != 0) {
            if (isSerializableValue(L, -1)) {
                SortKey sk;
                if (extractKey(L, -2, sk)) {
                    keys.push_back(std::move(sk));
                    if (keys.size() > kMaxStateEntries)
                        throw SaveError("lua world.state table has too many entries");
                }
            }
            lua_pop(L, 1);
        }
        std::sort(keys.begin(), keys.end());
        out.u8(static_cast<std::uint8_t>(LuaValTag::Table));
        out.u32(static_cast<std::uint32_t>(keys.size()));
        for (const SortKey& k : keys) {
            writeKey(out, k);
            pushSortKey(L, k);
            lua_rawget(L, absIdx);
            writeValue(out, L, -1, depth + 1);
            lua_pop(L, 1);
        }
    } else {
        out.u8(static_cast<std::uint8_t>(LuaValTag::Nil));
    }
}

void readAndPushValue(SaveReader& in, lua_State* L, int depth) {
    if (depth > kMaxStateDepth) throw SaveError("save game: lua world.state nesting too deep");
    if (!lua_checkstack(L, 8)) throw SaveError("save game: lua stack overflow while loading world.state");
    const auto tag = static_cast<LuaValTag>(in.u8());
    switch (tag) {
    case LuaValTag::Nil:
        lua_pushnil(L);
        break;
    case LuaValTag::Bool: {
        const std::uint8_t b = in.u8();
        if (b > 1) throw SaveError("save game: bad lua boolean");
        lua_pushboolean(L, b != 0);
        break;
    }
    case LuaValTag::Int:
        lua_pushinteger(L, static_cast<lua_Integer>(in.i64()));
        break;
    case LuaValTag::Float:
        lua_pushnumber(L, static_cast<lua_Number>(std::bit_cast<double>(in.u64())));
        break;
    case LuaValTag::String: {
        const std::string s = in.str();
        lua_pushlstring(L, s.data(), s.size());
        break;
    }
    case LuaValTag::Table: {
        const std::uint32_t n = in.u32();
        if (n > kMaxStateEntries) throw SaveError("save game: bad lua table entry count");
        lua_createtable(L, 0, static_cast<int>(std::min<std::uint32_t>(n, 64)));
        for (std::uint32_t i = 0; i < n; ++i) {
            readAndPushKey(in, L);
            readAndPushValue(in, L, depth + 1);
            lua_rawset(L, -3);
        }
        break;
    }
    default:
        throw SaveError("save game: unknown lua value tag");
    }
}

}  // namespace

LuaMissionScript::LuaMissionScript(World& world, std::vector<std::string> searchRoots)
    : world_(&world), vm_(std::move(searchRoots), 10'000'000), moduleRef_(LUA_NOREF), worldRef_(LUA_NOREF) {
    vm_.setDeterministicRandom([this]() -> std::uint32_t {
        return world_ ? static_cast<std::uint32_t>(world_->rng().next()) : 0u;
    });
    buildWorldApi();
}

LuaMissionScript::~LuaMissionScript() {
    lua_State* L = vm_.state();
    if (L) {
        if (moduleRef_ != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, moduleRef_);
        if (worldRef_ != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, worldRef_);
    }
}

bool LuaMissionScript::loadFile(const std::string& path, std::string* errorOut) {
    try {
        vm_.setInstructionLimit(10'000'000);
        vm_.runFile(path, 1);
        return initFromTopTable(errorOut);
    } catch (const formats::LuaError& e) {
        lastError_ = e.what();
        if (errorOut) *errorOut = lastError_;
        return false;
    }
}

bool LuaMissionScript::loadBuffer(std::string_view code, const std::string& chunkName, std::string* errorOut) {
    try {
        vm_.setInstructionLimit(10'000'000);
        vm_.runBuffer(code, chunkName, 1);
        return initFromTopTable(errorOut);
    } catch (const formats::LuaError& e) {
        lastError_ = e.what();
        if (errorOut) *errorOut = lastError_;
        return false;
    }
}

bool LuaMissionScript::initFromTopTable(std::string* errorOut) {
    lua_State* L = vm_.state();
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lastError_ = "mission Lua script must return a table";
        if (errorOut) *errorOut = lastError_;
        return false;
    }
    auto checkFn = [&](const char* name) {
        lua_getfield(L, -1, name);
        const bool ok = lua_isfunction(L, -1);
        lua_pop(L, 1);
        return ok;
    };
    hasOnStart_ = checkFn("on_start");
    hasOnTick_ = checkFn("on_tick");
    hasOnUnitDestroyed_ = checkFn("on_unit_destroyed");
    hasOnBuildingDestroyed_ = checkFn("on_building_destroyed");
    hasOnTileEntered_ = checkFn("on_tile_entered");

    lua_getfield(L, -1, "state");
    if (lua_istable(L, -1)) {
        hasInitialState_ = true;
        lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
        lua_pushvalue(L, -2);
        lua_setfield(L, -2, "state");
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    if (moduleRef_ != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, moduleRef_);
    moduleRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
    vm_.setInstructionLimit(kHookInstructionLimit);
    return hasAnyHook();
}

void LuaMissionScript::buildWorldApi() {
    lua_State* L = vm_.state();
    lua_createtable(L, 0, 32);

    // world.state = {}
    lua_newtable(L);
    lua_setfield(L, -2, "state");

    struct Method {
        const char* name;
        lua_CFunction fn;
    };
    static constexpr Method kMethods[] = {
        {"tick", &LuaMissionScript::l_tick},
        {"my_side", &LuaMissionScript::l_my_side},
        {"difficulty", &LuaMissionScript::l_difficulty},
        {"random", &LuaMissionScript::l_random},
        {"credits", &LuaMissionScript::l_credits},
        {"add_credits", &LuaMissionScript::l_add_credits},
        {"set_credits", &LuaMissionScript::l_set_credits},
        {"tech_level", &LuaMissionScript::l_tech_level},
        {"set_tech_level", &LuaMissionScript::l_set_tech_level},
        {"diplomacy", &LuaMissionScript::l_diplomacy},
        {"set_diplomacy", &LuaMissionScript::l_set_diplomacy},
        {"units", &LuaMissionScript::l_units},
        {"buildings", &LuaMissionScript::l_buildings},
        {"spawn_unit", &LuaMissionScript::l_spawn_unit},
        {"reinforce", &LuaMissionScript::l_reinforce},
        {"spawn_building", &LuaMissionScript::l_spawn_building},
        {"damage_unit", &LuaMissionScript::l_damage_unit},
        {"destroy_building", &LuaMissionScript::l_destroy_building},
        {"order_move", &LuaMissionScript::l_order_move},
        {"order_attack_move", &LuaMissionScript::l_order_attack_move},
        {"reveal", &LuaMissionScript::l_reveal},
        {"spice_bloom", &LuaMissionScript::l_spice_bloom},
        {"message", &LuaMissionScript::l_message},
        {"play_sound", &LuaMissionScript::l_play_sound},
        {"play_music", &LuaMissionScript::l_play_music},
        {"set_viewport", &LuaMissionScript::l_set_viewport},
        {"timer", &LuaMissionScript::l_timer},
        {"set_timer", &LuaMissionScript::l_set_timer},
        {"hide_timer", &LuaMissionScript::l_hide_timer},
        {"win", &LuaMissionScript::l_win},
        {"lose", &LuaMissionScript::l_lose},
    };
    for (const auto& m : kMethods) {
        lua_pushlightuserdata(L, this);
        lua_pushcclosure(L, m.fn, 1);
        lua_setfield(L, -2, m.name);
    }
    worldRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
}

LuaMissionScript* LuaMissionScript::selfUpvalue(lua_State* L) {
    return static_cast<LuaMissionScript*>(lua_touserdata(L, lua_upvalueindex(1)));
}

bool LuaMissionScript::isWorldSelf(lua_State* L, int idx) const {
    if (!lua_istable(L, idx) || worldRef_ == LUA_NOREF) return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
    const bool same = lua_rawequal(L, idx, -1) != 0;
    lua_pop(L, 1);
    return same;
}

const char* LuaMissionScript::internSound(const std::string& name) {
    for (const std::string& s : internedSounds_) {
        if (s == name) return s.c_str();
    }
    internedSounds_.push_back(name);
    return internedSounds_.back().c_str();
}

void LuaMissionScript::reportError(World& world, const std::string& err) {
    lastError_ = err;
    if (!errorReported_) {
        errorReported_ = true;
        world.queueCustomMessage("[Lua] " + err);
    }
}

void LuaMissionScript::pushUnitTable(const World& world, const Unit& u) {
    lua_State* L = vm_.state();
    lua_createtable(L, 0, 11);
    lua_pushinteger(L, u.side);
    lua_setfield(L, -2, "side");
    lua_pushinteger(L, u.index);
    lua_setfield(L, -2, "index");
    lua_pushinteger(L, u.type);
    lua_setfield(L, -2, "type");
    if (const auto* T = world.rules().templates; T && u.type >= 0 && u.type < formats::kMaxUnitTypes) {
        const std::string_view tname = trimNull(T->bin.unitNames[u.type], sizeof(T->bin.unitNames[u.type]));
        lua_pushlstring(L, tname.data(), tname.size());
        lua_setfield(L, -2, "name");
        const std::string_view gname = formats::unitGroupName(u.type);
        lua_pushlstring(L, gname.data(), gname.size());
        lua_setfield(L, -2, "group");
        lua_pushinteger(L, T->bin.units[u.type].hitPoints);
        lua_setfield(L, -2, "max_health");
        lua_pushboolean(L, T->bin.units[u.type].isInfantry != 0);
        lua_setfield(L, -2, "infantry");
    }
    lua_pushinteger(L, u.blockFromX);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, u.blockFromY);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, u.health);
    lua_setfield(L, -2, "health");
    lua_pushinteger(L, u.tag);
    lua_setfield(L, -2, "tag");
    lua_pushinteger(L, u.attackerSide == 0xFF ? -1 : static_cast<int>(u.attackerSide));
    lua_setfield(L, -2, "attacker_side");
}

void LuaMissionScript::pushBuildingTable(const World& world, const Building& b) {
    lua_State* L = vm_.state();
    lua_createtable(L, 0, 10);
    lua_pushinteger(L, b.side);
    lua_setfield(L, -2, "side");
    lua_pushinteger(L, b.index);
    lua_setfield(L, -2, "index");
    lua_pushinteger(L, b.type);
    lua_setfield(L, -2, "type");
    if (const auto* T = world.rules().templates; T && b.type >= 0 && b.type < formats::kMaxBuildingTypes) {
        const std::string_view tname = trimNull(T->bin.buildingNames[b.type], sizeof(T->bin.buildingNames[b.type]));
        lua_pushlstring(L, tname.data(), tname.size());
        lua_setfield(L, -2, "name");
        const std::string_view gname = formats::buildingGroupName(b.type);
        lua_pushlstring(L, gname.data(), gname.size());
        lua_setfield(L, -2, "group");
        lua_pushinteger(L, T->bin.buildings[b.type].hitPoints);
        lua_setfield(L, -2, "max_health");
    }
    lua_pushinteger(L, b.tileX);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, b.tileY);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, b.health);
    lua_setfield(L, -2, "health");
    lua_pushinteger(L, b.tag);
    lua_setfield(L, -2, "tag");
    lua_pushinteger(L, b.attackerSide == 0xFF ? -1 : static_cast<int>(b.attackerSide));
    lua_setfield(L, -2, "attacker_side");
}

void LuaMissionScript::onStart(World& world) {
    world_ = &world;
    if (!hasOnStart_ || moduleRef_ == LUA_NOREF || callDepth_ >= 8) return;
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    ++callDepth_;
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, moduleRef_);
        lua_getfield(L, -1, "on_start");
        lua_remove(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
        vm_.setInstructionLimit(kHookInstructionLimit);
        vm_.call(1, 0, "on_start");
    } catch (const formats::LuaError& e) {
        lua_settop(L, top);
        reportError(world, e.what());
    }
    --callDepth_;
}

void LuaMissionScript::onTick(World& world) {
    world_ = &world;
    if (!hasOnTick_ || moduleRef_ == LUA_NOREF || callDepth_ >= 8) return;
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    ++callDepth_;
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, moduleRef_);
        lua_getfield(L, -1, "on_tick");
        lua_remove(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
        lua_pushinteger(L, static_cast<lua_Integer>(world.gameTicks()));
        vm_.setInstructionLimit(kHookInstructionLimit);
        vm_.call(2, 0, "on_tick");
    } catch (const formats::LuaError& e) {
        lua_settop(L, top);
        reportError(world, e.what());
    }
    --callDepth_;
}

void LuaMissionScript::onUnitDestroyed(World& world, const Unit& u) {
    world_ = &world;
    if (!hasOnUnitDestroyed_ || moduleRef_ == LUA_NOREF || callDepth_ >= 8) return;
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    ++callDepth_;
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, moduleRef_);
        lua_getfield(L, -1, "on_unit_destroyed");
        lua_remove(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
        pushUnitTable(world, u);
        vm_.setInstructionLimit(kHookInstructionLimit);
        vm_.call(2, 0, "on_unit_destroyed");
    } catch (const formats::LuaError& e) {
        lua_settop(L, top);
        reportError(world, e.what());
    }
    --callDepth_;
}

void LuaMissionScript::onBuildingDestroyed(World& world, const Building& b) {
    world_ = &world;
    if (!hasOnBuildingDestroyed_ || moduleRef_ == LUA_NOREF || callDepth_ >= 8) return;
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    ++callDepth_;
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, moduleRef_);
        lua_getfield(L, -1, "on_building_destroyed");
        lua_remove(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
        pushBuildingTable(world, b);
        vm_.setInstructionLimit(kHookInstructionLimit);
        vm_.call(2, 0, "on_building_destroyed");
    } catch (const formats::LuaError& e) {
        lua_settop(L, top);
        reportError(world, e.what());
    }
    --callDepth_;
}

void LuaMissionScript::onTileEntered(World& world, const Unit& u, int x, int y) {
    world_ = &world;
    if (!hasOnTileEntered_ || moduleRef_ == LUA_NOREF || callDepth_ >= 8) return;
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    ++callDepth_;
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, moduleRef_);
        lua_getfield(L, -1, "on_tile_entered");
        lua_remove(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
        pushUnitTable(world, u);
        lua_pushinteger(L, x);
        lua_pushinteger(L, y);
        vm_.setInstructionLimit(kHookInstructionLimit);
        vm_.call(4, 0, "on_tile_entered");
    } catch (const formats::LuaError& e) {
        lua_settop(L, top);
        reportError(world, e.what());
    }
    --callDepth_;
}

int LuaMissionScript::pushCustomMessage(std::string text) {
    const int idx = static_cast<int>(customMessages_.size());
    customMessages_.push_back(std::move(text));
    return idx;
}

const std::string* LuaMissionScript::customMessage(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= customMessages_.size()) return nullptr;
    return &customMessages_[static_cast<std::size_t>(index)];
}

void LuaMissionScript::saveState(SaveWriter& out) const {
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
    lua_getfield(L, -1, "state");
    writeValue(out, L, -1, 0);
    lua_settop(L, top);

    out.u32(static_cast<std::uint32_t>(customMessages_.size()));
    for (const std::string& m : customMessages_) out.str(m);
}

void LuaMissionScript::loadState(SaveReader& in) {
    lua_State* L = vm_.state();
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
    readAndPushValue(in, L, 0);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
    }
    lua_setfield(L, -2, "state");
    lua_settop(L, top);

    const std::uint32_t msgCount = in.u32();
    if (msgCount > 4096) throw SaveError("save game: too many custom lua messages");
    customMessages_.resize(msgCount);
    for (std::string& m : customMessages_) m = in.str();
}

void LuaMissionScript::resetState() {
    lua_State* L = vm_.state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, worldRef_);
    lua_newtable(L);
    lua_setfield(L, -2, "state");
    lua_pop(L, 1);
    customMessages_.clear();
}

// ---------------------------------------------------------------------------
// Lua `world` API methods

int LuaMissionScript::l_tick(lua_State* L) {
    auto* self = selfUpvalue(L);
    lua_pushinteger(L, static_cast<lua_Integer>(self->world_->gameTicks()));
    return 1;
}

int LuaMissionScript::l_my_side(lua_State* L) {
    auto* self = selfUpvalue(L);
    lua_pushinteger(L, self->world_->mySide());
    return 1;
}

int LuaMissionScript::l_difficulty(lua_State* L) {
    auto* self = selfUpvalue(L);
    lua_pushinteger(L, self->world_->difficulty);
    return 1;
}

int LuaMissionScript::l_random(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int base = self->argBase(L);
    const int nargs = lua_gettop(L) - base + 1;
    const std::uint32_t r = static_cast<std::uint32_t>(self->world_->rng().next()) & 0x7FFFu;
    if (nargs <= 0) {
        lua_pushnumber(L, static_cast<lua_Number>(r) / 32768.0);
        return 1;
    }
    lua_Integer low = 1, up = 0;
    if (nargs == 1) {
        up = luaL_checkinteger(L, base);
        if (up == 0) {
            lua_pushinteger(L, static_cast<lua_Integer>(r));
            return 1;
        }
    } else {
        low = luaL_checkinteger(L, base);
        up = luaL_checkinteger(L, base + 1);
    }
    luaL_argcheck(L, low <= up, base, "interval is empty");
    const std::uint64_t span = static_cast<std::uint64_t>(up - low) + 1ull;
    const std::uint64_t r30 = (static_cast<std::uint64_t>(r) << 15) |
                              (static_cast<std::uint64_t>(self->world_->rng().next()) & 0x7FFFu);
    lua_pushinteger(L, low + static_cast<lua_Integer>(r30 % span));
    return 1;
}

int LuaMissionScript::l_credits(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    lua_pushinteger(L, self->world_->credits(side));
    return 1;
}

int LuaMissionScript::l_add_credits(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const auto delta = static_cast<std::int32_t>(luaL_checkinteger(L, b + 1));
    const bool immediate = lua_isnoneornil(L, b + 2) ? true : (lua_toboolean(L, b + 2) != 0);
    Side& S = self->world_->sides_[side];
    if (!immediate) {
        self->world_->addCash(side, delta);
    } else if (delta >= 0) {
        S.cash += delta;
    } else {
        std::int32_t take = -delta;
        const std::int32_t fromCash = std::min(S.cash, take);
        S.cash -= fromCash;
        take -= fromCash;
        S.spice = std::max<std::int32_t>(0, S.spice - take);
    }
    lua_pushinteger(L, self->world_->credits(side));
    return 1;
}

int LuaMissionScript::l_set_credits(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const auto target = std::max<std::int32_t>(0, static_cast<std::int32_t>(luaL_checkinteger(L, b + 1)));
    Side& S = self->world_->sides_[side];
    S.spice = 0;
    S.cashDrip = 0;
    S.spiceDrip = 0;
    S.cash = target;
    return 0;
}

int LuaMissionScript::l_tech_level(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    lua_pushinteger(L, self->world_->sides_[side].techLevel);
    return 1;
}

int LuaMissionScript::l_set_tech_level(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int lvl = std::clamp(static_cast<int>(luaL_checkinteger(L, b + 1)), 0, 10);
    self->world_->sides_[side].techLevel = lvl;
    self->world_->updateIcons(side);
    return 0;
}

int LuaMissionScript::l_diplomacy(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int s1 = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int s2 = static_cast<int>(luaL_checkinteger(L, b + 1)) & 7;
    lua_pushinteger(L, self->world_->diplomacy(s1, s2));
    return 1;
}

int LuaMissionScript::l_set_diplomacy(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int s1 = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int s2 = static_cast<int>(luaL_checkinteger(L, b + 1)) & 7;
    int rel = 1;
    if (lua_isinteger(L, b + 2)) {
        rel = std::clamp(static_cast<int>(lua_tointeger(L, b + 2)), 0, 2);
    } else if (lua_type(L, b + 2) == LUA_TSTRING) {
        const char* s = lua_tostring(L, b + 2);
        if (eqNoCase(s, "ally") || eqNoCase(s, "allied")) rel = 0;
        else if (eqNoCase(s, "neutral")) rel = 2;
        else rel = 1;
    }
    self->world_->setDiplomacy(s1, s2, static_cast<std::uint8_t>(rel));
    if (rel == 0 || rel == 2) self->world_->resetEnemyForSide(s1, s2);
    return 0;
}

int LuaMissionScript::l_units(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    int filterSide = -1;
    int filterType = -2;  // -2 = no filter
    int filterTag = -1;
    bool hasArea = false;
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;

    if (lua_istable(L, b)) {
        lua_getfield(L, b, "side");
        if (lua_isinteger(L, -1)) filterSide = static_cast<int>(lua_tointeger(L, -1)) & 7;
        lua_pop(L, 1);

        lua_getfield(L, b, "type");
        if (!lua_isnil(L, -1)) filterType = resolveUnitType(W, filterSide >= 0 ? filterSide : 0, L, -1);
        lua_pop(L, 1);

        lua_getfield(L, b, "tag");
        if (lua_isinteger(L, -1)) filterTag = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);

        lua_getfield(L, b, "area");
        if (lua_istable(L, -1)) {
            hasArea = true;
            lua_rawgeti(L, -1, 1); ax0 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            lua_rawgeti(L, -1, 2); ay0 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            lua_rawgeti(L, -1, 3); ax1 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            lua_rawgeti(L, -1, 4); ay1 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            if (ax0 > ax1) std::swap(ax0, ax1);
            if (ay0 > ay1) std::swap(ay0, ay1);
        }
        lua_pop(L, 1);
    }

    lua_newtable(L);
    int outIdx = 1;
    for (int s = 0; s < kMaxSides; ++s) {
        if (filterSide >= 0 && s != filterSide) continue;
        const Side& side = W.sides_[s];
        for (int i = side.firstUnit; i != -1; i = side.nextObject(i)) {
            const Unit& u = side.units[i];
            if (!u.alive || u.state == UnitState::Dead) continue;
            if (filterType != -2 && u.type != filterType) continue;
            if (filterTag >= 0 && u.tag != filterTag) continue;
            if (hasArea && (u.blockFromX < ax0 || u.blockFromX > ax1 || u.blockFromY < ay0 || u.blockFromY > ay1))
                continue;
            self->pushUnitTable(W, u);
            lua_rawseti(L, -2, outIdx++);
        }
    }
    return 1;
}

int LuaMissionScript::l_buildings(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    int filterSide = -1;
    int filterType = -2;
    int filterTag = -1;
    bool hasArea = false;
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;

    if (lua_istable(L, b)) {
        lua_getfield(L, b, "side");
        if (lua_isinteger(L, -1)) filterSide = static_cast<int>(lua_tointeger(L, -1)) & 7;
        lua_pop(L, 1);

        lua_getfield(L, b, "type");
        if (!lua_isnil(L, -1)) filterType = resolveBuildingType(W, filterSide >= 0 ? filterSide : 0, L, -1);
        lua_pop(L, 1);

        lua_getfield(L, b, "tag");
        if (lua_isinteger(L, -1)) filterTag = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);

        lua_getfield(L, b, "area");
        if (lua_istable(L, -1)) {
            hasArea = true;
            lua_rawgeti(L, -1, 1); ax0 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            lua_rawgeti(L, -1, 2); ay0 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            lua_rawgeti(L, -1, 3); ax1 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            lua_rawgeti(L, -1, 4); ay1 = static_cast<int>(lua_tointeger(L, -1)); lua_pop(L, 1);
            if (ax0 > ax1) std::swap(ax0, ax1);
            if (ay0 > ay1) std::swap(ay0, ay1);
        }
        lua_pop(L, 1);
    }

    lua_newtable(L);
    int outIdx = 1;
    for (int s = 0; s < kMaxSides; ++s) {
        if (filterSide >= 0 && s != filterSide) continue;
        const Side& side = W.sides_[s];
        for (int i = side.firstBuilding; i != -1; i = side.nextObject(i)) {
            const Building& bl = side.buildings[i];
            if (!bl.alive || bl.state == 17) continue;
            if (W.buildingTemplate(bl).specialBehavior == building_behaviour::kConcrete && filterType == -2)
                continue;
            if (filterType != -2 && bl.type != filterType) continue;
            if (filterTag >= 0 && bl.tag != filterTag) continue;
            if (hasArea && (bl.tileX < ax0 || bl.tileX > ax1 || bl.tileY < ay0 || bl.tileY > ay1)) continue;
            self->pushBuildingTable(W, bl);
            lua_rawseti(L, -2, outIdx++);
        }
    }
    return 1;
}

int LuaMissionScript::l_spawn_unit(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int type = resolveUnitType(W, side, L, b + 1);
    if (type < 0) return luaL_argerror(L, b + 1, "unknown unit type or group name");
    int x = static_cast<int>(luaL_checkinteger(L, b + 2));
    int y = static_cast<int>(luaL_checkinteger(L, b + 3));
    const int tag = lua_isinteger(L, b + 4) ? static_cast<int>(lua_tointeger(L, b + 4)) : 0;
    W.nearestFreeTile(x, y, 12);
    const int idx = W.addUnit(side, type, x, y, x, y, 0, 0);
    if (idx < 0) {
        lua_pushnil(L);
        return 1;
    }
    if (tag != 0) W.sides_[side].units[idx].tag = static_cast<std::uint8_t>(tag & 0xFF);
    lua_pushinteger(L, idx);
    return 1;
}

int LuaMissionScript::l_reinforce(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    luaL_checktype(L, b + 1, LUA_TTABLE);
    const int x = static_cast<int>(luaL_checkinteger(L, b + 2));
    const int y = static_cast<int>(luaL_checkinteger(L, b + 3));
    const int deployAction = lua_isinteger(L, b + 4) ? static_cast<int>(lua_tointeger(L, b + 4)) : 0;

    std::vector<std::uint8_t> units;
    const lua_Integer n = luaL_len(L, b + 1);
    for (lua_Integer i = 1; i <= n && i <= 250; ++i) {
        lua_rawgeti(L, b + 1, i);
        const int t = resolveUnitType(W, side, L, -1);
        lua_pop(L, 1);
        if (t < 0) return luaL_argerror(L, b + 1, "unknown unit type in reinforcement list");
        units.push_back(static_cast<std::uint8_t>(t));
    }
    bool any = false;
    for (std::size_t off = 0; off < units.size(); off += 25) {
        const int chunk = static_cast<int>(std::min<std::size_t>(25, units.size() - off));
        if (W.startReinforcement(side, x, y, units.data() + off, chunk, deployAction, 1) >= 0) any = true;
    }
    lua_pushboolean(L, any ? 1 : 0);
    return 1;
}

int LuaMissionScript::l_spawn_building(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int type = resolveBuildingType(W, side, L, b + 1);
    if (type < 0) return luaL_argerror(L, b + 1, "unknown building type or group name");
    const int x = static_cast<int>(luaL_checkinteger(L, b + 2));
    const int y = static_cast<int>(luaL_checkinteger(L, b + 3));
    const bool concrete = lua_isnoneornil(L, b + 4) ? true : (lua_toboolean(L, b + 4) != 0);
    if (!W.canCheatSpawnBuilding(type, x, y)) {
        lua_pushnil(L);
        return 1;
    }
    const int idx = W.addBuilding(side, type, x, y, concrete, true, false);
    if (idx < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, idx);
    return 1;
}

int LuaMissionScript::l_damage_unit(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int idx = static_cast<int>(luaL_checkinteger(L, b + 1));
    const auto dmg = static_cast<std::int32_t>(luaL_checkinteger(L, b + 2));
    Unit* u = W.unit(side, idx);
    if (!u || u->state == UnitState::Dead || dmg <= 0) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (dmg >= u->health && W.unitTemplate(*u).specialBehavior != behaviour::kSandworm) {
        ++W.sides_[side].unitsLost;
        ++W.sides_[side].unitsLostPerType[u->type];
        W.destroyUnit(*u);
    } else {
        u->health = std::max<std::int32_t>(1, u->health - dmg);
    }
    lua_pushboolean(L, 1);
    return 1;
}

int LuaMissionScript::l_destroy_building(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int idx = static_cast<int>(luaL_checkinteger(L, b + 1));
    Building* bl = W.building(side, idx);
    if (!bl || bl->state == 17) {
        lua_pushboolean(L, 0);
        return 1;
    }
    ++W.sides_[side].buildingsLost;
    W.destroyBuilding(*bl, false);
    lua_pushboolean(L, 1);
    return 1;
}

static void issueUnitOrderList(lua_State* L, int b, World& W, bool attackMove) {
    const int side = static_cast<int>(luaL_checkinteger(L, b)) & 7;
    const int x = static_cast<int>(luaL_checkinteger(L, b + 2));
    const int y = static_cast<int>(luaL_checkinteger(L, b + 3));
    auto sendOne = [&](int idx) {
        if (idx < 0) return;
        if (attackMove) W.orderAttackMove(side, idx, x, y);
        else W.orderMove(side, idx, x, y);
    };
    if (lua_isinteger(L, b + 1)) {
        sendOne(static_cast<int>(lua_tointeger(L, b + 1)));
    } else if (lua_istable(L, b + 1)) {
        lua_getfield(L, b + 1, "index");
        if (lua_isinteger(L, -1)) {
            const int idx = static_cast<int>(lua_tointeger(L, -1));
            lua_pop(L, 1);
            sendOne(idx);
            return;
        }
        lua_pop(L, 1);
        const lua_Integer n = luaL_len(L, b + 1);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, b + 1, i);
            if (lua_isinteger(L, -1)) {
                sendOne(static_cast<int>(lua_tointeger(L, -1)));
            } else if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "index");
                if (lua_isinteger(L, -1)) sendOne(static_cast<int>(lua_tointeger(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
    }
}

int LuaMissionScript::l_order_move(lua_State* L) {
    auto* self = selfUpvalue(L);
    issueUnitOrderList(L, self->argBase(L), *self->world_, false);
    return 0;
}

int LuaMissionScript::l_order_attack_move(lua_State* L) {
    auto* self = selfUpvalue(L);
    issueUnitOrderList(L, self->argBase(L), *self->world_, true);
    return 0;
}

int LuaMissionScript::l_reveal(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    if (lua_isnoneornil(L, b)) {
        W.revealMap();
        return 0;
    }
    const int x = static_cast<int>(luaL_checkinteger(L, b));
    const int y = static_cast<int>(luaL_checkinteger(L, b + 1));
    const int r = lua_isnoneornil(L, b + 2) ? 5 : std::max(0, static_cast<int>(luaL_checkinteger(L, b + 2)));
    if (r <= 7) {
        W.revealCircle(x, y, r);
    } else {
        const int capped = std::min(r, 64);
        for (int dy = -capped; dy <= capped; dy += 5) {
            for (int dx = -capped; dx <= capped; dx += 5) {
                if (dx * dx + dy * dy <= capped * capped) W.revealCircle(x + dx, y + dy, 5);
            }
        }
    }
    return 0;
}

int LuaMissionScript::l_spice_bloom(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int x = static_cast<int>(luaL_checkinteger(L, b));
    const int y = static_cast<int>(luaL_checkinteger(L, b + 1));
    const int size = lua_isnoneornil(L, b + 2) ? 5 : std::clamp(static_cast<int>(luaL_checkinteger(L, b + 2)), 1, 10);
    self->world_->spiceMound(x, y, size);
    return 0;
}

int LuaMissionScript::l_message(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    if (lua_isinteger(L, b) && lua_type(L, b) == LUA_TNUMBER) {
        W.speech("S_CHATMSG", false);
        W.messages_.push_back({static_cast<int>(lua_tointeger(L, b)), W.gameTicks()});
    } else {
        std::size_t len = 0;
        const char* s = luaL_checklstring(L, b, &len);
        W.speech("S_CHATMSG", false);
        W.queueCustomMessage(std::string(s, len));
    }
    return 0;
}

int LuaMissionScript::l_play_sound(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    World& W = *self->world_;
    const int tx = lua_isinteger(L, b + 1) ? static_cast<int>(lua_tointeger(L, b + 1)) : -1;
    const int ty = lua_isinteger(L, b + 2) ? static_cast<int>(lua_tointeger(L, b + 2)) : -1;
    if (lua_isinteger(L, b) && lua_type(L, b) == LUA_TNUMBER) {
        const int id = static_cast<int>(lua_tointeger(L, b));
        W.sounds_.push_back({id, nullptr, 0, tx, ty});
    } else {
        const char* s = luaL_checkstring(L, b);
        const char* interned = self->internSound(s);
        if (tx >= 0 && ty >= 0) W.playNamed(interned, 0, tx, ty);
        else W.speech(interned, true);
    }
    return 0;
}

int LuaMissionScript::l_play_music(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    self->world_->extUiRequests().music = luaL_checkstring(L, b);
    return 0;
}

int LuaMissionScript::l_set_viewport(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    const int tx = static_cast<int>(luaL_checkinteger(L, b));
    const int ty = static_cast<int>(luaL_checkinteger(L, b + 1));
    const bool centred = lua_isnoneornil(L, b + 2) ? true : (lua_toboolean(L, b + 2) != 0);
    auto& req = self->world_->extUiRequests();
    req.viewport = true;
    req.viewportX = tx * 32 + (centred ? 16 : 0);
    req.viewportY = ty * 32 + (centred ? 16 : 0);
    req.viewportCentred = centred;
    return 0;
}

int LuaMissionScript::l_timer(lua_State* L) {
    auto* self = selfUpvalue(L);
    lua_pushinteger(L, self->world_->missionTimer());
    return 1;
}

int LuaMissionScript::l_set_timer(lua_State* L) {
    auto* self = selfUpvalue(L);
    const int b = self->argBase(L);
    self->world_->timerValue_ = static_cast<std::int32_t>(luaL_checkinteger(L, b));
    return 0;
}

int LuaMissionScript::l_hide_timer(lua_State* L) {
    auto* self = selfUpvalue(L);
    self->world_->timerValue_ = -1;
    return 0;
}

int LuaMissionScript::l_win(lua_State* L) {
    auto* self = selfUpvalue(L);
    self->world_->missionOutcome(true);
    return 0;
}

int LuaMissionScript::l_lose(lua_State* L) {
    auto* self = selfUpvalue(L);
    self->world_->missionOutcome(false);
    return 0;
}

}  // namespace d2k::game
