#include "formats/lua_vm.hpp"

#include "formats/io.hpp"
#include "formats/utf8_bom.hpp"

#include "lua.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <utility>

namespace d2k::formats {

namespace fs = std::filesystem;

bool& luaOverlayEnabled() {
    static bool enabled = true;
    return enabled;
}

namespace {

std::string findCasePath(const std::string& baseDir, const std::string& relPath) {
    if (baseDir.empty() || relPath.empty()) return {};
    std::error_code ec;
    if (!fs::is_directory(baseDir, ec)) return {};
    std::string cur = baseDir;
    std::size_t pos = 0;
    while (pos < relPath.size()) {
        while (pos < relPath.size() && (relPath[pos] == '/' || relPath[pos] == '\\')) ++pos;
        if (pos >= relPath.size()) break;
        std::size_t end = relPath.find_first_of("/\\", pos);
        if (end == std::string::npos) end = relPath.size();
        const std::string seg = relPath.substr(pos, end - pos);
        pos = end;
        if (seg.empty() || seg == "." || seg == "..") return {};
        cur = findFileNoCase(cur, seg);
        if (cur.empty()) return {};
    }
    return fs::exists(cur, ec) ? cur : std::string();
}

void watchdogHook(lua_State* L, lua_Debug*) {
    luaL_error(L, "script exceeded instruction limit (possible infinite loop)");
}

int tracebackHandler(lua_State* L) {
    const char* msg = lua_tostring(L, 1);
    if (msg) luaL_traceback(L, L, msg, 1);
    else if (!lua_isnoneornil(L, 1)) {
        if (!luaL_callmeta(L, 1, "__tostring")) lua_pushliteral(L, "(non-string error)");
    }
    return 1;
}

const char kVmRegKey = 0;
const char kLoadedRegKey = 0;
const char kLoadingRegKey = 0;

LuaVm* vmOf(lua_State* L) {
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kVmRegKey);
    auto* vm = static_cast<LuaVm*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return vm;
}

// Sanitize a module name like "rules.common" or "rules/common" into a relative ".lua" path.
// Rejects empty segments, '..', leading slashes, backslashes with drive letters, etc.
std::string sanitizeModuleRelPath(std::string_view mod) {
    if (mod.empty()) return {};
    std::string out;
    std::size_t i = 0;
    if (mod.size() >= 4 && mod.substr(mod.size() - 4) == ".lua") mod.remove_suffix(4);
    while (i < mod.size()) {
        const std::size_t sep = mod.find_first_of("./\\", i);
        const std::string_view seg = sep == std::string_view::npos ? mod.substr(i) : mod.substr(i, sep - i);
        if (seg.empty() || seg == "." || seg == "..") return {};
        for (unsigned char ch : seg) {
            if (ch < 0x20 || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|')
                return {};
        }
        if (!out.empty()) out += '/';
        out.append(seg);
        if (sep == std::string_view::npos) break;
        i = sep + 1;
    }
    return out.empty() ? std::string() : out + ".lua";
}

void deepCloneTable(lua_State* L, int idx, int depth = 0) {
    if (depth > 32) luaL_error(L, "extend: table nesting too deep");
    idx = lua_absindex(L, idx);
    lua_newtable(L);
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        lua_pushvalue(L, -2);  // copy key
        if (lua_istable(L, -2)) {
            deepCloneTable(L, -2, depth + 1);
        } else {
            lua_pushvalue(L, -2);
        }
        lua_rawset(L, -5);
        lua_pop(L, 1);  // pop value, keep original key for lua_next
    }
}

void mergeIntoTable(lua_State* L, int dstIdx, int srcIdx, int depth = 0) {
    if (depth > 32) luaL_error(L, "extend: table nesting too deep");
    dstIdx = lua_absindex(L, dstIdx);
    srcIdx = lua_absindex(L, srcIdx);
    lua_pushnil(L);
    while (lua_next(L, srcIdx) != 0) {
        // stack: ... key(-2), srcVal(-1)
        if (lua_istable(L, -1)) {
            lua_pushvalue(L, -2);
            lua_rawget(L, dstIdx);
            // Only recursively merge non-array dictionary tables; replace sequence/array tables cleanly.
            const bool srcIsArray = lua_rawlen(L, -2) > 0;
            const bool dstIsArray = lua_istable(L, -1) && lua_rawlen(L, -1) > 0;
            if (lua_istable(L, -1) && !srcIsArray && !dstIsArray) {
                mergeIntoTable(L, -1, -2, depth + 1);
                lua_pop(L, 2);  // pop dstSub and srcVal
                continue;
            }
            lua_pop(L, 1);  // pop dstSub
            lua_pushvalue(L, -2);
            deepCloneTable(L, -2, depth + 1);
            lua_rawset(L, dstIdx);
        } else {
            lua_pushvalue(L, -2);
            lua_pushvalue(L, -2);
            lua_rawset(L, dstIdx);
        }
        lua_pop(L, 1);
    }
}

}  // namespace

