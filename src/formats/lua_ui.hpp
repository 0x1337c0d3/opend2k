#pragma once
// Bidirectional Lua exporters and loaders for Dune 2000 UI, localization, sound-mapping,
// menu layout, and campaign progression files (originally data/UI_DATA/*.uib and *.uil).

#include "formats/uib.hpp"
#include "formats/uil.hpp"
#include "game/campaign.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace d2k::formats {

void exportUibToLua(const StringTable& table, const std::string& comment, const std::string& path);
StringTable loadUibFromLua(const std::string& path);

void exportMenusToLua(const std::vector<std::pair<std::string, std::string>>& orderedMenus, const std::string& path);
void exportMenusMapToLua(const std::unordered_map<std::string, std::string>& menus, const std::string& path);
std::unordered_map<std::string, std::string> loadMenusFromLua(const std::string& path);

void exportUiColoursToLua(const std::unordered_map<std::string, std::uint32_t>& colours, const std::string& path);
std::unordered_map<std::string, std::uint32_t> loadUiColoursFromLua(const std::string& path);

void exportUilToLua(const UilPage& page, const std::string& path);
UilPage loadUilFromLua(const std::string& path);

void exportCampaignToLua(const game::CampaignTable& table, const std::string& path);
game::CampaignTable loadCampaignFromLua(const std::string& path);

}  // namespace d2k::formats
