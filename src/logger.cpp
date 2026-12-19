#include "nyt/logger.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>

namespace nyt {

namespace {
std::mutex g_log_mutex;
std::ofstream g_log_file;
} // namespace

Logger& Logger::instance() noexcept {
    static Logger inst;
    return inst;
}

void Logger::init(const std::filesystem::path& log_path) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log_file.close();
    g_log_file.open(log_path, std::ios::out | std::ios::trunc);
}

void Logger::info(std::string_view msg) { write("INFO", msg, true); }
void Logger::warn(std::string_view msg) { write("WARN", msg, true); }
void Logger::error(std::string_view msg) { write("ERROR", msg, true); }

void Logger::write(std::string_view level, std::string_view msg, bool echo_stderr) {
    SYSTEMTIME st{};
    GetLocalTime(&st);

    char ts[32];
    std::snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    std::string line;
    line.reserve(64 + msg.size());
    line.append("[");
    line.append(ts);
    line.append("] [NoYellowTint] [");
    line.append(level);
    line.append("] ");
    line.append(msg);
    line.push_back('\n');

    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file.is_open()) {
        g_log_file.write(line.data(), static_cast<std::streamsize>(line.size()));
        g_log_file.flush();
    }
    OutputDebugStringA(line.c_str());
    if (echo_stderr) {
        std::fprintf(stderr, "[NoYellowTint] [%.*s] %.*s\n",
                     static_cast<int>(level.size()), level.data(),
                     static_cast<int>(msg.size()), msg.data());
        std::fflush(stderr);
    }
}

} // namespace nyt