std::string findLuaFile(const std::string& modsDataDir, const std::string& dataDir, const std::string& relPath) {
    if (!luaOverlayEnabled()) return {};
    if (!modsDataDir.empty()) {
        const std::string mLua = findFileNoCase(modsDataDir, "lua");
        if (std::string p = findCasePath(mLua, relPath); !p.empty()) return p;
    }
    if (!dataDir.empty()) {
        const std::string dLua = findFileNoCase(dataDir, "lua");
        if (std::string p = findCasePath(dLua, relPath); !p.empty()) return p;
    }
    return {};
}

std::string findLuaFile(const std::string& dataDir, const std::string& relPath) {
    return findLuaFile({}, dataDir, relPath);
}

std::string luaQuote(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    out += '"';
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\0':
            if (i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) out += "\\000";
            else out += "\\0";
            break;
        default:
            if (c < 0x20 || c == 0x7f) {
                char buf[8];
                // Use 3-digit decimal escape if next char is a digit so Lua doesn't merge them.
                if (i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])))
                    std::snprintf(buf, sizeof buf, "\\%03u", static_cast<unsigned>(c));
                else
                    std::snprintf(buf, sizeof buf, "\\%u", static_cast<unsigned>(c));
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
            break;
        }
    }
    out += '"';
    return out;
}

bool isLuaIdentifier(std::string_view s) {
    if (s.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(s[0]);
    if (!(std::isalpha(first) || first == '_')) return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '_')) return false;
    static const char* const kKeywords[] = {
        "and", "break", "do",     "else", "elseif", "end",   "false", "for",  "function", "goto", "if",
        "in",  "local", "nil",    "not",  "or",     "repeat","return","then", "true",     "until","while",
    };
    for (const char* kw : kKeywords)
        if (s == kw) return false;
    return true;
}

std::string luaKey(std::string_view s) {
    if (isLuaIdentifier(s)) return std::string(s);
    return "[" + luaQuote(s) + "]";
}

LuaVm::LuaVm(std::vector<std::string> searchRoots, int instructionLimit)
    : roots_(std::move(searchRoots)), instructionLimit_(instructionLimit) {
    L_ = luaL_newstate();
    if (!L_) throw LuaError("luaL_newstate failed (out of memory)");
    lua_pushlightuserdata(L_, this);
    lua_rawsetp(L_, LUA_REGISTRYINDEX, &kVmRegKey);
    initSandbox();
}

LuaVm::~LuaVm() {
    if (L_) lua_close(L_);
}

LuaVm::LuaVm(LuaVm&& other) noexcept
    : L_(std::exchange(other.L_, nullptr)),
      roots_(std::move(other.roots_)),
      instructionLimit_(other.instructionLimit_),
      rng_(std::move(other.rng_)) {
    if (L_) {
        lua_pushlightuserdata(L_, this);
        lua_rawsetp(L_, LUA_REGISTRYINDEX, &kVmRegKey);
    }
}

LuaVm& LuaVm::operator=(LuaVm&& other) noexcept {
    if (this != &other) {
        if (L_) lua_close(L_);
        L_ = std::exchange(other.L_, nullptr);
        roots_ = std::move(other.roots_);
        instructionLimit_ = other.instructionLimit_;
        rng_ = std::move(other.rng_);
        if (L_) {
            lua_pushlightuserdata(L_, this);
            lua_rawsetp(L_, LUA_REGISTRYINDEX, &kVmRegKey);
        }
    }
    return *this;
}

