#pragma once
// Sandboxed Lua 5.4 VM wrapper, path resolution for <dataDir>/lua/ overlays, and
// Lua source formatting helpers. Pure C++20 + embedded third_party/lua (no SDL/OS calls).

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace d2k::formats {

struct LuaError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Global toggle (default true; --no-lua disables Lua/PNG/WAV overlay loading for A/B tests).
bool& luaOverlayEnabled();

// Resolves a relative path (e.g. "rules/vars.lua") inside <modsDataDir>/lua/ first,
// then <dataDir>/lua/ (case-insensitive per path segment). Returns "" when disabled or absent.
std::string findLuaFile(const std::string& modsDataDir, const std::string& dataDir, const std::string& relPath);
std::string findLuaFile(const std::string& dataDir, const std::string& relPath);

// Safe Lua string literal quoting (handles control chars, quotes, backslashes, arbitrary bytes).
std::string luaQuote(std::string_view s);
bool isLuaIdentifier(std::string_view s);
std::string luaKey(std::string_view s);  // "foo" if identifier, else "[\"foo\"]"

class LuaVm {
public:
    // searchRoots: directories allowed for sandboxed `require("a.b")`.
    explicit LuaVm(std::vector<std::string> searchRoots = {}, int instructionLimit = 10'000'000);
    ~LuaVm();
    LuaVm(const LuaVm&) = delete;
    LuaVm& operator=(const LuaVm&) = delete;
    LuaVm(LuaVm&& other) noexcept;
    LuaVm& operator=(LuaVm&& other) noexcept;

    lua_State* state() const { return L_; }
    void setInstructionLimit(int limit) { instructionLimit_ = limit; }

    // Install a deterministic math.random([m [, n]]) backed by `nextRand` (returns 0..0x7fff or u32).
    void setDeterministicRandom(std::function<std::uint32_t()> nextRand);

    // Execute a Lua chunk from memory or disk, leaving `nresults` values on the stack
    // (default 1 = the returned module/table). Throws LuaError on syntax/runtime/timeout error.
    void runBuffer(std::string_view code, const std::string& chunkName, int nresults = 1);
    void runFile(const std::string& path, int nresults = 1);

    // Call a function already pushed on the stack with `nargs` arguments, leaving `nresults`.
    // Resets the instruction-limit counter before calling.
    void call(int nargs, int nresults, const char* context = "lua call");

private:
    lua_State* L_ = nullptr;
    std::vector<std::string> roots_;
    int instructionLimit_ = 10'000'000;
    std::function<std::uint32_t()> rng_;

    void initSandbox();
    void armWatchdog();
    void disarmWatchdog();
    static int l_require(lua_State* L);
    static int l_random(lua_State* L);
    static int l_extend(lua_State* L);
};

}  // namespace d2k::formats
