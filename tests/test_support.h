#pragma once

#include "core/hook_installation.h"
#include "core/platform.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

// 테스트가 OS에 기대는 손짓이다. 확인할 규칙은 각 테스트에 두고 여기는 잠금·시각·이름만 맞춘다.
namespace session_board::test {
    // 이 실행만 쓰는 임시 폴더다. 프로세스 번호를 붙여 동시에 돈 테스트가 서로 지우지 않는다.
    [[nodiscard]] inline std::filesystem::path temporary_directory(const std::string_view name)
    {
        return std::filesystem::temp_directory_path() / (std::string { name } + "-" + std::to_string(platform::current_process_id()));
    }

    // Hook 설치가 설치 폴더에 두는 실행 파일 이름이다 (Windows `session-board.exe`, macOS `session-board`).
    [[nodiscard]] inline std::string helper_name()
    {
        return std::filesystem::path { hook_executable_name }.string();
    }

    [[nodiscard]] inline std::uint64_t own_process_start()
    {
        const auto started { platform::process_start_time(platform::current_process_id()) };
        if (!started.has_value())
            throw std::runtime_error { "Cannot read process time." };
        return *started;
    }

    // 지금 UTC 시각을 `2026-11-25T06:28:38.123Z` 꼴로 적는다.
    [[nodiscard]] inline std::string iso_now()
    {
        const auto now { std::chrono::system_clock::now() };
        const std::time_t seconds { std::chrono::system_clock::to_time_t(now) };
        const auto milliseconds { std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000 };
        std::tm utc {};
#ifdef _WIN32
        gmtime_s(&utc, &seconds);
#else
        gmtime_r(&seconds, &utc);
#endif
        std::array<char, 40> text {};
        std::snprintf(text.data(), text.size(), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec,
            static_cast<int>(milliseconds));
        return text.data();
    }

    // 다른 프로세스(Codex·Antigravity)가 기록 잠금 파일을 쥔 모습이다.
    //  - Windows는 `exclusive_open`이면 공유 없이 열고, 아니면 첫 바이트를 잠근다. macOS는 둘 다 `flock` 배타 잠금이다.
    class held_lock final
    {
    public:
        enum class style
        {
            byte_lock,
            exclusive_open,
        };

        explicit held_lock(const std::filesystem::path& file, const style kind = style::byte_lock)
        {
#ifdef _WIN32
            handle_ = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, kind == style::exclusive_open ? 0 : FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle_ == INVALID_HANDLE_VALUE)
                return;
            OVERLAPPED overlap {};
            held_ = kind == style::exclusive_open || LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlap) != FALSE;
#else
            static_cast<void>(kind);
            descriptor_ = ::open(file.c_str(), O_RDWR | O_CLOEXEC);
            held_ = descriptor_ >= 0 && ::flock(descriptor_, LOCK_EX | LOCK_NB) == 0;
#endif
        }

        ~held_lock()
        {
            release();
        }

        // 잠금을 놓는다. 쥔 쪽이 기록을 닫은 모습이다.
        void release() noexcept
        {
#ifdef _WIN32
            if (handle_ != INVALID_HANDLE_VALUE)
                CloseHandle(std::exchange(handle_, INVALID_HANDLE_VALUE));
#else
            if (descriptor_ >= 0)
                ::close(std::exchange(descriptor_, -1));
#endif
            held_ = false;
        }

        held_lock(const held_lock&) = delete;
        held_lock& operator=(const held_lock&) = delete;

        [[nodiscard]] bool held() const noexcept
        {
            return held_;
        }

    private:
#ifdef _WIN32
        HANDLE handle_ { INVALID_HANDLE_VALUE };
#else
        int descriptor_ { -1 };
#endif
        bool held_ { false };
    };
} // namespace session_board::test
