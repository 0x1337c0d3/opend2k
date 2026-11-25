#pragma once
// Bidirectional Lua exporters and loaders for Dune 2000 maps, multiplayer map catalogs,
// and missions (.MAP + .MIS + MissionIni unified into <STEM>.mis.lua).

#include "formats/bintables.hpp"
#include "formats/map.hpp"
#include "formats/mis.hpp"
#include "formats/mission_ini.hpp"
#include "formats/templates.hpp"

#include <string>
#include <utility>
#include <vector>

namespace d2k::formats {

struct LoadedLuaMission {
    MisFile mis;
    MissionIni ini;
    bool hasLiveHooks = false;  // true if on_start / on_tick / on_* functions are defined
};

void exportMultiplayerMapsToLua(const std::vector<std::pair<std::string, std::string>>& maps, const std::string& path);
std::vector<std::pair<std::string, std::string>> loadMultiplayerMapsFromLua(const std::string& path);

void exportMapToLua(const MapFile& map, const TileData* tileDataHint, const Templates* templatesHint,
                    const std::string& path);
MapFile loadMapFromLua(const std::string& path);

void exportMissionToLua(const MisFile& mis, const MissionIni* ini, const std::string& path);
LoadedLuaMission loadMissionFromLua(const std::string& path, const std::vector<std::string>& searchLuaRoots = {});

}  // namespace d2k::formats
