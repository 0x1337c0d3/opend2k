#pragma once
// Live deterministic Lua 5.4 mission scripting (on_start, on_tick, on_unit_destroyed,
// on_building_destroyed, on_tile_entered) and savegame v11 serialization of world.state.
// Pure C++20 + embedded Lua 5.4: no OS/clock/I/O access; math.random and world:random()
// draw from World::rng_ so replays and save/load stay bit-identical.

#include "formats/lua_vm.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace d2k::game {

class SaveReader;
class SaveWriter;
class World;
struct Building;
struct Unit;

class LuaMissionScript {
public:
    static constexpr int kHookInstructionLimit = 250'000;

    LuaMissionScript(World& world, std::vector<std::string> searchRoots = {});
    ~LuaMissionScript();
    LuaMissionScript(const LuaMissionScript&) = delete;
    LuaMissionScript& operator=(const LuaMissionScript&) = delete;

    // Load a mission Lua file or buffer returning a mission table. Returns true if the script
    // loaded cleanly AND defines at least one live hook (on_start, on_tick, on_unit_destroyed,
    // on_building_destroyed, on_tile_entered) or an initial `state` table.
    bool loadFile(const std::string& path, std::string* errorOut = nullptr);
    bool loadBuffer(std::string_view code, const std::string& chunkName, std::string* errorOut = nullptr);

    bool hasAnyHook() const {
        return hasOnStart_ || hasOnTick_ || hasOnUnitDestroyed_ || hasOnBuildingDestroyed_ || hasOnTileEntered_ ||
               hasInitialState_;
    }
    const std::string& lastError() const { return lastError_; }

    // Lifecycle & event hooks. Runtime errors or instruction-limit timeouts are caught,
    // recorded in lastError(), and surfaced once as an in-game message without crashing.
    void onStart(World& world);
    void onTick(World& world);
    void onUnitDestroyed(World& world, const Unit& u);
    void onBuildingDestroyed(World& world, const Building& b);
    void onTileEntered(World& world, const Unit& u, int x, int y);

    // Custom message strings queued via world:message("...") during the current tick(s).
    int pushCustomMessage(std::string text);
    const std::string* customMessage(int index) const;
    void clearCustomMessages() { customMessages_.clear(); }

    // Deterministic v11 savegame serialization of `world.state` and pending custom messages.
    void saveState(SaveWriter& out) const;
    void loadState(SaveReader& in);
    void resetState();

private:
    World* world_ = nullptr;
    formats::LuaVm vm_;
    int moduleRef_ = -2;  // LUA_NOREF
    int worldRef_ = -2;   // LUA_NOREF
    bool hasOnStart_ = false;
    bool hasOnTick_ = false;
    bool hasOnUnitDestroyed_ = false;
    bool hasOnBuildingDestroyed_ = false;
    bool hasOnTileEntered_ = false;
    bool hasInitialState_ = false;
    bool errorReported_ = false;
    int callDepth_ = 0;
    std::string lastError_;
    std::vector<std::string> customMessages_;
    std::deque<std::string> internedSounds_;

    bool initFromTopTable(std::string* errorOut);
    void buildWorldApi();
    void reportError(World& world, const std::string& err);
    const char* internSound(const std::string& name);

    void pushUnitTable(const World& world, const Unit& u);
    void pushBuildingTable(const World& world, const Building& b);

    static LuaMissionScript* selfUpvalue(lua_State* L);
    bool isWorldSelf(lua_State* L, int idx) const;
    int argBase(lua_State* L) const { return isWorldSelf(L, 1) ? 2 : 1; }

    static int l_tick(lua_State* L);
    static int l_my_side(lua_State* L);
    static int l_difficulty(lua_State* L);
    static int l_random(lua_State* L);
    static int l_credits(lua_State* L);
    static int l_add_credits(lua_State* L);
    static int l_set_credits(lua_State* L);
    static int l_tech_level(lua_State* L);
    static int l_set_tech_level(lua_State* L);
    static int l_diplomacy(lua_State* L);
    static int l_set_diplomacy(lua_State* L);
    static int l_units(lua_State* L);
    static int l_buildings(lua_State* L);
    static int l_spawn_unit(lua_State* L);
    static int l_reinforce(lua_State* L);
    static int l_spawn_building(lua_State* L);
    static int l_damage_unit(lua_State* L);
    static int l_destroy_building(lua_State* L);
    static int l_order_move(lua_State* L);
    static int l_order_attack_move(lua_State* L);
    static int l_reveal(lua_State* L);
    static int l_spice_bloom(lua_State* L);
    static int l_message(lua_State* L);
    static int l_play_sound(lua_State* L);
    static int l_play_music(lua_State* L);
    static int l_set_viewport(lua_State* L);
    static int l_timer(lua_State* L);
    static int l_set_timer(lua_State* L);
    static int l_hide_timer(lua_State* L);
    static int l_win(lua_State* L);
    static int l_lose(lua_State* L);
};

}  // namespace d2k::game
