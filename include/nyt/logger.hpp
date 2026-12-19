#pragma once

#include <filesystem>
#include <string_view>

namespace nyt {

class Logger {
public:
    static Logger& instance() noexcept;

    void init(const std::filesystem::path& log_path);
    void info(std::string_view msg);
    void warn(std::string_view msg);
    void error(std::string_view msg);

private:
    Logger() = default;
    void write(std::string_view level, std::string_view msg, bool echo_stderr);
};

} // namespace nyt