void LuaVm::initSandbox() {
    static const luaL_Reg kSafeLibs[] = {
        {LUA_GNAME, luaopen_base},
        {LUA_COLIBNAME, luaopen_coroutine},
        {LUA_TABLIBNAME, luaopen_table},
        {LUA_STRLIBNAME, luaopen_string},
        {LUA_MATHLIBNAME, luaopen_math},
        {LUA_UTF8LIBNAME, luaopen_utf8},
    };
    for (const auto& lib : kSafeLibs) {
        luaL_requiref(L_, lib.name, lib.func, 1);
        lua_pop(L_, 1);
    }

    // Remove unsafe filesystem/bytecode functions from _G.
    for (const char* fn : {"dofile", "loadfile", "collectgarbage"}) {
        lua_pushnil(L_);
        lua_setglobal(L_, fn);
    }
    // Wrap `load` so only text chunks ("t") are accepted (blocks raw bytecode injection).
    const char* safeLoad =
        "local raw_load = load\n"
        "load = function(chunk, name, _, env)\n"
        "  return raw_load(chunk, name, 't', env)\n"
        "end\n";
    if (luaL_dostring(L_, safeLoad) != LUA_OK) {
        const std::string err = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "sandbox init failed";
        lua_pop(L_, 1);
        throw LuaError(err);
    }

    // Disable non-deterministic host math.random unless setDeterministicRandom() is called.
    lua_getglobal(L_, "math");
    if (lua_istable(L_, -1)) {
        lua_pushnil(L_);
        lua_setfield(L_, -2, "random");
        lua_pushnil(L_);
        lua_setfield(L_, -2, "randomseed");
    }
    lua_pop(L_, 1);

    // Module caches for scoped `require`.
    lua_newtable(L_);
    lua_rawsetp(L_, LUA_REGISTRYINDEX, &kLoadedRegKey);
    lua_newtable(L_);
    lua_rawsetp(L_, LUA_REGISTRYINDEX, &kLoadingRegKey);

    lua_pushcfunction(L_, &LuaVm::l_require);
    lua_setglobal(L_, "require");

    lua_pushcfunction(L_, &LuaVm::l_extend);
    lua_setglobal(L_, "extend");
}

void LuaVm::setDeterministicRandom(std::function<std::uint32_t()> nextRand) {
    rng_ = std::move(nextRand);
    lua_getglobal(L_, "math");
    if (lua_istable(L_, -1)) {
        lua_pushcfunction(L_, &LuaVm::l_random);
        lua_setfield(L_, -2, "random");
    }
    lua_pop(L_, 1);
}

int LuaVm::l_extend(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    deepCloneTable(L, 1);
    const int top = lua_gettop(L);  // clone is at `top`
    for (int i = 2; i <= top - 1; ++i) {
        if (!lua_isnoneornil(L, i)) {
            luaL_checktype(L, i, LUA_TTABLE);
            mergeIntoTable(L, top, i);
        }
    }
    return 1;
}

int LuaVm::l_random(lua_State* L) {
    LuaVm* vm = vmOf(L);
    if (!vm || !vm->rng_) return luaL_error(L, "math.random is disabled in static data files");
    const std::uint32_t r1 = vm->rng_() & 0x7fffu;
    const std::uint32_t r2 = vm->rng_() & 0x7fffu;
    const std::uint32_t u = (r1 << 15) ^ r2;  // 30 deterministic bits from World::rng_
    const int nargs = lua_gettop(L);
    if (nargs == 0) {
        lua_pushnumber(L, static_cast<lua_Number>(u) / static_cast<lua_Number>(1u << 30));
        return 1;
    }
    lua_Integer low = 1, up = 1;
    if (nargs == 1) {
        up = luaL_checkinteger(L, 1);
        if (up < 1) return luaL_argerror(L, 1, "interval is empty");
    } else if (nargs == 2) {
        low = luaL_checkinteger(L, 1);
        up = luaL_checkinteger(L, 2);
        if (low > up) return luaL_argerror(L, 1, "interval is empty");
    } else {
        return luaL_error(L, "wrong number of arguments to 'random'");
    }
    const auto span = static_cast<std::uint64_t>(up) - static_cast<std::uint64_t>(low) + 1u;
    const auto pick = span ? (static_cast<std::uint64_t>(u) % span) : 0u;
    lua_pushinteger(L, static_cast<lua_Integer>(static_cast<std::uint64_t>(low) + pick));
    return 1;
}

