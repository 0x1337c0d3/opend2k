#include "formats/png_wav_io.hpp"

#include "formats/io.hpp"
#include "formats/lua_vm.hpp"
#include "formats/soundrs.hpp"

#include "lua.hpp"

#ifdef D2K_HAVE_ZLIB
#include <zlib.h>
#else
#error "png_wav_io requires zlib (ZLIB::ZLIB)"
#endif

// stb_image is compiled in src/render/image.cpp on frontend builds, so we only use our own
// zlib-based PNG decoder here in d2k_core (keeps d2k_core self-contained for formats_test/game_test
// and handles indexed 8-bit, RGB8, RGBA8, grayscale8, and all 5 PNG scanline filters!).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace d2k::formats {

namespace fs = std::filesystem;

namespace {

constexpr std::uint8_t kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

void putBe32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xff));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<std::uint8_t>(v & 0xff));
}

std::uint32_t readBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

void writePngChunk(std::vector<std::uint8_t>& out, const char type[4], std::span<const std::uint8_t> data) {
    putBe32(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t crcStart = out.size();
    out.insert(out.end(), reinterpret_cast<const std::uint8_t*>(type), reinterpret_cast<const std::uint8_t*>(type) + 4);
    out.insert(out.end(), data.begin(), data.end());
    const uLong crc = crc32(crc32(0L, Z_NULL, 0), out.data() + crcStart, static_cast<uInt>(4 + data.size()));
    putBe32(out, static_cast<std::uint32_t>(crc));
}

std::vector<std::uint8_t> zlibCompress(std::span<const std::uint8_t> raw) {
    uLongf bound = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> out(bound);
    if (compress2(out.data(), &bound, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK)
        throw std::runtime_error("PNG: zlib compress2 failed");
    out.resize(bound);
    return out;
}

std::vector<std::uint8_t> zlibDecompress(std::span<const std::uint8_t> comp, std::size_t expectedSize) {
    std::vector<std::uint8_t> out(std::max<std::size_t>(expectedSize, 64));
    z_stream strm{};
    strm.next_in = const_cast<Bytef*>(comp.data());
    strm.avail_in = static_cast<uInt>(comp.size());
    if (inflateInit(&strm) != Z_OK) throw std::runtime_error("PNG: inflateInit failed");
    std::size_t written = 0;
    for (;;) {
        if (written == out.size()) out.resize(out.size() * 2);
        strm.next_out = out.data() + written;
        strm.avail_out = static_cast<uInt>(std::min<std::size_t>(out.size() - written, 1u << 28));
        const int rc = inflate(&strm, Z_NO_FLUSH);
        written = out.size() - strm.avail_out;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) {
            inflateEnd(&strm);
            throw std::runtime_error("PNG: inflate failed");
        }
        if (strm.avail_in == 0 && strm.avail_out != 0) break;
    }
    inflateEnd(&strm);
    out.resize(written);
    return out;
}

std::uint8_t paethPredictor(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<std::uint8_t>(a);
    if (pb <= pc) return static_cast<std::uint8_t>(b);
    return static_cast<std::uint8_t>(c);
}

void writeBytesToFile(const std::string& path, std::span<const std::uint8_t> bytes) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + path);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("write failed: " + path);
}

std::string hexRgba(Rgba c) {
    char buf[16];
    const unsigned r = c & 0xffu, g = (c >> 8) & 0xffu, b = (c >> 16) & 0xffu, a = (c >> 24) & 0xffu;
    if (a == 0xffu) std::snprintf(buf, sizeof buf, "#%02X%02X%02X", r, g, b);
    else std::snprintf(buf, sizeof buf, "#%02X%02X%02X%02X", r, g, b, a);
    return buf;
}

Rgba parseHexRgba(std::string_view s) {
    if (!s.empty() && s[0] == '#') s.remove_prefix(1);
    auto hex = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') return unsigned(c - '0');
        if (c >= 'a' && c <= 'f') return unsigned(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return unsigned(c - 'A' + 10);
        return 0;
    };
    if (s.size() == 6) {
        const unsigned r = (hex(s[0]) << 4) | hex(s[1]);
        const unsigned g = (hex(s[2]) << 4) | hex(s[3]);
        const unsigned b = (hex(s[4]) << 4) | hex(s[5]);
        return 0xFF000000u | (b << 16) | (g << 8) | r;
    }
    if (s.size() == 8) {
        const unsigned r = (hex(s[0]) << 4) | hex(s[1]);
        const unsigned g = (hex(s[2]) << 4) | hex(s[3]);
        const unsigned b = (hex(s[4]) << 4) | hex(s[5]);
        const unsigned a = (hex(s[6]) << 4) | hex(s[7]);
        return (a << 24) | (b << 16) | (g << 8) | r;
    }
    return 0xFF000000u;
}

}  // namespace

