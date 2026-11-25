#include "core/store.h"

#include "core/platform.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace session_board {
    namespace {
        std::string read_file(const std::filesystem::path& path)
        {
            platform::shared_file file { path };
            const auto identity { file.identity() };
            if (!identity.has_value())
                throw std::runtime_error { "Cannot open snapshot." };
            if (identity->size > 65'536)
                throw std::runtime_error { "Snapshot is too large." };
            std::string text(static_cast<std::size_t>(identity->size), '\0');
            std::size_t read { 0 };
            while (read < text.size())
            {
                const auto count { file.read(text.data() + read, text.size() - read) };
                if (count == 0)
                    break;
                read += count;
            }
            if (read != text.size())
                throw std::runtime_error { "Cannot read snapshot." };
            return text;
        }

        void write_atomic(const std::filesystem::path& path, const std::string& text)
        {
            const std::filesystem::path temporary { platform::temporary_sibling(path) };
            try
            {
                {
                    std::ofstream file { temporary, std::ios::binary | std::ios::trunc };
                    file.write(text.data(), static_cast<std::streamsize>(text.size()));
                    file.flush();
                    if (!file)
                        throw std::runtime_error { "Cannot write snapshot." };
                }
                platform::replace_file(temporary, path);
            }
            catch (...)
            {
                std::error_code ignored {};
                std::filesystem::remove(temporary, ignored);
                throw;
            }
        }
    } // namespace

    std::filesystem::path default_data_directory()
    {
        return platform::local_data_directory() / "SessionBoard" / "sessions";
    }

    std::string stable_key(const std::string_view value)
    {
        std::uint64_t hash { 14695981039346656037ull };
        for (const char character : value)
        {
            hash ^= static_cast<unsigned char>(character);
            hash *= 1099511628211ull;
        }
        std::ostringstream output {};
        output << std::hex << std::setw(16) << std::setfill('0') << hash;
        return output.str();
    }

    void save_event(const std::filesystem::path& directory, const session_event& event)
    {
        std::filesystem::create_directories(directory);
        const std::string key { event.provider + "-" + stable_key(event.session_id) };
        const auto absolute { std::filesystem::weakly_canonical(directory).u8string() };
        const std::string path_text { absolute.begin(), absolute.end() };
        const std::string mutex_id { stable_key(path_text + key) };
        const platform::named_lock lock { "SessionBoard-" + mutex_id, std::chrono::milliseconds { 1000 } };
        const std::filesystem::path path { directory / (key + ".json") };
        session_snapshot snapshot {};
        if (std::filesystem::exists(path))
            snapshot = parse_snapshot(nlohmann::json::parse(read_file(path)));
        if (apply_event(snapshot, event))
            write_atomic(path, serialize_snapshot(snapshot).dump(4) + "\r\n");
    }

    load_result load_sessions(const std::filesystem::path& directory)
    {
        load_result result {};
        if (!std::filesystem::exists(directory))
            return result;
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> paths {};
        for (const auto& entry : std::filesystem::directory_iterator { directory })
            if (entry.is_regular_file() && entry.path().extension() == L".json")
                paths.emplace_back(entry.last_write_time(), entry.path());
        std::ranges::sort(paths, [](const auto& left, const auto& right) { return left.first > right.first; });
        result.truncated = paths.size() > 512;
        if (paths.size() > 512)
            paths.resize(512);
        for (const auto& [time, path] : paths)
        {
            static_cast<void>(time);
            try
            {
                result.sessions.push_back(parse_snapshot(nlohmann::json::parse(read_file(path))));
            }
            catch (...)
            {
                ++result.invalid_files;
            }
        }
        std::ranges::sort(result.sessions, [](const auto& left, const auto& right) { return left.updated_ms > right.updated_ms; });
        return result;
    }
} // namespace session_board
