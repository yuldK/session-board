#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// 수집기·저장소·Hook 설치가 쓰는 운영 체제의 일이다. 구현은 platform_win32.cpp와 platform_macos.mm이 나눠 든다.
//  - 규칙(무엇을 언제 읽고 쓰는지)은 부르는 쪽에 두고, 여기는 OS마다 다른 손짓만 맡는다.
namespace session_board::platform {
    // 사용자 홈이다 (Windows의 사용자 프로필, macOS의 `$HOME`). Claude·Codex·Antigravity가 `.claude` 같은 폴더를 여기에 둔다.
    [[nodiscard]] std::filesystem::path home_directory();
    // 앱 데이터를 두는 사용자 폴더다 (Windows `%LOCALAPPDATA%`, macOS `~/Library/Application Support`).
    //  - 앱은 그 아래 `SessionBoard`에 세션·외양·Hook 사본을 둔다.
    [[nodiscard]] std::filesystem::path local_data_directory();
    // 다른 앱이 로밍 데이터를 두는 폴더다 (Windows `%APPDATA%`, macOS는 `local_data_directory`와 같다).
    [[nodiscard]] std::filesystem::path roaming_data_directory();
    // 그 환경 변수가 비어 있지 않으면 그 값이다.
    [[nodiscard]] std::optional<std::filesystem::path> environment_path(std::string_view name);

    [[nodiscard]] std::uint32_t current_process_id() noexcept;
    // 지금 실행 중인 실행 파일이다. 찾지 못하면 비어 있다.
    [[nodiscard]] std::filesystem::path executable_path();
    // `source`를 `target` 자리에 한 번에 바꿔 끼운다. 실패하면 `source`를 지우고 던진다.
    void replace_file(const std::filesystem::path& source, const std::filesystem::path& target);
    // 같은 폴더에 둘 임시 파일 이름이다. 프로세스 번호를 붙여 동시에 쓰는 두 프로세스가 엇갈리지 않는다.
    [[nodiscard]] std::filesystem::path temporary_sibling(const std::filesystem::path& file, std::string_view tag = {});
    // 지금 지역 시각을 `20261125-153012-123` 꼴로 적는다. 설정 백업 파일 이름에 붙인다.
    [[nodiscard]] std::string local_time_stamp();

    // 프로세스 사이의 이름 있는 잠금이다. 시한 안에 얻지 못하면 던진다.
    //  - Windows는 세션 이름 공간의 뮤텍스, macOS는 사용자 임시 폴더의 잠금 파일(`flock`)이다.
    //  - 잡은 프로세스가 죽으면 놓인다.
    class named_lock final
    {
    public:
        named_lock(std::string_view name, std::chrono::milliseconds timeout);
        ~named_lock();
        named_lock(const named_lock&) = delete;
        named_lock& operator=(const named_lock&) = delete;

    private:
#ifdef _WIN32
        void* handle_ { nullptr };
#else
        int descriptor_ { -1 };
#endif
    };

    // 다른 프로세스가 그 파일을 열어 둔 채 막고 있는가다 (local_record.h의 `file_lock_held`).
    [[nodiscard]] bool file_lock_held(const std::filesystem::path& file);

    // 파일 하나의 정체다. 같은 이름이 다른 파일로 바뀌었는지 가른다.
    struct file_identity
    {
        std::uint64_t volume { 0 };
        std::uint64_t index { 0 };
        std::uint64_t size { 0 };

        [[nodiscard]] bool same_file(const file_identity& other) const noexcept
        {
            return volume == other.volume && index == other.index;
        }
    };

    // 읽기 전용으로 연 파일이다. 다른 프로세스가 쓰고 지우고 이름을 바꾸는 것을 막지 않는다.
    class shared_file final
    {
    public:
        explicit shared_file(const std::filesystem::path& path);
        ~shared_file();
        shared_file(const shared_file&) = delete;
        shared_file& operator=(const shared_file&) = delete;

        [[nodiscard]] bool opened() const noexcept;
        [[nodiscard]] std::optional<file_identity> identity() const;
        [[nodiscard]] bool seek(std::uint64_t offset);
        // 읽은 바이트 수다. 끝이거나 실패하면 0이다.
        [[nodiscard]] std::size_t read(char* buffer, std::size_t size);

    private:
#ifdef _WIN32
        void* handle_ { nullptr };
#else
        int descriptor_ { -1 };
#endif
    };

    // 이 기계에서 낸 프로세스 번호의 이름 공간이다. Claude 등록 파일의 `pidDomain`과 견준다.
    //  - Windows는 `win32:<소문자 컴퓨터 이름>`, macOS는 `darwin`이다. 모르면 빈 글이다.
    [[nodiscard]] std::string process_domain();
    // 그 프로세스가 살아 있으면 생성 시각이다. 단위는 Claude 등록 파일의 `procStart`를 따른다.
    //  - Windows는 FILETIME(100ns, 1601년 기준), macOS는 Unix epoch 초다.
    [[nodiscard]] std::optional<std::uint64_t> process_start_time(std::uint32_t process_id);
    // Claude 등록 파일의 `procStart` 글을 `process_start_time`과 같은 단위로 읽는다. 읽지 못하면 0이다.
    //  - 수(FILETIME·epoch 초)는 그대로다. macOS는 `ps -o lstart`의 UTC 꼴(`Wed Nov 25 06:28:38 2026`)도 받는다.
    [[nodiscard]] std::uint64_t parse_process_start(std::string_view text);

    // 폴더를 파일 관리자로 열거나 주소(`claude://…`)를 그 앱으로 연다. 열지 못하면 거짓이다.
    [[nodiscard]] bool shell_open(const std::filesystem::path& target);
} // namespace session_board::platform
