#include "core/platform.h"

#import <AppKit/AppKit.h>

#include <fcntl.h>
#include <mach-o/dyld.h>
#include <pwd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <stdexcept>
#include <thread>
#include <vector>

namespace session_board::platform {
    namespace {
        // 사용자마다 하나인 임시 폴더다 (`/var/folders/…/T/`). Hook을 띄운 쪽이 TMPDIR을 바꿔도 같은 자리다.
        std::filesystem::path user_temporary_directory()
        {
            std::array<char, 1024> buffer {};
            const std::size_t length { confstr(_CS_DARWIN_USER_TEMP_DIR, buffer.data(), buffer.size()) };
            if (length > 0 && length <= buffer.size())
                return std::filesystem::path { buffer.data() };
            std::error_code error {};
            return std::filesystem::temp_directory_path(error);
        }

        int open_read_only(const std::filesystem::path& path) noexcept
        {
            return ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        }

        // `ps -o lstart`의 꼴(`Wed Nov 25 06:28:38 2026`)을 UTC로 보고 epoch 초로 읽는다.
        std::uint64_t parse_start_text(const std::string_view text)
        {
            constexpr std::array<std::string_view, 12> months { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
            std::vector<std::string_view> words {};
            std::size_t start { 0 };
            while (start < text.size())
            {
                while (start < text.size() && text[start] == ' ')
                    ++start;
                std::size_t end { start };
                while (end < text.size() && text[end] != ' ')
                    ++end;
                if (end > start)
                    words.push_back(text.substr(start, end - start));
                start = end;
            }
            if (words.size() != 5 || words[3].size() != 8 || words[3][2] != ':' || words[3][5] != ':')
                return 0;
            const auto number = [](const std::string_view digits, int& value) {
                const auto result { std::from_chars(digits.data(), digits.data() + digits.size(), value) };
                return result.ec == std::errc {} && result.ptr == digits.data() + digits.size();
            };
            int month { -1 };
            for (std::size_t index { 0 }; index < months.size(); ++index)
                if (words[1] == months[index])
                    month = static_cast<int>(index) + 1;
            int day { 0 };
            int year { 0 };
            int hour { 0 };
            int minute { 0 };
            int second { 0 };
            if (month < 0 || !number(words[2], day) || !number(words[4], year) || !number(words[3].substr(0, 2), hour) || !number(words[3].substr(3, 2), minute)
                || !number(words[3].substr(6, 2), second))
                return 0;
            const std::chrono::year_month_day date { std::chrono::year { year }, std::chrono::month { static_cast<unsigned>(month) }, std::chrono::day { static_cast<unsigned>(day) } };
            if (!date.ok() || hour > 23 || minute > 59 || second > 60)
                return 0;
            const auto seconds { std::chrono::sys_days { date }.time_since_epoch() + std::chrono::hours { hour } + std::chrono::minutes { minute } + std::chrono::seconds { second } };
            const auto count { std::chrono::duration_cast<std::chrono::seconds>(seconds).count() };
            return count > 0 ? static_cast<std::uint64_t>(count) : 0;
        }
    } // namespace

    std::filesystem::path home_directory()
    {
        if (const char* const home { std::getenv("HOME") }; home != nullptr && *home != '\0')
            return std::filesystem::path { home };
        if (const passwd* const entry { getpwuid(getuid()) }; entry != nullptr && entry->pw_dir != nullptr)
            return std::filesystem::path { entry->pw_dir };
        return {};
    }

    std::filesystem::path local_data_directory()
    {
        const auto home { home_directory() };
        if (home.empty())
            throw std::runtime_error { "Cannot locate the home folder." };
        return home / "Library" / "Application Support";
    }

    std::filesystem::path roaming_data_directory()
    {
        return local_data_directory();
    }

    std::optional<std::filesystem::path> environment_path(const std::string_view name)
    {
        const char* const value { std::getenv(std::string { name }.c_str()) };
        if (value == nullptr || *value == '\0')
            return std::nullopt;
        return std::filesystem::path { value };
    }

    std::uint32_t current_process_id() noexcept
    {
        return static_cast<std::uint32_t>(getpid());
    }

    std::filesystem::path executable_path()
    {
        std::uint32_t size { 0 };
        _NSGetExecutablePath(nullptr, &size);
        std::string buffer(size, '\0');
        if (size == 0 || _NSGetExecutablePath(buffer.data(), &size) != 0)
            return {};
        buffer.resize(std::char_traits<char>::length(buffer.c_str()));
        std::error_code error {};
        const auto canonical { std::filesystem::canonical(buffer, error) };
        return error ? std::filesystem::path { buffer } : canonical;
    }

    void replace_file(const std::filesystem::path& source, const std::filesystem::path& target)
    {
        // 같은 볼륨 안의 rename은 한 번에 바뀐다. 읽는 쪽은 옛 파일이나 새 파일 하나만 본다.
        if (::rename(source.c_str(), target.c_str()) != 0)
        {
            ::unlink(source.c_str());
            throw std::runtime_error { "Cannot replace file." };
        }
    }

    std::filesystem::path temporary_sibling(const std::filesystem::path& file, const std::string_view tag)
    {
        return std::filesystem::path { file.string() + std::string { tag } + "." + std::to_string(getpid()) + ".tmp" };
    }

