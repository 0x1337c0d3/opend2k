#pragma once
// Lossless 8-bit indexed PNG / 32-bit RGBA PNG + 16-bit PCM WAV codecs, plus Lua-manifest
// exporters and loaders for .R16 sprite archives, BLOX*.R16 tilesets, UIBB.R16 backdrops,
// and .AUD / SOUND.RS audio.

#include "formats/aud.hpp"
#include "formats/bintables.hpp"
#include "formats/font.hpp"
#include "formats/r16.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace d2k::formats {

struct DecodedPng {
    int width = 0;
    int height = 0;
    bool indexed = false;             // true when 8-bit color_type=3 PNG
    std::vector<std::uint8_t> indices; // width * height when indexed
    Palette palette{};                // 256 RGBA entries when indexed
    std::vector<Rgba> rgba;           // width * height when !indexed (or decoded RGBA)
};

// Encode/decode 8-bit indexed PNG (PLTE + tRNS for index 0) and 32-bit RGBA8 PNG.
std::vector<std::uint8_t> encodeIndexedPng(int width, int height, std::span<const std::uint8_t> indices,
                                           const Palette& palette, bool indexZeroTransparent = true);
std::vector<std::uint8_t> encodeRgbaPng(int width, int height, std::span<const Rgba> rgba);
DecodedPng decodePng(std::span<const std::uint8_t> pngBytes);

void writeIndexedPng(const std::string& path, int width, int height, std::span<const std::uint8_t> indices,
                     const Palette& palette, bool indexZeroTransparent = true);
void writeRgbaPng(const std::string& path, int width, int height, std::span<const Rgba> rgba);
DecodedPng loadPng(const std::string& path);

// Encode/write 16-bit little-endian PCM RIFF/WAVE from AudClip (decoded via soundrs.hpp parseWav).
std::vector<std::uint8_t> encodeWav16(const AudClip& clip);
void writeWav16(const std::string& path, const AudClip& clip);
AudClip loadWav(const std::string& path);

// Pack RGBA8 back to RGB555 (matching rgb555ToRgba's 5-bit channels).
std::uint16_t rgbaToRgb555(Rgba c, bool zeroIsTransparent = false);

// Sprites (.R16 -> folder of indexed/RGBA PNGs + manifest.lua, and back to R16File).
// `previewHouseColours` tints indices 240..255 in the exported PNG PLTE so sprites preview
// nicely in image editors while keeping exact 0..255 indices and original palettes in manifest.lua.
void exportR16ToLuaDir(const R16File& file, const std::string& outDir, const HouseColours* previewHouseColours = nullptr);
R16File loadR16FromLuaDir(const std::string& dir);

// Tilesets (BLOX*.R16 -> 40x20 atlas.png + manifest.lua, with optional per-tile <id>.png overrides).
void exportTilesetToLuaDir(const R16File& tiles, const std::string& outDir);
R16File loadTilesetFromLuaDir(const std::string& dir);

// Raw RGB555 backdrop (UIBB.R16 640x400 -> PNG and back to raw RGB555 byte buffer).
void exportUibbToPng(std::span<const std::uint8_t> uibbBytes, int width, int height, const std::string& pngPath);
std::vector<std::uint8_t> loadUibbFromPng(const std::string& pngPath);

// Bitmap fonts (FONT*.FNT / FONTCOL*.FNT + FONT*.BIN + FONTCOL.FPL -> indexed PNG glyphs + manifest.lua).
void exportFontToLuaDir(const Font& font, const FontPalette* palette, const std::string& outDir);
Font loadFontFromLuaDir(const std::string& dir, FontPalette* outPalette = nullptr);

}  // namespace d2k::formats
