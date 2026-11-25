#include "core/local_record.h"

#include "core/platform.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace session_board {
    namespace {
        constexpr std::uint64_t read_budget { 8 * 1024 * 1024 };

        bool digits(const std::string_view text)
        {
            return !text.empty() && std::ranges::all_of(text, [](const char character) { return character >= '0' && character <= '9'; });
        }

        int number(const std::string_view text)
        {
            int result { 0 };
            for (const char character : text)
                result = result * 10 + (character - '0');
            return result;
        }
    } // namespace

    std::int64_t iso_time_ms(const std::string_view text)
    {
        if (text.size() < 19 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':')
            return 0;
        constexpr std::array<std::pair<std::size_t, std::size_t>, 6> fields { { { 0, 4 }, { 5, 2 }, { 8, 2 }, { 11, 2 }, { 14, 2 }, { 17, 2 } } };
        for (const auto& [offset, length] : fields)
            if (!digits(text.substr(offset, length)))
                return 0;
        const std::chrono::year year { number(text.substr(0, 4)) };
        const std::chrono::month month { static_cast<unsigned>(number(text.substr(5, 2))) };
        const std::chrono::day day { static_cast<unsigned>(number(text.substr(8, 2))) };
        const std::chrono::year_month_day date { year, month, day };
        const int hour { number(text.substr(11, 2)) };
        const int minute { number(text.substr(14, 2)) };
        const int second { number(text.substr(17, 2)) };
        if (!date.ok() || hour > 23 || minute > 59 || second > 59)
            return 0;
        int milliseconds { 0 };
        if (text.size() >= 23 && text[19] == '.' && digits(text.substr(20, 3)))
            milliseconds = number(text.substr(20, 3));
        const auto clock { std::chrono::hours { hour } + std::chrono::minutes { minute } + std::chrono::seconds { second } + std::chrono::milliseconds { milliseconds } };
        const auto time { std::chrono::sys_days { date }.time_since_epoch() + clock };
        return std::chrono::duration_cast<std::chrono::milliseconds>(time).count();
    }

    std::int64_t file_time_ms(const std::filesystem::file_time_type time)
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::file_clock::to_sys(time).time_since_epoch()).count();
    }

    bool file_lock_held(const std::filesystem::path& file)
    {
        return platform::file_lock_held(file);
    }

    jsonl_tail::jsonl_tail(const std::size_t maximum_line)
        : maximum_line_ { maximum_line }
    {
    }

    bool jsonl_tail::ready() const noexcept
    {
        return ready_;
    }

    void jsonl_tail::read(const std::filesystem::path& path, const std::function<void()>& restart, const std::function<void(const nlohmann::json&)>& consume)
    {
        platform::shared_file input { path };
        const auto info { input.identity() };
        if (!info.has_value())
            return;
        const std::uint64_t size { info->size };
        if (size < position_ || (has_identity_ && !identity_.same_file(*info)))
        {
            *this = jsonl_tail { maximum_line_ };
            restart();
        }
        identity_ = *info;
        has_identity_ = true;
        if (!input.seek(position_))
            return;
        std::array<char, 32 * 1024> buffer {};
        const auto until { std::min(size, position_ + read_budget) };
        while (position_ < until)
        {
            const std::size_t count { input.read(buffer.data(), static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), until - position_))) };
            if (count == 0)
                break;
            position_ += count;
            for (std::size_t index { 0 }; index < count; ++index)
            {
                const char character { buffer[index] };
                if (character == '\n')
                {
                    if (!dropping_ && !partial_.empty())
                    {
                        const auto value = nlohmann::json::parse(partial_, nullptr, false);
                        if (!value.is_discarded())
                            try
                            {
                                consume(value);
                            }
                            catch (...)
                            {
                            }
                    }
                    partial_.clear();
                    dropping_ = false;
                }
                else if (!dropping_)
                {
                    if (partial_.size() < maximum_line_)
                        partial_ += character;
                    else
                    {
                        partial_.clear();
                        partial_.shrink_to_fit();
                        dropping_ = true;
                    }
                }
            }
        }
        ready_ = position_ >= size;
    }
} // namespace session_board