std::uint16_t rgbaToRgb555(Rgba c, bool zeroIsTransparent) {
    const unsigned a = (c >> 24) & 0xffu;
    if (zeroIsTransparent && a < 128) return 0;
    const unsigned r5 = (c & 0xffu) >> 3;
    const unsigned g5 = ((c >> 8) & 0xffu) >> 3;
    const unsigned b5 = ((c >> 16) & 0xffu) >> 3;
    std::uint16_t v = static_cast<std::uint16_t>((r5 << 10) | (g5 << 5) | b5);
    if (zeroIsTransparent && v == 0) v = 0x8000u;  // preserve opaque black when 0 means transparent
    return v;
}

std::vector<std::uint8_t> encodeIndexedPng(int width, int height, std::span<const std::uint8_t> indices,
                                           const Palette& palette, bool indexZeroTransparent) {
    if (width <= 0 || height <= 0 || indices.size() != static_cast<std::size_t>(width) * height)
        throw std::runtime_error("PNG: invalid indexed image dimensions");
    std::vector<std::uint8_t> out(std::begin(kPngSig), std::end(kPngSig));

    std::vector<std::uint8_t> ihdr;
    putBe32(ihdr, static_cast<std::uint32_t>(width));
    putBe32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8);  // bit depth 8
    ihdr.push_back(3);  // color_type 3 = indexed
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    writePngChunk(out, "IHDR", ihdr);

    std::vector<std::uint8_t> plte(256 * 3);
    for (int i = 0; i < 256; ++i) {
        const Rgba c = palette[i];
        plte[i * 3 + 0] = static_cast<std::uint8_t>(c & 0xffu);
        plte[i * 3 + 1] = static_cast<std::uint8_t>((c >> 8) & 0xffu);
        plte[i * 3 + 2] = static_cast<std::uint8_t>((c >> 16) & 0xffu);
    }
    writePngChunk(out, "PLTE", plte);

    if (indexZeroTransparent) {
        const std::uint8_t trns[1] = {0};
        writePngChunk(out, "tRNS", trns);
    }

    std::vector<std::uint8_t> raw(static_cast<std::size_t>(height) * (static_cast<std::size_t>(width) + 1));
    for (int y = 0; y < height; ++y) {
        const std::size_t rowOff = static_cast<std::size_t>(y) * (width + 1);
        raw[rowOff] = 0;  // filter None (best for small indexed sprites)
        std::memcpy(&raw[rowOff + 1], &indices[static_cast<std::size_t>(y) * width], static_cast<std::size_t>(width));
    }
    const auto idat = zlibCompress(raw);
    writePngChunk(out, "IDAT", idat);
    writePngChunk(out, "IEND", {});
    return out;
}

std::vector<std::uint8_t> encodeRgbaPng(int width, int height, std::span<const Rgba> rgba) {
    if (width <= 0 || height <= 0 || rgba.size() != static_cast<std::size_t>(width) * height)
        throw std::runtime_error("PNG: invalid RGBA image dimensions");
    std::vector<std::uint8_t> out(std::begin(kPngSig), std::end(kPngSig));

    std::vector<std::uint8_t> ihdr;
    putBe32(ihdr, static_cast<std::uint32_t>(width));
    putBe32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8);  // bit depth 8
    ihdr.push_back(6);  // color_type 6 = RGBA
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    writePngChunk(out, "IHDR", ihdr);

    const std::size_t stride = static_cast<std::size_t>(width) * 4;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(height) * (stride + 1));
    for (int y = 0; y < height; ++y) {
        const std::size_t rowOff = static_cast<std::size_t>(y) * (stride + 1);
        raw[rowOff] = 1;  // Sub filter compresses 16bpp/RGBA tilesets very well
        const Rgba* src = &rgba[static_cast<std::size_t>(y) * width];
        std::uint8_t prev[4] = {0, 0, 0, 0};
        for (int x = 0; x < width; ++x) {
            const Rgba c = src[x];
            const std::uint8_t cur[4] = {
                static_cast<std::uint8_t>(c & 0xffu),
                static_cast<std::uint8_t>((c >> 8) & 0xffu),
                static_cast<std::uint8_t>((c >> 16) & 0xffu),
                static_cast<std::uint8_t>((c >> 24) & 0xffu),
            };
            for (int k = 0; k < 4; ++k) {
                raw[rowOff + 1 + x * 4 + k] = static_cast<std::uint8_t>(cur[k] - prev[k]);
                prev[k] = cur[k];
            }
        }
    }
    const auto idat = zlibCompress(raw);
    writePngChunk(out, "IDAT", idat);
    writePngChunk(out, "IEND", {});
    return out;
}

