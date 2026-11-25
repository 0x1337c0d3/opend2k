#pragma once
// Bidirectional Lua exporters and loaders for Dune 2000 rule & template files:
//   rules/common.lua       - shared enums & helpers (House, Armor, SpeedType, extend)
//   rules/vars.lua         - VARS.BIN
//   rules/armour.lua       - ARMOUR.BIN
//   rules/speed.lua        - SPEED.BIN
//   rules/colours.lua      - COLOURS.BIN
//   rules/techpos.lua      - TECHPOS.BIN
//   rules/tiledata.lua     - TILEDATA.BIN
//   rules/tileatr/*.lua    - TILEATR1..7.BIN
//   rules/builexp.lua      - BUILEXP.BIN
//   rules/circles.lua      - CIRCLES.BIN
//   rules/templates.lua    - Templates.bin (requiring roles.lua, art.lua, weapons.lua,
//                            explosions.lua, buildings.lua, units.lua)

#include "formats/bintables.hpp"
#include "formats/techpos.hpp"
#include "formats/templates.hpp"
#include "formats/tileatr.hpp"
#include "formats/vars.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace d2k::formats {

void writeRulesCommonLua(const std::string& rulesDir);

// Canonical CamelCase aliases for standard Dune 2000 unit/building template indices ("" when past stock table).
std::string_view unitGroupName(int unitIndex);
std::string_view buildingGroupName(int buildingIndex);

void exportVarsToLua(const Vars& v, const std::string& path);
Vars loadVarsFromLua(const std::string& path);

void exportArmourToLua(const ArmourTable& a, const std::string& path);
ArmourTable loadArmourFromLua(const std::string& path);

void exportSpeedToLua(const SpeedTable& s, const std::string& path);
SpeedTable loadSpeedFromLua(const std::string& path);

void exportColoursToLua(const HouseColours& c, const std::string& path);
HouseColours loadColoursFromLua(const std::string& path);

void exportTechPosToLua(const TechPos& tp, const std::string& path);
TechPos loadTechPosFromLua(const std::string& path);

void exportTileDataToLua(const TileData& td, const Templates* namesHint, const std::string& path);
TileData loadTileDataFromLua(const std::string& path);

void exportTileAtrToLua(const TileAtr& ta, const std::string& path);
TileAtr loadTileAtrFromLua(const std::string& path);

void exportByteTableToLua(std::span<const std::uint8_t> bytes, const std::string& comment, int perRow,
                          const std::string& path);
std::vector<std::uint8_t> loadByteTableFromLua(const std::string& path);

// Writes rules/templates.lua + rules/{roles,art,weapons,explosions,buildings,units}.lua.
void exportTemplatesToLuaDir(const Templates& t, const ArmourTable* armourHint, const SpeedTable* speedHint,
                             const std::string& rulesDir);
// Loads Templates from rules/templates.lua (resolving `require("rules.*")` across `searchLuaRoots`).
Templates loadTemplatesFromLua(const std::string& templatesLuaPath, const std::vector<std::string>& searchLuaRoots,
                               const ArmourTable* armourHint = nullptr, const SpeedTable* speedHint = nullptr);

}  // namespace d2k::formats
