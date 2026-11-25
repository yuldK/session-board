#include "core/platform.h"

#include <shlobj.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace session_board::platform {
    namespace {
        std::filesystem::path known_folder(const KNOWNFOLDERID& id)
        {
            PWSTR value { nullptr };
            if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &value)))
                return {};
            std::filesystem::path result { value };
            CoTaskMemFree(value);
            return result;
        }

        std::wstring widen(const std::string_view text)
        {
            if (text.empty())
                return {};
            const int length { MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0) };
            std::wstring result(static_cast<std::size_t>(std::max(length, 0)), L'\0');
            if (length > 0)
                MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
            return result;
        }
    } // namespace

    std::filesystem::path home_directory()
    {
        return known_folder(FOLDERID_Profile);
    }

    std::filesystem::path local_data_directory()
    {
        const auto result { known_folder(FOLDERID_LocalAppData) };
        if (result.empty())
            throw std::runtime_error { "Cannot locate LocalAppData." };
        return result;
    }

    std::filesystem::path roaming_data_directory()
    {
        return known_folder(FOLDERID_RoamingAppData);
    }

    std::optional<std::filesystem::path> environment_path(const std::string_view name)
    {
        std::array<wchar_t, 32768> value {};
        const auto count { GetEnvironmentVariableW(widen(name).c_str(), value.data(), static_cast<DWORD>(value.size())) };
        if (count == 0 || count >= value.size())
            return std::nullopt;
        return std::filesystem::path { value.data() };
    }

    std::uint32_t current_process_id() noexcept
    {
        return GetCurrentProcessId();
    }

    std::filesystem::path executable_path()
    {
        std::array<wchar_t, 32768> module {};
        const auto count { GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size())) };
        if (count == 0 || count >= module.size())
            return {};
        return std::filesystem::path { module.data() };
    }

    void replace_file(const std::filesystem::path& source, const std::filesystem::path& target)
    {
        if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(source.c_str());
            throw std::runtime_error { "Cannot replace file." };
        }
    }

    std::filesystem::path temporary_sibling(const std::filesystem::path& file, const std::string_view tag)
    {
        return std::filesystem::path { file.wstring() + widen(tag) + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp" };
    }

    std::string local_time_stamp()
    {
        SYSTEMTIME time {};
        GetLocalTime(&time);
        std::array<char, 32> text {};
        std::snprintf(text.data(), text.size(), "%04u%02u%02u-%02u%02u%02u-%03u", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
        return text.data();
    }

    named_lock::named_lock(const std::string_view name, const std::chrono::milliseconds timeout)
        : handle_ { CreateMutexW(nullptr, FALSE, (L"Local\\" + widen(name)).c_str()) }
    {
        if (handle_ == nullptr)
            throw std::runtime_error { "Cannot create lock." };
        const DWORD wait { WaitForSingleObject(handle_, static_cast<DWORD>(timeout.count())) };
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
        {
            CloseHandle(handle_);
            throw std::runtime_error { "Lock timed out." };
        }
    }

    named_lock::~named_lock()
    {
        ReleaseMutex(handle_);
        CloseHandle(handle_);
    }

    bool file_lock_held(const std::filesystem::path& file)
    {
        const HANDLE input { CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
        if (input == INVALID_HANDLE_VALUE)
            return GetLastError() == ERROR_SHARING_VIOLATION;
        OVERLAPPED overlapped {};
        const bool free { LockFileEx(input, LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped) != FALSE };
        const DWORD error { GetLastError() };
        if (free)
            UnlockFileEx(input, 0, 1, 0, &overlapped);
        CloseHandle(input);
        return !free && error == ERROR_LOCK_VIOLATION;
    }

    shared_file::shared_file(const std::filesystem::path& path)
        : handle_ { CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) }
    {
    }

    shared_file::~shared_file()
    {
        if (opened())
            CloseHandle(handle_);
    }

    bool shared_file::opened() const noexcept
    {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }

    std::optional<file_identity> shared_file::identity() const
    {
        BY_HANDLE_FILE_INFORMATION info {};
        if (!opened() || !GetFileInformationByHandle(handle_, &info))
            return std::nullopt;
        return file_identity {
            .volume = info.dwVolumeSerialNumber,
            .index = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
            .size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
        };
    }

    bool shared_file::seek(const std::uint64_t offset)
    {
        LARGE_INTEGER position {};
        position.QuadPart = static_cast<LONGLONG>(offset);
        return opened() && SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) != FALSE;
    }

    std::size_t shared_file::read(char* const buffer, const std::size_t size)
    {
        DWORD count { 0 };
        if (!opened() || !ReadFile(handle_, buffer, static_cast<DWORD>(size), &count, nullptr))
            return 0;
        return count;
    }

    std::string process_domain()
    {
        std::array<wchar_t, MAX_COMPUTERNAME_LENGTH + 1> name {};
        DWORD size { static_cast<DWORD>(name.size()) };
        if (!GetComputerNameW(name.data(), &size))
            return {};
        std::string result { "win32:" };
        for (DWORD index { 0 }; index < size; ++index)
        {
            const wchar_t character { name[index] };
            if (character > 127)
                return {};
            result += static_cast<char>(character >= L'A' && character <= L'Z' ? character - L'A' + L'a' : character);
        }
        return result;
    }

    std::optional<std::uint64_t> process_start_time(const std::uint32_t process_id)
    {
        const HANDLE process { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id) };
        if (process == nullptr)
            return std::nullopt;
        FILETIME created {};
        FILETIME exited {};
        FILETIME kernel {};
        FILETIME user {};
        DWORD code { 0 };
        const bool running { GetProcessTimes(process, &created, &exited, &kernel, &user) && GetExitCodeProcess(process, &code) && code == STILL_ACTIVE };
        CloseHandle(process);
        if (!running)
            return std::nullopt;
        return ULARGE_INTEGER { created.dwLowDateTime, created.dwHighDateTime }.QuadPart;
    }

    std::uint64_t parse_process_start(const std::string_view text)
    {
        try
        {
            return std::stoull(std::string { text });
        }
        catch (...)
        {
            return 0;
        }
    }

    bool shell_open(const std::filesystem::path& target)
    {
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }
} // namespace session_board::platform