DecodedPng decodePng(std::span<const std::uint8_t> png) {
    if (png.size() < 8 || std::memcmp(png.data(), kPngSig, 8) != 0)
        throw std::runtime_error("PNG: bad signature");

    DecodedPng res;
    int bitDepth = 0, colorType = -1, interlace = 0;
    bool haveIhdr = false, havePlte = false;
    std::array<std::uint8_t, 256> alphaTable{};
    alphaTable.fill(255);
    for (auto& c : res.palette) c = 0xFF000000u;
    std::vector<std::uint8_t> idat;

    std::size_t pos = 8;
    while (pos + 12 <= png.size()) {
        const std::uint32_t len = readBe32(&png[pos]);
        const char* type = reinterpret_cast<const char*>(&png[pos + 4]);
        pos += 8;
        if (pos + len + 4 > png.size()) throw std::runtime_error("PNG: truncated chunk");
        const auto body = png.subspan(pos, len);
        pos += len + 4;  // skip CRC

        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (len < 13) throw std::runtime_error("PNG: short IHDR");
            res.width = static_cast<int>(readBe32(&body[0]));
            res.height = static_cast<int>(readBe32(&body[4]));
            bitDepth = body[8];
            colorType = body[9];
            interlace = body[12];
            haveIhdr = true;
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            const std::size_t n = std::min<std::size_t>(len / 3, 256);
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint32_t r = body[i * 3 + 0], g = body[i * 3 + 1], b = body[i * 3 + 2];
                res.palette[i] = (static_cast<std::uint32_t>(alphaTable[i]) << 24) | (b << 16) | (g << 8) | r;
            }
            havePlte = true;
        } else if (std::memcmp(type, "tRNS", 4) == 0 && colorType == 3) {
            const std::size_t n = std::min<std::size_t>(len, 256);
            for (std::size_t i = 0; i < n; ++i) {
                alphaTable[i] = body[i];
                res.palette[i] = (res.palette[i] & 0x00FFFFFFu) | (static_cast<std::uint32_t>(body[i]) << 24);
            }
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            idat.insert(idat.end(), body.begin(), body.end());
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            break;
        }
    }

    if (!haveIhdr || res.width <= 0 || res.height <= 0 || res.width > 32768 || res.height > 32768 ||
        static_cast<std::uint64_t>(res.width) * static_cast<std::uint64_t>(res.height) > 64'000'000ULL)
        throw std::runtime_error("PNG: invalid IHDR");
    if (bitDepth != 8 || interlace != 0)
        throw std::runtime_error("PNG: unsupported bit depth/interlace (save as 8-bit non-interlaced PNG)");

    int bpp = 0;
    switch (colorType) {
    case 0: bpp = 1; break;  // Grayscale
    case 2: bpp = 3; break;  // RGB
    case 3: bpp = 1; break;  // Indexed
    case 4: bpp = 2; break;  // Grayscale + Alpha
    case 6: bpp = 4; break;  // RGBA
    default: throw std::runtime_error("PNG: unsupported color type");
    }
    if (colorType == 3 && !havePlte) throw std::runtime_error("PNG: indexed image missing PLTE");

    const std::size_t stride = static_cast<std::size_t>(res.width) * bpp;
    const std::size_t expected = static_cast<std::size_t>(res.height) * (stride + 1);
    const auto raw = zlibDecompress(idat, expected);
    if (raw.size() < expected) throw std::runtime_error("PNG: truncated decompressed IDAT");

    std::vector<std::uint8_t> unfiltered(static_cast<std::size_t>(res.height) * stride);
    for (int y = 0; y < res.height; ++y) {
        const std::uint8_t filter = raw[static_cast<std::size_t>(y) * (stride + 1)];
        const std::uint8_t* src = &raw[static_cast<std::size_t>(y) * (stride + 1) + 1];
        std::uint8_t* dst = &unfiltered[static_cast<std::size_t>(y) * stride];
        const std::uint8_t* up = y > 0 ? &unfiltered[static_cast<std::size_t>(y - 1) * stride] : nullptr;
        for (std::size_t x = 0; x < stride; ++x) {
            const int a = x >= static_cast<std::size_t>(bpp) ? dst[x - bpp] : 0;
            const int b = up ? up[x] : 0;
            const int c = (up && x >= static_cast<std::size_t>(bpp)) ? up[x - bpp] : 0;
            switch (filter) {
            case 0: dst[x] = src[x]; break;
            case 1: dst[x] = static_cast<std::uint8_t>(src[x] + a); break;
            case 2: dst[x] = static_cast<std::uint8_t>(src[x] + b); break;
            case 3: dst[x] = static_cast<std::uint8_t>(src[x] + ((a + b) >> 1)); break;
            case 4: dst[x] = static_cast<std::uint8_t>(src[x] + paethPredictor(a, b, c)); break;
            default: throw std::runtime_error("PNG: invalid row filter");
            }
        }
    }

    const std::size_t nPix = static_cast<std::size_t>(res.width) * res.height;
    if (colorType == 3) {
        res.indexed = true;
        res.indices = std::move(unfiltered);
        res.rgba.resize(nPix);
        for (std::size_t i = 0; i < nPix; ++i) res.rgba[i] = res.palette[res.indices[i]];
    } else {
        res.indexed = false;
        res.rgba.resize(nPix);
        for (std::size_t i = 0; i < nPix; ++i) {
            std::uint32_t r = 0, g = 0, b = 0, a = 255;
            if (colorType == 6) {
                r = unfiltered[i * 4 + 0];
                g = unfiltered[i * 4 + 1];
                b = unfiltered[i * 4 + 2];
                a = unfiltered[i * 4 + 3];
            } else if (colorType == 2) {
                r = unfiltered[i * 3 + 0];
                g = unfiltered[i * 3 + 1];
                b = unfiltered[i * 3 + 2];
            } else if (colorType == 4) {
                r = g = b = unfiltered[i * 2 + 0];
                a = unfiltered[i * 2 + 1];
            } else {
                r = g = b = unfiltered[i];
            }
            res.rgba[i] = (a << 24) | (b << 16) | (g << 8) | r;
        }
    }
    return res;
}