int LuaVm::l_require(lua_State* L) {
    LuaVm* vm = vmOf(L);
    std::size_t len = 0;
    const char* name = luaL_checklstring(L, 1, &len);
    const std::string rel = sanitizeModuleRelPath(std::string_view(name, len));
    if (rel.empty()) return luaL_error(L, "require: refused unsafe module path '%s'", name);

    // Already loaded?
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadedRegKey);
    lua_getfield(L, -1, rel.c_str());
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 2);

    // Circular require guard.
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadingRegKey);
    lua_getfield(L, -1, rel.c_str());
    if (lua_toboolean(L, -1)) return luaL_error(L, "require: circular dependency on '%s'", name);
    lua_pop(L, 1);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, rel.c_str());
    lua_pop(L, 1);

    std::string fullPath;
    if (vm) {
        for (const auto& root : vm->roots_) {
            fullPath = findCasePath(root, rel);
            if (!fullPath.empty()) break;
        }
    }
    if (fullPath.empty()) {
        lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadingRegKey);
        lua_pushnil(L);
        lua_setfield(L, -2, rel.c_str());
        lua_pop(L, 1);
        return luaL_error(L, "require: module '%s' (%s) not found in lua roots", name, rel.c_str());
    }

    std::vector<std::uint8_t> bytes;
    try {
        bytes = readFile(fullPath);
    } catch (const std::exception& e) {
        lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadingRegKey);
        lua_pushnil(L);
        lua_setfield(L, -2, rel.c_str());
        lua_pop(L, 1);
        return luaL_error(L, "require '%s': %s", name, e.what());
    }
    std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (sv.size() >= kUtf8Bom.size() && sv.substr(0, kUtf8Bom.size()) == kUtf8Bom) sv.remove_prefix(kUtf8Bom.size());

    const std::string chunkName = "@" + fullPath;
    if (luaL_loadbufferx(L, sv.data(), sv.size(), chunkName.c_str(), "t") != LUA_OK) {
        lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadingRegKey);
        lua_pushnil(L);
        lua_setfield(L, -2, rel.c_str());
        lua_pop(L, 1);
        return lua_error(L);
    }
    lua_pushstring(L, name);
    lua_call(L, 1, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }

    lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadedRegKey);
    lua_pushvalue(L, -2);
    lua_setfield(L, -2, rel.c_str());
    lua_pop(L, 1);

    lua_rawgetp(L, LUA_REGISTRYINDEX, &kLoadingRegKey);
    lua_pushnil(L);
    lua_setfield(L, -2, rel.c_str());
    lua_pop(L, 1);
    return 1;
}

void LuaVm::armWatchdog() {
    if (instructionLimit_ > 0) lua_sethook(L_, &watchdogHook, LUA_MASKCOUNT, instructionLimit_);
    else lua_sethook(L_, nullptr, 0, 0);
}

void LuaVm::disarmWatchdog() { lua_sethook(L_, nullptr, 0, 0); }

void LuaVm::call(int nargs, int nresults, const char* context) {
    const int base = lua_gettop(L_) - nargs;  // index of the function
    lua_pushcfunction(L_, &tracebackHandler);
    lua_insert(L_, base);  // put error handler below function and args
    armWatchdog();
    const int rc = lua_pcall(L_, nargs, nresults, base);
    disarmWatchdog();
    lua_remove(L_, base);  // remove error handler
    if (rc != LUA_OK) {
        std::string err = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "unknown Lua error";
        lua_pop(L_, 1);
        throw LuaError(std::string(context) + ": " + err);
    }
}

void LuaVm::runBuffer(std::string_view code, const std::string& chunkName, int nresults) {
    if (code.size() >= kUtf8Bom.size() && code.substr(0, kUtf8Bom.size()) == kUtf8Bom)
        code.remove_prefix(kUtf8Bom.size());
    const std::string cname = (!chunkName.empty() && chunkName[0] != '@' && chunkName[0] != '=') ? "@" + chunkName : chunkName;
    if (luaL_loadbufferx(L_, code.data(), code.size(), cname.c_str(), "t") != LUA_OK) {
        std::string err = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Lua syntax error";
        lua_pop(L_, 1);
        throw LuaError(err);
    }
    call(0, nresults, chunkName.c_str());
}

void LuaVm::runFile(const std::string& path, int nresults) {
    const auto bytes = readFile(path);
    runBuffer(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), path, nresults);
}

}  // namespace d2k::formats