    std::string local_time_stamp()
    {
        timeval now {};
        gettimeofday(&now, nullptr);
        std::tm local {};
        const std::time_t seconds { now.tv_sec };
        localtime_r(&seconds, &local);
        std::array<char, 32> text {};
        std::snprintf(text.data(), text.size(), "%04d%02d%02d-%02d%02d%02d-%03d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
            static_cast<int>(now.tv_usec / 1000));
        return text.data();
    }

    named_lock::named_lock(const std::string_view name, const std::chrono::milliseconds timeout)
    {
        const auto path { user_temporary_directory() / (std::string { name } + ".lock") };
        descriptor_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (descriptor_ < 0)
            throw std::runtime_error { "Cannot create lock." };
        const auto until { std::chrono::steady_clock::now() + timeout };
        while (::flock(descriptor_, LOCK_EX | LOCK_NB) != 0)
        {
            if ((errno != EWOULDBLOCK && errno != EINTR) || std::chrono::steady_clock::now() >= until)
            {
                ::close(descriptor_);
                throw std::runtime_error { "Lock timed out." };
            }
            std::this_thread::sleep_for(std::chrono::milliseconds { 5 });
        }
    }

    named_lock::~named_lock()
    {
        // 파일은 지우지 않는다. 지우는 사이 다른 프로세스가 옛 파일을 잠그면 둘이 함께 잡는다.
        ::flock(descriptor_, LOCK_UN);
        ::close(descriptor_);
    }

    bool file_lock_held(const std::filesystem::path& file)
    {
        // Codex 등은 잠금 파일을 `flock`으로 쥔다. fcntl 잠금을 쓰는 쓰기 쪽도 놓치지 않게 둘 다 본다.
        const int descriptor { open_read_only(file) };
        if (descriptor < 0)
            return false;
        bool held { false };
        if (::flock(descriptor, LOCK_EX | LOCK_NB) == 0)
            ::flock(descriptor, LOCK_UN);
        else
            held = errno == EWOULDBLOCK;
        if (!held)
        {
            struct flock probe {};
            probe.l_type = F_WRLCK;
            probe.l_whence = SEEK_SET;
            probe.l_start = 0;
            probe.l_len = 0;
            held = ::fcntl(descriptor, F_GETLK, &probe) == 0 && probe.l_type != F_UNLCK;
        }
        ::close(descriptor);
        return held;
    }

    shared_file::shared_file(const std::filesystem::path& path)
        : descriptor_ { open_read_only(path) }
    {
    }

    shared_file::~shared_file()
    {
        if (descriptor_ >= 0)
            ::close(descriptor_);
    }

    bool shared_file::opened() const noexcept
    {
        return descriptor_ >= 0;
    }

    std::optional<file_identity> shared_file::identity() const
    {
        struct stat info {};
        if (descriptor_ < 0 || ::fstat(descriptor_, &info) != 0)
            return std::nullopt;
        return file_identity {
            .volume = static_cast<std::uint64_t>(info.st_dev),
            .index = static_cast<std::uint64_t>(info.st_ino),
            .size = static_cast<std::uint64_t>(info.st_size),
        };
    }

    bool shared_file::seek(const std::uint64_t offset)
    {
        return descriptor_ >= 0 && ::lseek(descriptor_, static_cast<off_t>(offset), SEEK_SET) >= 0;
    }

    std::size_t shared_file::read(char* const buffer, const std::size_t size)
    {
        if (descriptor_ < 0)
            return 0;
        for (;;)
        {
            const ssize_t count { ::read(descriptor_, buffer, size) };
            if (count >= 0)
                return static_cast<std::size_t>(count);
            if (errno != EINTR)
                return 0;
        }
    }

    std::string process_domain()
    {
        return "darwin";
    }

    std::optional<std::uint64_t> process_start_time(const std::uint32_t process_id)
    {
        int name[] { CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(process_id) };
        kinfo_proc info {};
        std::size_t size { sizeof(info) };
        if (process_id == 0 || ::sysctl(name, 4, &info, &size, nullptr, 0) != 0 || size == 0 || info.kp_proc.p_stat == SZOMB)
            return std::nullopt;
        return static_cast<std::uint64_t>(info.kp_proc.p_starttime.tv_sec);
    }

    std::uint64_t parse_process_start(const std::string_view text)
    {
        std::uint64_t value { 0 };
        const auto result { std::from_chars(text.data(), text.data() + text.size(), value) };
        if (result.ec == std::errc {} && result.ptr == text.data() + text.size())
            return value;
        return parse_start_text(text);
    }

    bool shell_open(const std::filesystem::path& target)
    {
        @autoreleasepool
        {
            NSString* const text { [NSString stringWithUTF8String:target.c_str()] };
            if (text == nil || text.length == 0)
                return false;
            NSURL* url { nil };
            if ([text rangeOfString:@"://"].location != NSNotFound)
                url = [NSURL URLWithString:text];
            else
                url = [NSURL fileURLWithPath:text];
            return url != nil && [[NSWorkspace sharedWorkspace] openURL:url];
        }
    }
} // namespace session_board::platform