void writeIndexedPng(const std::string& path, int width, int height, std::span<const std::uint8_t> indices,
                     const Palette& palette, bool indexZeroTransparent) {
    writeBytesToFile(path, encodeIndexedPng(width, height, indices, palette, indexZeroTransparent));
}

void writeRgbaPng(const std::string& path, int width, int height, std::span<const Rgba> rgba) {
    writeBytesToFile(path, encodeRgbaPng(width, height, rgba));
}

DecodedPng loadPng(const std::string& path) { return decodePng(readFile(path)); }

// ---- WAV 16-bit PCM ---------------------------------------------------------------------

std::vector<std::uint8_t> encodeWav16(const AudClip& clip) {
    const int channels = std::max(1, clip.channels);
    const int rate = clip.sampleRate > 0 ? clip.sampleRate : 22050;
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(clip.samples.size() * 2);
    const std::uint32_t riffSize = 36 + dataBytes;

    std::vector<std::uint8_t> out;
    out.reserve(44 + dataBytes);
    auto tag = [&](const char s[4]) { out.insert(out.end(), s, s + 4); };
    auto u16 = [&](std::uint16_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xff));
        out.push_back(static_cast<std::uint8_t>(v >> 8));
    };
    auto u32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xff));
    };

    tag("RIFF");
    u32(riffSize);
    tag("WAVE");
    tag("fmt ");
    u32(16);
    u16(1);  // PCM
    u16(static_cast<std::uint16_t>(channels));
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate * channels * 2));  // byte rate
    u16(static_cast<std::uint16_t>(channels * 2));         // block align
    u16(16);                                               // bits per sample
    tag("data");
    u32(dataBytes);
    for (std::int16_t s : clip.samples) u16(static_cast<std::uint16_t>(s));
    return out;
}

void writeWav16(const std::string& path, const AudClip& clip) { writeBytesToFile(path, encodeWav16(clip)); }

AudClip loadWav(const std::string& path) { return parseWav(readFile(path)); }

// ---- .R16 Sprites <-> Indexed/RGBA PNG + manifest.lua -----------------------------------

