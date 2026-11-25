#include "platform/lua_export.hpp"

#include "formats/aud.hpp"
#include "formats/bintables.hpp"
#include "formats/io.hpp"
#include "formats/lua_map_mis.hpp"
#include "formats/lua_rules.hpp"
#include "formats/lua_ui.hpp"
#include "formats/lua_vm.hpp"
#include "formats/map.hpp"
#include "formats/mis.hpp"
#include "formats/mission_ini.hpp"
#include "formats/png_wav_io.hpp"
#include "formats/r16.hpp"
#include "formats/soundrs.hpp"
#include "formats/techpos.hpp"
#include "formats/templates.hpp"
#include "formats/tga.hpp"
#include "formats/tileatr.hpp"
#include "formats/uib.hpp"
#include "formats/uil.hpp"
#include "formats/utf8_bom.hpp"
#include "formats/vars.hpp"
#include "game/campaign.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <vector>

namespace d2k::platform {

namespace {

namespace fs = std::filesystem;

std::string lowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upperStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string trimWs(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    s.erase(0, i);
    return s;
}

// Preserves original file order of [Maps] in MultiplayerMaps.ini.
std::vector<std::pair<std::string, std::string>> readOrderedMultiplayerMaps(const std::string& path) {
    std::vector<std::pair<std::string, std::string>> out;
    if (path.empty()) return out;
    std::ifstream in(path);
    if (!in) return out;
    formats::skipUtf8Bom(in);
    bool inMaps = false;
    std::string line;
    while (std::getline(in, line)) {
        line = trimWs(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            inMaps = lowerStr(line.substr(1, line.size() - 2)) == "maps";
            continue;
        }
        if (!inMaps) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trimWs(line.substr(0, eq));
        std::string v = trimWs(line.substr(eq + 1));
        if (!k.empty()) out.emplace_back(std::move(k), std::move(v));
    }
    return out;
}

formats::R16File convertXmasR8(const std::string& r8Path, const std::string& palPath) {
    formats::R16File f = formats::loadR16(r8Path);
    const auto pal = formats::readFile(palPath);
    if (pal.size() < 0x300) return f;
    std::array<std::uint16_t, 256> c16{};
    for (int i = 0; i < 256; ++i) {
        const auto r = static_cast<std::uint8_t>(pal[i * 3] << 2);
        const auto g = static_cast<std::uint8_t>(pal[i * 3 + 1] << 2);
        const auto b = static_cast<std::uint8_t>(pal[i * 3 + 2] << 2);
        c16[i] = static_cast<std::uint16_t>(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
    }
    for (auto& fr : f.frames) {
        if (fr.empty() || fr.bpp != 8) continue;
        std::vector<std::uint8_t> px(fr.pixels.size() * 2);
        for (std::size_t i = 0; i < fr.pixels.size(); ++i) {
            px[i * 2] = static_cast<std::uint8_t>(c16[fr.pixels[i]] & 0xff);
            px[i * 2 + 1] = static_cast<std::uint8_t>(c16[fr.pixels[i]] >> 8);
        }
        fr.pixels = std::move(px);
        fr.bpp = 16;
        fr.palette = -1;
    }
    f.palettes.clear();
    return f;
}

void writeLuaReadme(const std::string& outDir) {
    const std::string readme =
        "# OpenD2K Editable Lua Game Data\n\n"
        "Files in this folder override Dune 2000's binary game archives automatically on startup.\n"
        "Delete any file or subfolder to fall back seamlessly to the original binary data, or run\n"
        "`d2k --no-lua` to test with all Lua/PNG/WAV overrides bypassed.\n\n"
        "## Folder Layout\n\n"
        "- `rules/` — Global game variables (`vars.lua`), warhead/armour matrix (`armour.lua`),\n"
        "  terrain speeds (`speed.lua`), house colours (`colours.lua`), skirmish spawns (`techpos.lua`),\n"
        "  tile passability (`tileatr/*.lua`), and all units, buildings, weapons, explosions, and\n"
        "  tech-tree prerequisites (`templates.lua`, `units.lua`, `buildings.lua`, `weapons.lua`).\n"
        "- `missions/` — Campaign & custom missions (`<STEM>.mis.lua`), unifying `.MIS` + `.ini`\n"
        "  settings, AI parameters, classic/extended events, and optional live Lua event hooks\n"
        "  (`on_start`, `on_tick`, `on_unit_destroyed`, `on_building_destroyed`, `on_tile_entered`).\n"
        "- `maps/` — Editable terrain & object placement grids (`<STEM>.map.lua`) and `multiplayer.lua`.\n"
        "- `ui/` — Localization string tables (`text.lua`), sound sample mappings (`samples.lua`),\n"
        "  menu colour & layout scripts (`colours.lua`, `menus.lua`, `pages/*.lua`), and `campaign.lua`.\n"
        "- `media/` — Unpacked lossless 8-bit indexed PNG sprites (`sprites/`), 40x20 RGBA tileset\n"
        "  atlases (`tilesets/`), `ui/uibb.png`, and 16-bit PCM `.wav` audio (`audio/`).\n\n"
        "See `docs/lua-modding.md` in the OpenD2K repository for the full modding & scripting guide.\n";
    fs::create_directories(outDir);
    std::ofstream out(fs::path(outDir) / "README.md", std::ios::binary | std::ios::trunc);
    out.write(readme.data(), static_cast<std::streamsize>(readme.size()));
}

}  // namespace

LuaExportResult exportGameDataToLua(const std::string& dataDir, const std::string& outLuaDir, bool rulesOnly,
                                    const LuaExportProgressFn& progress) {
    LuaExportResult res;
    const Uint64 t0 = SDL_GetTicksNS();
    if (dataDir.empty()) {
        res.error = "No game data folder configured";
        return res;
    }
    const fs::path outRoot = outLuaDir.empty() ? (fs::path(dataDir) / "lua") : fs::path(outLuaDir);
    res.outDir = outRoot.string();

    try {
        using formats::findFileNoCase;
        const std::string binDir = findFileNoCase(dataDir, "bin");
        const std::string uiDir = findFileNoCase(dataDir, "UI_DATA");
        const std::string mapsDir = findFileNoCase(dataDir, "maps");
        const std::string misDir = findFileNoCase(dataDir, "Missions");
        const std::string musicDir = findFileNoCase(dataDir, "Music");

        // Gather dynamic file lists up front so progress reporting has an accurate total.
        std::vector<fs::path> tileAtrBins;
        std::error_code ec;
        if (!binDir.empty()) {
            for (const auto& e : fs::directory_iterator(binDir, ec)) {
                const std::string n = lowerStr(e.path().filename().string());
                if (n.rfind("tileatr", 0) == 0 && e.path().extension().string().size() == 4 &&
                    lowerStr(e.path().extension().string()) == ".bin") {
                    tileAtrBins.push_back(e.path());
                }
            }
            std::sort(tileAtrBins.begin(), tileAtrBins.end());
        }

        std::vector<fs::path> uilFiles;
        std::vector<fs::path> textUibFiles;
        if (!uiDir.empty()) {
            for (const auto& e : fs::directory_iterator(uiDir, ec)) {
                const std::string ext = lowerStr(e.path().extension().string());
                const std::string stem = lowerStr(e.path().stem().string());
                if (ext == ".uil") uilFiles.push_back(e.path());
                else if (ext == ".uib" && stem.rfind("text", 0) == 0) textUibFiles.push_back(e.path());
            }
            std::sort(uilFiles.begin(), uilFiles.end());
            std::sort(textUibFiles.begin(), textUibFiles.end());
        }

        // Collect unique .MAP files (maps/ first, then Missions/).
        std::map<std::string, fs::path> mapByLowerStem;
        for (const std::string& d : {mapsDir, misDir}) {
            if (d.empty()) continue;
            for (const auto& e : fs::directory_iterator(d, ec)) {
                if (lowerStr(e.path().extension().string()) != ".map") continue;
                const std::string ls = lowerStr(e.path().stem().string());
                mapByLowerStem.try_emplace(ls, e.path());
            }
        }

        // Collect .MIS files + matching .ini files.
        struct MisJob {
            std::string outStem;
            fs::path misPath;
            fs::path iniPath;
        };
        std::map<std::string, MisJob> misJobs;
        std::map<std::string, fs::path> iniByLowerStem;
        if (!misDir.empty()) {
            for (const auto& e : fs::directory_iterator(misDir, ec)) {
                if (lowerStr(e.path().extension().string()) == ".ini")
                    iniByLowerStem[lowerStr(e.path().stem().string())] = e.path();
            }
        }
        // Prefer Missions/<STEM>.MIS (e.g. 1.06p patched missions), then maps/_<STEM>.MIS.
        for (const std::string& d : {misDir, mapsDir}) {
            if (d.empty()) continue;
            for (const auto& e : fs::directory_iterator(d, ec)) {
                if (lowerStr(e.path().extension().string()) != ".mis") continue;
                std::string stem = e.path().stem().string();
                std::string cleanStem = stem;
                if (!stem.empty() && stem[0] == '_' && upperStr(stem) != "_SPAWN") {
                    const std::string stripped = stem.substr(1);
                    if (mapByLowerStem.count(lowerStr(stripped)) || iniByLowerStem.count(lowerStr(stripped)))
                        cleanStem = stripped;
                }
                const std::string key = lowerStr(cleanStem);
                if (misJobs.count(key)) continue;
                MisJob job;
                job.outStem = upperStr(cleanStem);
                job.misPath = e.path();
                if (auto it = iniByLowerStem.find(key); it != iniByLowerStem.end()) job.iniPath = it->second;
                misJobs.emplace(key, std::move(job));
            }
        }

        // Collect media files when !rulesOnly.
        std::vector<fs::path> tilesetFiles;
        std::vector<fs::path> uiR16Files;
        std::vector<fs::path> sfxAudFiles;
        std::vector<fs::path> musicAudFiles;
        std::vector<std::pair<fs::path, std::string>> uiGfxFiles;  // (srcPath, outRelWithoutExt)
        std::string soundRsPath;
        const std::string uiGfxDir = findFileNoCase(dataDir, "UI_GFX");
        if (!rulesOnly) {
            for (const auto& e : fs::directory_iterator(dataDir, ec)) {
                const std::string fn = lowerStr(e.path().filename().string());
                const std::string ext = lowerStr(e.path().extension().string());
                if (fn.rfind("blox", 0) == 0 && (ext == ".r16" || fn == "bloxxmas.r8")) {
                    if (fn == "bloxxmas.r16" && !findFileNoCase(dataDir, "BLOXXMAS.R8").empty()) continue;
                    tilesetFiles.push_back(e.path());
                } else if (fn.rfind("ui_", 0) == 0 && ext == ".r16") {
                    uiR16Files.push_back(e.path());
                }
            }
            std::sort(tilesetFiles.begin(), tilesetFiles.end());
            std::sort(uiR16Files.begin(), uiR16Files.end());

            if (!uiGfxDir.empty()) {
                for (const auto& e : fs::recursive_directory_iterator(uiGfxDir, ec)) {
                    if (!e.is_regular_file(ec)) continue;
                    const std::string ext = lowerStr(e.path().extension().string());
                    if (ext != ".tga" && ext != ".bmp") continue;
                    const fs::path rel = fs::relative(e.path(), uiGfxDir, ec);
                    if (ec) continue;
                    fs::path relNoExt = rel;
                    relNoExt.replace_extension(".png");
                    uiGfxFiles.emplace_back(e.path(), relNoExt.generic_string());
                }
                std::sort(uiGfxFiles.begin(), uiGfxFiles.end(),
                          [](const auto& a, const auto& b) { return a.second < b.second; });
            }

            for (const char* sfxSub : {"GAMESFX", "GAMESFXEng"}) {
                const std::string d = findFileNoCase(dataDir, sfxSub);
                if (d.empty()) continue;
                if (soundRsPath.empty()) soundRsPath = findFileNoCase(d, "SOUND.RS");
                for (const auto& e : fs::directory_iterator(d, ec)) {
                    if (lowerStr(e.path().extension().string()) == ".aud") sfxAudFiles.push_back(e.path());
                }
            }
            std::sort(sfxAudFiles.begin(), sfxAudFiles.end());

            if (!musicDir.empty()) {
                for (const auto& e : fs::directory_iterator(musicDir, ec)) {
                    if (lowerStr(e.path().extension().string()) == ".aud") musicAudFiles.push_back(e.path());
                }
                std::sort(musicAudFiles.begin(), musicAudFiles.end());
            }
        }

        std::size_t totalSteps = 10 + tileAtrBins.size() + 4 + textUibFiles.size() + uilFiles.size() + 1 +
                                 mapByLowerStem.size() + misJobs.size();
        if (!rulesOnly) {
            totalSteps += 5 + uiR16Files.size() + tilesetFiles.size() + uiGfxFiles.size() +
                          (soundRsPath.empty() ? 0 : 1) + sfxAudFiles.size() + musicAudFiles.size();
        }
        std::size_t doneSteps = 0;
        auto step = [&](const std::string& label) -> bool {
            if (progress && !progress({doneSteps, totalSteps, label})) {
                res.cancelled = true;
                return false;
            }
            ++doneSteps;
            return true;
        };

        fs::create_directories(outRoot);
        writeLuaReadme(outRoot.string());
        ++res.filesWritten;

        // 1. Rules & Templates
        const fs::path rulesOut = outRoot / "rules";
        fs::create_directories(rulesOut);

        formats::ArmourTable armour{};
        formats::SpeedTable speed{};
        formats::HouseColours colours{};
        formats::Templates templates{};
        formats::TileData tileData{};
        bool haveArmour = false, haveSpeed = false, haveColours = false, haveTemplates = false, haveTileData = false;

        if (!step("rules/vars.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "VARS.BIN"); !p.empty()) {
            formats::exportVarsToLua(formats::loadVars(p), (rulesOut / "vars.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/armour.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "ARMOUR.BIN"); !p.empty()) {
            armour = formats::loadArmour(p);
            haveArmour = true;
            formats::exportArmourToLua(armour, (rulesOut / "armour.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/speed.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "SPEED.BIN"); !p.empty()) {
            speed = formats::loadSpeed(p);
            haveSpeed = true;
            formats::exportSpeedToLua(speed, (rulesOut / "speed.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/colours.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "COLOURS.BIN"); !p.empty()) {
            colours = formats::loadColours(p);
            haveColours = true;
            formats::exportColoursToLua(colours, (rulesOut / "colours.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/techpos.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "TECHPOS.BIN"); !p.empty()) {
            formats::exportTechPosToLua(formats::loadTechPos(p), (rulesOut / "techpos.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/builexp.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "BUILEXP.BIN"); !p.empty()) {
            formats::exportByteTableToLua(formats::readFile(p),
                                          "BUILEXP.BIN: building damage smoke points (100 x 33 bytes)", 33,
                                          (rulesOut / "builexp.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/circles.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "CIRCLES.BIN"); !p.empty()) {
            formats::exportByteTableToLua(formats::readFile(p), "CIRCLES.BIN: shroud reveal masks for radii 0..7", 17,
                                          (rulesOut / "circles.lua").string());
            ++res.filesWritten;
        }

        if (!step("rules/templates.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "Templates.bin"); !p.empty()) {
            templates = formats::loadTemplates(p);
            haveTemplates = true;
            formats::exportTemplatesToLuaDir(templates, haveArmour ? &armour : nullptr, haveSpeed ? &speed : nullptr,
                                             rulesOut.string());
            res.filesWritten += 8;  // common + templates + roles + art + weapons + explosions + buildings + units
        }

        if (!step("rules/tiledata.lua")) return res;
        if (const auto p = findFileNoCase(binDir, "TILEDATA.BIN"); !p.empty()) {
            tileData = formats::loadTileData(p);
            haveTileData = true;
            formats::exportTileDataToLua(tileData, haveTemplates ? &templates : nullptr,
                                         (rulesOut / "tiledata.lua").string());
            ++res.filesWritten;
        }

        for (const auto& p : tileAtrBins) {
            const std::string outRel = "rules/tileatr/" + lowerStr(p.stem().string()) + ".lua";
            if (!step(outRel)) return res;
            formats::exportTileAtrToLua(formats::loadTileAtr(p.string()), (outRoot / outRel).string());
            ++res.filesWritten;
        }

        // 2. UI, Localization & Campaign
        const fs::path uiOut = outRoot / "ui";
        fs::create_directories(uiOut / "pages");

        for (const auto& p : textUibFiles) {
            const std::string stem = lowerStr(p.stem().string());
            const std::string outRel = "ui/" + stem + ".lua";
            if (!step(outRel)) return res;
            formats::exportUibToLua(formats::loadUib(p.string()), p.filename().string() + " localization string table",
                                    (outRoot / outRel).string());
            ++res.filesWritten;
        }

        if (!step("ui/samples.lua")) return res;
        if (const auto p = findFileNoCase(uiDir, "samples.uib"); !p.empty()) {
            formats::exportUibToLua(formats::loadUib(p), "samples.uib sound sample ID -> filename table",
                                    (uiOut / "samples.lua").string());
            ++res.filesWritten;
        }

        if (!step("ui/menus.lua")) return res;
        if (const auto p = findFileNoCase(uiDir, "menus.uib"); !p.empty()) {
            formats::exportMenusMapToLua(formats::parseMenus(formats::readFile(p)), (uiOut / "menus.lua").string());
            ++res.filesWritten;
        }

        if (!step("ui/colours.lua")) return res;
        if (const auto p = findFileNoCase(uiDir, "colours.uib"); !p.empty()) {
            formats::exportUiColoursToLua(formats::parseUiColours(formats::readFile(p)),
                                          (uiOut / "colours.lua").string());
            ++res.filesWritten;
        }

        if (!step("ui/campaign.lua")) return res;
        if (const auto p = findFileNoCase(uiDir, "campaign.uib"); !p.empty()) {
            formats::exportCampaignToLua(game::CampaignTable::parse(formats::readFile(p)),
                                         (uiOut / "campaign.lua").string());
            ++res.filesWritten;
        }

        for (const auto& p : uilFiles) {
            const std::string outRel = "ui/pages/" + lowerStr(p.stem().string()) + ".lua";
            if (!step(outRel)) return res;
            formats::exportUilToLua(formats::loadUil(p.string()), (outRoot / outRel).string());
            ++res.filesWritten;
        }

        // 3. Maps & Missions
        const fs::path mapsOut = outRoot / "maps";
        const fs::path misOut = outRoot / "missions";
        fs::create_directories(mapsOut);
        fs::create_directories(misOut);

        if (!step("maps/multiplayer.lua")) return res;
        if (const auto p = findFileNoCase(mapsDir, "MultiplayerMaps.ini"); !p.empty()) {
            formats::exportMultiplayerMapsToLua(readOrderedMultiplayerMaps(p), (mapsOut / "multiplayer.lua").string());
            ++res.filesWritten;
        }

        for (const auto& [lstem, p] : mapByLowerStem) {
            const std::string outRel = "maps/" + upperStr(p.stem().string()) + ".map.lua";
            if (!step(outRel)) return res;
            formats::exportMapToLua(formats::loadMap(p.string()), haveTileData ? &tileData : nullptr,
                                    haveTemplates ? &templates : nullptr, (outRoot / outRel).string());
            ++res.filesWritten;
        }

        for (const auto& [lstem, job] : misJobs) {
            const std::string outRel = "missions/" + job.outStem + ".mis.lua";
            if (!step(outRel)) return res;
            const formats::MisFile mis = formats::loadMis(job.misPath.string());
            formats::MissionIni ini;
            if (!job.iniPath.empty()) ini = formats::loadMissionIni(job.iniPath.string());
            formats::exportMissionToLua(mis, ini.present ? &ini : nullptr, (outRoot / outRel).string());
            ++res.filesWritten;
        }

        // 4. Media Archives (PNG sprites/tilesets & WAV audio)
        if (!rulesOnly) {
            if (!step("media/sprites/data/")) return res;
            if (const auto p = findFileNoCase(dataDir, "DATA.R16"); !p.empty()) {
                const auto r16 = formats::loadR16(p);
                formats::exportR16ToLuaDir(r16, (outRoot / "media/sprites/data").string(),
                                           haveColours ? &colours : nullptr);
                ++res.filesWritten;
            }

            if (!step("media/sprites/mouse/")) return res;
            if (const auto p = findFileNoCase(dataDir, "MOUSE.R16"); !p.empty()) {
                formats::exportR16ToLuaDir(formats::loadR16(p), (outRoot / "media/sprites/mouse").string(), nullptr);
                ++res.filesWritten;
            }

            for (const auto& p : uiR16Files) {
                const std::string sub = "media/sprites/" + lowerStr(p.stem().string());
                if (!step(sub + "/")) return res;
                formats::exportR16ToLuaDir(formats::loadR16(p.string(), formats::R16Layout::Ui),
                                           (outRoot / sub).string(), nullptr);
                ++res.filesWritten;
            }

            for (const auto& p : tilesetFiles) {
                const std::string stem = lowerStr(p.stem().string());
                const std::string sub = "media/tilesets/" + stem;
                if (!step(sub + "/")) return res;
                formats::R16File tiles;
                if (lowerStr(p.filename().string()) == "bloxxmas.r8") {
                    const std::string pal = findFileNoCase(binDir, "PALETTE.BIN");
                    tiles = pal.empty() ? formats::loadR16(p.string()) : convertXmasR8(p.string(), pal);
                } else {
                    tiles = formats::loadR16(p.string());
                }
                formats::exportTilesetToLuaDir(tiles, (outRoot / sub).string());
                ++res.filesWritten;
            }

            if (!step("media/ui/uibb.png")) return res;
            if (const auto p = findFileNoCase(dataDir, "UIBB.R16"); !p.empty()) {
                const auto raw = formats::readFile(p);
                if (raw.size() >= 640u * 400u * 2u) {
                    formats::exportUibbToPng(raw, 640, 400, (outRoot / "media/ui/uibb.png").string());
                    ++res.filesWritten;
                }
            }

            if (!step("media/fonts/font/")) return res;
            if (const auto fnt = findFileNoCase(dataDir, "FONT.FNT"); !fnt.empty()) {
                const std::string fbin = findFileNoCase(binDir, "FONT.BIN");
                formats::exportFontToLuaDir(formats::loadFont(fnt, fbin), nullptr,
                                            (outRoot / "media/fonts/font").string());
                ++res.filesWritten;
            }

            if (!step("media/fonts/fontcol/")) return res;
            if (const auto fnt = findFileNoCase(dataDir, "FONTCOL.FNT"); !fnt.empty()) {
                const std::string fbin = findFileNoCase(binDir, "FONT.BIN");
                const std::string fpl = findFileNoCase(dataDir, "FONTCOL.FPL");
                formats::FontPalette pal{};
                const bool havePal = !fpl.empty();
                if (havePal) pal = formats::loadFontPalette(fpl);
                formats::exportFontToLuaDir(formats::loadFont(fnt, fbin), havePal ? &pal : nullptr,
                                            (outRoot / "media/fonts/fontcol").string());
                ++res.filesWritten;
            }

            for (const auto& [srcPath, relPng] : uiGfxFiles) {
                const std::string outRel = "media/ui_gfx/" + relPng;
                if (!step(outRel)) return res;
                const std::string ext = lowerStr(srcPath.extension().string());
                const fs::path dst = outRoot / outRel;
                fs::create_directories(dst.parent_path());
                if (ext == ".tga") {
                    const auto img = formats::loadTga(srcPath.string());
                    formats::writeRgbaPng(dst.string(), img.width, img.height, img.pixels);
                    ++res.filesWritten;
                } else if (SDL_Surface* s = SDL_LoadBMP(srcPath.string().c_str())) {
                    if (SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ABGR8888)) {
                        std::vector<formats::Rgba> px(static_cast<std::size_t>(rgba->w) * rgba->h);
                        for (int row = 0; row < rgba->h; ++row) {
                            std::memcpy(px.data() + static_cast<std::size_t>(row) * rgba->w,
                                        static_cast<const std::uint8_t*>(rgba->pixels) + row * rgba->pitch,
                                        static_cast<std::size_t>(rgba->w) * 4);
                        }
                        formats::writeRgbaPng(dst.string(), rgba->w, rgba->h, px);
                        ++res.filesWritten;
                        SDL_DestroySurface(rgba);
                    }
                    SDL_DestroySurface(s);
                }
            }

            if (!soundRsPath.empty()) {
                if (!step("media/audio/sound_rs/")) return res;
                const auto rs = formats::SoundArchive::load(soundRsPath);
                const fs::path rsOut = outRoot / "media/audio/sound_rs";
                fs::create_directories(rsOut);
                std::ostringstream man;
                man << "-- SOUND.RS unpacked audio manifest\nreturn {\n";
                for (const auto& [name, wavBytes] : rs.rawEntries()) {
                    const fs::path wavPath = rsOut / name;
                    std::ofstream wf(wavPath, std::ios::binary | std::ios::trunc);
                    wf.write(reinterpret_cast<const char*>(wavBytes.data()),
                             static_cast<std::streamsize>(wavBytes.size()));
                    man << "  " << formats::luaQuote(name) << ",\n";
                    ++res.filesWritten;
                }
                man << "}\n";
                const std::string manStr = man.str();
                std::ofstream mf(rsOut / "manifest.lua", std::ios::binary | std::ios::trunc);
                mf.write(manStr.data(), static_cast<std::streamsize>(manStr.size()));
                ++res.filesWritten;
            }

            if (!sfxAudFiles.empty()) {
                const fs::path sfxOut = outRoot / "media/audio/gamesfx";
                fs::create_directories(sfxOut);
                std::set<std::string> seenSfx;
                for (const auto& p : sfxAudFiles) {
                    const std::string stemLow = lowerStr(p.stem().string());
                    if (!seenSfx.insert(stemLow).second) continue;
                    const std::string outRel = "media/audio/gamesfx/" + p.stem().string() + ".wav";
                    if (!step(outRel)) return res;
                    formats::writeWav16((outRoot / outRel).string(), formats::loadAud(p.string()));
                    ++res.filesWritten;
                }
            }

            if (!musicAudFiles.empty()) {
                const fs::path musOut = outRoot / "media/audio/music";
                fs::create_directories(musOut);
                for (const auto& p : musicAudFiles) {
                    const std::string outRel = "media/audio/music/" + p.stem().string() + ".wav";
                    if (!step(outRel)) return res;
                    formats::writeWav16((outRoot / outRel).string(), formats::loadAud(p.string()));
                    ++res.filesWritten;
                }
            }
        }

        if (progress) progress({totalSteps, totalSteps, "Done"});
        res.ok = true;
        res.seconds = double(SDL_GetTicksNS() - t0) / 1e9;
    } catch (const std::exception& e) {
        res.error = e.what();
        res.ok = false;
    }
    return res;
}

// ---------------------------------------------------------------------------
// Background LuaExportTask

LuaExportTask::LuaExportTask(std::string dataDir, std::string outLuaDir, bool rulesOnly)
    : rulesOnly_(rulesOnly) {
    thread_ = std::thread([this, dataDir = std::move(dataDir), outLuaDir = std::move(outLuaDir), rulesOnly] {
        result_ = exportGameDataToLua(dataDir, outLuaDir, rulesOnly, [this](const LuaExportProgress& p) {
            if (cancel_) return false;
            done_ = p.done;
            total_ = p.total;
            fraction_ = p.total > 0 ? float(p.done) / float(p.total) : 0.0f;
            {
                std::lock_guard lock(mutex_);
                current_ = p.current;
            }
            return !cancel_;
        });
        finished_ = true;
    });
}

LuaExportTask::~LuaExportTask() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
}

std::string LuaExportTask::currentFile() const {
    std::lock_guard lock(mutex_);
    return current_;
}

}  // namespace d2k::platform
