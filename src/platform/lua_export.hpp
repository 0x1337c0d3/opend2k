#pragma once
// Exports original binary Dune 2000 game data into human-readable, editable Lua files
// and unpacked lossless PNG / 16-bit PCM WAV media under <dataDir>/lua/ (or a custom folder).

#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace d2k::platform {

struct LuaExportProgress {
    std::size_t done = 0;
    std::size_t total = 0;
    std::string current;
};

// Return false from progress callback to cancel the export cleanly.
using LuaExportProgressFn = std::function<bool(const LuaExportProgress&)>;

struct LuaExportResult {
    bool ok = false;
    bool cancelled = false;
    std::string outDir;
    std::string error;
    std::size_t filesWritten = 0;
    double seconds = 0.0;
};

// Synchronous export from `dataDir` (Dune 2000/data) into `outLuaDir` (default: <dataDir>/lua).
// Always reads the original binary files from `dataDir` even if an older Lua overlay already exists.
LuaExportResult exportGameDataToLua(const std::string& dataDir, const std::string& outLuaDir = {},
                                    bool rulesOnly = false, const LuaExportProgressFn& progress = {});

// Background worker thread for the Data Folder menu page's progress bar.
class LuaExportTask {
public:
    LuaExportTask(std::string dataDir, std::string outLuaDir = {}, bool rulesOnly = false);
    ~LuaExportTask();
    LuaExportTask(const LuaExportTask&) = delete;
    LuaExportTask& operator=(const LuaExportTask&) = delete;

    void cancel() { cancel_ = true; }
    bool finished() const { return finished_; }
    float fraction() const { return fraction_; }
    std::size_t filesDone() const { return done_; }
    std::size_t filesTotal() const { return total_; }
    std::string currentFile() const;
    const LuaExportResult& result() const { return result_; }
    bool rulesOnly() const { return rulesOnly_; }

private:
    bool rulesOnly_ = false;
    std::thread thread_;
    std::atomic<bool> cancel_{false}, finished_{false};
    std::atomic<float> fraction_{0.0f};
    std::atomic<std::size_t> done_{0}, total_{0};
    mutable std::mutex mutex_;
    std::string current_;
    LuaExportResult result_;
};

}  // namespace d2k::platform
