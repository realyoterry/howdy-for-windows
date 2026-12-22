#include "logger.hpp"
#include "paths.hpp"
#include <windows.h>
#include <fstream>
#include <mutex>
#include <atomic>
#include <cstdio>

namespace winhowdy::log {

static std::mutex g_logMutex;
static std::atomic<bool> g_verbose{false};

void SetVerbose(bool enabled) {
    g_verbose.store(enabled, std::memory_order_relaxed);
}

bool IsVerbose() {
    return g_verbose.load(std::memory_order_relaxed);
}

static void WriteLine(const char* level, const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    paths::EnsureDataDir();

    std::wstring path = paths::LogPath();
    // Simple size cap (~512 KB) to prevent unbounded growth
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        if (fad.nFileSizeLow > 512 * 1024) {
            std::ofstream trunc(path, std::ios::trunc);
        }
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char ts[64]{};
    std::snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    std::ofstream out(path, std::ios::app);
    if (out.is_open()) {
        out << "[" << ts << "] [" << level << "] " << msg << "\n";
    }
}

void Info(const std::string& msg) {
    if (!IsVerbose()) return;
    WriteLine("INFO", msg);
}

void Error(const std::string& msg) {
    WriteLine("ERROR", msg);
}

} // namespace winhowdy::log