void exportR16ToLuaDir(const R16File& file, const std::string& outDir, const HouseColours* previewHouseColours) {
    fs::create_directories(fs::path(outDir) / "frames");
    std::ostringstream m;
    m << "-- Generated by OpenD2K (--export-lua). Edit sprite PNGs in frames/ or metadata below.\n";
    m << "-- 8bpp sprites keep palette indices 0 (transparent), 1 (shadow), and 240..255 (house colour).\n";
    m << "return {\n";
    m << "  frameCount = " << file.frames.size() << ",\n";
    m << "  palettes = {\n";
    for (std::size_t pi = 0; pi < file.palettes.size(); ++pi) {
        m << "    [" << (pi + 1) << "] = {";
        for (int c = 0; c < 256; ++c) {
            if (c % 16 == 0) m << "\n      ";
            m << luaQuote(hexRgba(file.palettes[pi][c])) << (c < 255 ? ", " : "");
        }
        m << "\n    },\n";
    }
    m << "  },\n";
    m << "  frames = {\n";

    Palette greyFallback{};
    for (int i = 0; i < 256; ++i) greyFallback[i] = 0xFF000000u | (static_cast<std::uint32_t>(i) * 0x010101u);

    for (std::size_t i = 0; i < file.frames.size(); ++i) {
        const R16Frame& f = file.frames[i];
        if (f.empty()) continue;
        char fname[32];
        std::snprintf(fname, sizeof fname, "frames/%04zu.png", i);
        const std::string pngPath = (fs::path(outDir) / fname).string();
        if (f.bpp == 8) {
            Palette pal = (f.palette >= 0 && static_cast<std::size_t>(f.palette) < file.palettes.size())
                              ? file.palettes[f.palette]
                              : greyFallback;
            if (previewHouseColours) {
                for (int k = 0; k < 16; ++k) pal[240 + k] = (*previewHouseColours)[0][k];  // Atreides preview ramp
            }
            writeIndexedPng(pngPath, f.width, f.height, f.pixels, pal, true);
        } else {
            const auto rgba = decodeFrame(file, f, true);
            writeRgbaPng(pngPath, f.width, f.height, rgba);
        }
        m << "    [" << i << "] = { file = " << luaQuote(fname) << ", type = " << int(f.type) << ", x = " << f.x
          << ", y = " << f.y << ", fw = " << f.frameWidth << ", fh = " << f.frameHeight << ", bpp = " << f.bpp
          << ", pal = " << (f.palette + 1) << " },\n";
    }
    m << "  },\n}\n";
    const std::string text = m.str();
    writeBytesToFile((fs::path(outDir) / "manifest.lua").string(),
                     std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

R16File loadR16FromLuaDir(const std::string& dir) {
    const std::string manifestPath = (fs::path(dir) / "manifest.lua").string();
    LuaVm vm({}, 50'000'000);
    vm.runFile(manifestPath, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(manifestPath + ": expected table");

    R16File out;
    lua_getfield(L, -1, "frameCount");
    const int frameCount = static_cast<int>(luaL_optinteger(L, -1, 0));
    lua_pop(L, 1);
    if (frameCount < 0 || frameCount > 100000) throw LuaError(manifestPath + ": invalid frameCount");
    out.frames.resize(static_cast<std::size_t>(frameCount));

    lua_getfield(L, -1, "palettes");
    if (lua_istable(L, -1)) {
        const lua_Integer nPal = static_cast<lua_Integer>(lua_rawlen(L, -1));
        out.palettes.resize(static_cast<std::size_t>(nPal));
        for (lua_Integer pi = 1; pi <= nPal; ++pi) {
            lua_rawgeti(L, -1, pi);
            if (lua_istable(L, -1)) {
                for (int c = 0; c < 256; ++c) {
                    lua_rawgeti(L, -1, c + 1);
                    if (const char* s = lua_tostring(L, -1))
                        out.palettes[static_cast<std::size_t>(pi - 1)][c] = parseHexRgba(s);
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    // Track whether a user edited non-house palette entries (indices 2..239) in an indexed PNG.
    std::vector<bool> palChecked(out.palettes.size(), false);

    lua_getfield(L, -1, "frames");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                const int idx = static_cast<int>(lua_tointeger(L, -2));
                if (idx >= 0) {
                    if (static_cast<std::size_t>(idx) >= out.frames.size())
                        out.frames.resize(static_cast<std::size_t>(idx) + 1);
                    auto intField = [&](const char* k, int def) {
                        lua_getfield(L, -1, k);
                        const int v = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : def;
                        lua_pop(L, 1);
                        return v;
                    };
                    lua_getfield(L, -1, "file");
                    const std::string relFile = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
                    lua_pop(L, 1);

                    R16Frame f;
                    f.type = static_cast<std::uint8_t>(intField("type", 1));
                    f.x = intField("x", 0);
                    f.y = intField("y", 0);
                    f.frameWidth = intField("fw", 0);
                    f.frameHeight = intField("fh", 0);
                    f.bpp = intField("bpp", 8);
                    f.palette = intField("pal", 0) - 1;

                    const DecodedPng img = loadPng((fs::path(dir) / relFile).string());
                    f.width = img.width;
                    f.height = img.height;
                    if (f.frameWidth == 0) f.frameWidth = f.width;
                    if (f.frameHeight == 0) f.frameHeight = f.height;

                    if (img.indexed && f.bpp == 8) {
                        f.pixels = img.indices;
                        // Apply any user edits to palette entries 2..239 (preserving 0 and 240..255).
                        if (f.type == 1 && f.palette >= 0 && static_cast<std::size_t>(f.palette) < out.palettes.size() &&
                            !palChecked[static_cast<std::size_t>(f.palette)]) {
                            palChecked[static_cast<std::size_t>(f.palette)] = true;
                            for (int c = 2; c < 240; ++c) {
                                const Rgba pngCol = img.palette[c] | 0xFF000000u;
                                if ((pngCol & 0x00FFFFFFu) != (out.palettes[f.palette][c] & 0x00FFFFFFu))
                                    out.palettes[f.palette][c] = pngCol;
                            }
                        }
                    } else {
                        // User saved as 32-bit RGBA PNG (or originally 16bpp): store 16bpp RGB555.
                        f.bpp = 16;
                        f.palette = -1;
                        f.pixels.resize(static_cast<std::size_t>(f.width) * f.height * 2);
                        for (std::size_t p = 0; p < img.rgba.size(); ++p) {
                            const std::uint16_t c16 = rgbaToRgb555(img.rgba[p], true);
                            f.pixels[p * 2 + 0] = static_cast<std::uint8_t>(c16 & 0xff);
                            f.pixels[p * 2 + 1] = static_cast<std::uint8_t>(c16 >> 8);
                        }
                    }
                    out.frames[static_cast<std::size_t>(idx)] = std::move(f);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 2);
    return out;
}

// ---- Tilesets (BLOX*.R16 <-> 40x20 atlas.png + manifest.lua) ----------------------------

void exportTilesetToLuaDir(const R16File& tiles, const std::string& outDir) {
    fs::create_directories(outDir);
    constexpr int kCols = 40;
    constexpr int kTile = 32;
    const int count = static_cast<int>(tiles.frames.size());
    const int rows = std::max(1, (count + kCols - 1) / kCols);
    const int atlasW = kCols * kTile, atlasH = rows * kTile;
    std::vector<Rgba> atlas(static_cast<std::size_t>(atlasW) * atlasH, 0xFF000000u);

    for (int i = 0; i < count; ++i) {
        const R16Frame& f = tiles.frames[static_cast<std::size_t>(i)];
        if (f.empty() || f.width != kTile || f.height != kTile) continue;
        const auto px = decodeFrame(tiles, f, false);
        const int ox = (i % kCols) * kTile, oy = (i / kCols) * kTile;
        for (int y = 0; y < kTile; ++y)
            std::memcpy(&atlas[static_cast<std::size_t>(oy + y) * atlasW + ox], &px[static_cast<std::size_t>(y) * kTile],
                        kTile * sizeof(Rgba));
    }
    writeRgbaPng((fs::path(outDir) / "atlas.png").string(), atlasW, atlasH, atlas);

    std::ostringstream m;
    m << "-- Tileset manifest generated by OpenD2K (--export-lua).\n";
    m << "-- Edit atlas.png directly (40x20 grid of 32x32 tiles), or place individual <tile_id>.png overrides here.\n";
    m << "return {\n";
    m << "  atlas = \"atlas.png\",\n";
    m << "  tileWidth = 32,\n";
    m << "  tileHeight = 32,\n";
    m << "  columns = " << kCols << ",\n";
    m << "  tileCount = " << count << ",\n";
    m << "}\n";
    const std::string text = m.str();
    writeBytesToFile((fs::path(outDir) / "manifest.lua").string(),
                     std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

R16File loadTilesetFromLuaDir(const std::string& dir) {
    const std::string manifestPath = (fs::path(dir) / "manifest.lua").string();
    LuaVm vm;
    vm.runFile(manifestPath, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(manifestPath + ": expected table");

    auto getInt = [&](const char* k, int def) {
        lua_getfield(L, -1, k);
        const int v = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : def;
        lua_pop(L, 1);
        return v;
    };
    lua_getfield(L, -1, "atlas");
    const std::string atlasName = lua_tostring(L, -1) ? lua_tostring(L, -1) : "atlas.png";
    lua_pop(L, 1);
    const int tw = getInt("tileWidth", 32);
    const int th = getInt("tileHeight", 32);
    const int cols = std::max(1, getInt("columns", 40));
    const int count = std::max(0, getInt("tileCount", 800));
    lua_pop(L, 1);

    const DecodedPng atlas = loadPng((fs::path(dir) / atlasName).string());
    R16File out;
    out.frames.resize(static_cast<std::size_t>(count));
    std::error_code ec;
    for (int i = 0; i < count; ++i) {
        R16Frame f;
        f.type = 2;
        f.width = tw;
        f.height = th;
        f.frameWidth = tw;
        f.frameHeight = th;
        f.bpp = 16;
        f.palette = -1;
        f.pixels.resize(static_cast<std::size_t>(tw) * th * 2);

        const fs::path overrideTile = fs::path(dir) / (std::to_string(i) + ".png");
        if (fs::exists(overrideTile, ec)) {
            const DecodedPng timg = loadPng(overrideTile.string());
            if (timg.width == tw && timg.height == th) {
                for (std::size_t p = 0; p < timg.rgba.size(); ++p) {
                    const std::uint16_t c16 = rgbaToRgb555(timg.rgba[p], false);
                    f.pixels[p * 2 + 0] = static_cast<std::uint8_t>(c16 & 0xff);
                    f.pixels[p * 2 + 1] = static_cast<std::uint8_t>(c16 >> 8);
                }
                out.frames[static_cast<std::size_t>(i)] = std::move(f);
                continue;
            }
        }

        const int ox = (i % cols) * tw, oy = (i / cols) * th;
        for (int y = 0; y < th; ++y) {
            for (int x = 0; x < tw; ++x) {
                Rgba px = 0xFF000000u;
                if (ox + x < atlas.width && oy + y < atlas.height)
                    px = atlas.rgba[static_cast<std::size_t>(oy + y) * atlas.width + (ox + x)];
                const std::uint16_t c16 = rgbaToRgb555(px, false);
                const std::size_t idx = static_cast<std::size_t>(y) * tw + x;
                f.pixels[idx * 2 + 0] = static_cast<std::uint8_t>(c16 & 0xff);
                f.pixels[idx * 2 + 1] = static_cast<std::uint8_t>(c16 >> 8);
            }
        }
        out.frames[static_cast<std::size_t>(i)] = std::move(f);
    }
    return out;
}

// ---- UIBB.R16 backdrop <-> PNG ----------------------------------------------------------

void exportUibbToPng(std::span<const std::uint8_t> uibbBytes, int width, int height, const std::string& pngPath) {
    const std::size_t n = static_cast<std::size_t>(width) * height;
    if (uibbBytes.size() < n * 2) throw std::runtime_error("UIBB: buffer too short");
    std::vector<Rgba> rgba(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto c16 = static_cast<std::uint16_t>(uibbBytes[i * 2] | (uibbBytes[i * 2 + 1] << 8));
        rgba[i] = rgb555ToRgba(c16);
    }
    writeRgbaPng(pngPath, width, height, rgba);
}

std::vector<std::uint8_t> loadUibbFromPng(const std::string& pngPath) {
    const DecodedPng img = loadPng(pngPath);
    std::vector<std::uint8_t> out(img.rgba.size() * 2);
    for (std::size_t i = 0; i < img.rgba.size(); ++i) {
        const std::uint16_t c16 = rgbaToRgb555(img.rgba[i], false);
        out[i * 2 + 0] = static_cast<std::uint8_t>(c16 & 0xff);
        out[i * 2 + 1] = static_cast<std::uint8_t>(c16 >> 8);
    }
    return out;
}

void exportFontToLuaDir(const Font& font, const FontPalette* palette, const std::string& outDir) {
    fs::create_directories(fs::path(outDir) / "glyphs");
    Palette pal{};
    pal[0] = 0x00000000u;
    if (palette) {
        for (int i = 1; i < 16; ++i) pal[i] = (*palette)[i];
        for (int i = 16; i < 256; ++i) pal[i] = 0xFFFFFFFFu;
    } else {
        for (int i = 1; i < 256; ++i) pal[i] = 0xFFFFFFFFu;
    }

    std::ostringstream m;
    m << "-- Dune 2000 bitmap font manifest (glyphs stored as lossless 8-bit indexed PNGs).\n"
      << "return {\n"
      << "  spaceWidth = " << font.spaceWidth << ",\n"
      << "  firstChar = " << font.firstChar << ",\n"
      << "  spacing = " << font.spacing << ",\n"
      << "  height = " << font.height << ",\n"
      << "  glyphCount = " << font.glyphs.size() << ",\n";
    if (palette) {
        m << "  palette = { ";
        for (int i = 0; i < 16; ++i) {
            if (i > 0) m << ", ";
            m << luaQuote(hexRgba((*palette)[i]));
        }
        m << " },\n";
    }
    m << "  charMap = {\n    ";
    for (int i = 0; i < 256; ++i) {
        if (i > 0) m << (i % 16 == 0 ? ",\n    " : ", ");
        m << unsigned(font.charMap[i]);
    }
    m << "\n  },\n  glyphs = {\n";
    for (std::size_t i = 0; i < font.glyphs.size(); ++i) {
        const Glyph& g = font.glyphs[i];
        if (g.width > 0 && g.height > 0 && g.pixels.size() >= static_cast<std::size_t>(g.width) * g.height) {
            char fname[32];
            std::snprintf(fname, sizeof fname, "glyphs/%03zu.png", i);
            writeIndexedPng((fs::path(outDir) / fname).string(), g.width, g.height, g.pixels, pal, true);
            m << "    [" << i << "] = { file = " << luaQuote(fname) << " },\n";
        } else {
            m << "    [" << i << "] = { width = " << g.width << ", height = " << g.height << " },\n";
        }
    }
    m << "  },\n}\n";
    const std::string text = m.str();
    writeBytesToFile((fs::path(outDir) / "manifest.lua").string(),
                     std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

Font loadFontFromLuaDir(const std::string& dir, FontPalette* outPalette) {
    const std::string manifestPath = (fs::path(dir) / "manifest.lua").string();
    LuaVm vm({}, 10'000'000);
    vm.runFile(manifestPath, 1);
    lua_State* L = vm.state();
    if (!lua_istable(L, -1)) throw LuaError(manifestPath + ": expected table");

    auto getInt = [&](const char* k, int def) {
        lua_getfield(L, -1, k);
        const int v = static_cast<int>(luaL_optinteger(L, -1, def));
        lua_pop(L, 1);
        return v;
    };
    Font f;
    f.spaceWidth = getInt("spaceWidth", 5);
    f.firstChar = getInt("firstChar", 33);
    f.spacing = getInt("spacing", 1);
    f.height = getInt("height", 10);
    const int glyphCount = std::clamp(getInt("glyphCount", 0), 0, 4096);
    f.glyphs.resize(static_cast<std::size_t>(glyphCount));
    for (int i = 0; i < 256; ++i) f.charMap[i] = static_cast<std::uint8_t>(i < 0x20 ? 0x20 : i);

    if (outPalette) {
        outPalette->fill(0xFFFFFFFFu);
        (*outPalette)[0] = 0x00000000u;
        lua_getfield(L, -1, "palette");
        if (lua_istable(L, -1)) {
            for (int i = 0; i < 16; ++i) {
                lua_rawgeti(L, -1, i + 1);
                if (const char* s = lua_tostring(L, -1)) (*outPalette)[i] = parseHexRgba(s);
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }

    lua_getfield(L, -1, "charMap");
    if (lua_istable(L, -1)) {
        for (int i = 0; i < 256; ++i) {
            lua_rawgeti(L, -1, i + 1);
            if (lua_isinteger(L, -1)) f.charMap[i] = static_cast<std::uint8_t>(lua_tointeger(L, -1) & 0xff);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "glyphs");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            if (lua_isinteger(L, -2) && lua_istable(L, -1)) {
                const int idx = static_cast<int>(lua_tointeger(L, -2));
                if (idx >= 0 && idx < glyphCount) {
                    Glyph& g = f.glyphs[static_cast<std::size_t>(idx)];
                    lua_getfield(L, -1, "file");
                    const char* rel = lua_tostring(L, -1);
                    const std::string relStr = rel ? rel : "";
                    lua_pop(L, 1);
                    if (!relStr.empty()) {
                        const DecodedPng png = loadPng((fs::path(dir) / relStr).string());
                        g.width = png.width;
                        g.height = png.height;
                        if (png.indexed) {
                            g.pixels = png.indices;
                        } else {
                            g.pixels.resize(png.rgba.size());
                            for (std::size_t p = 0; p < png.rgba.size(); ++p)
                                g.pixels[p] = ((png.rgba[p] >> 24) & 0xff) >= 128 ? 1 : 0;
                        }
                    } else {
                        g.width = getInt("width", 0);
                        g.height = getInt("height", 0);
                        if (g.width > 0 && g.height > 0)
                            g.pixels.assign(static_cast<std::size_t>(g.width) * g.height, 0);
                    }
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 2);
    return f;
}

}  // namespace d2k::formats
