#pragma once

#include "app/board_app.h"
#include "core/claude_hooks.h"
#include "core/codex_hooks.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// 실행 인자를 읽고 Hook을 등록해 위젯 driver·delegate를 만들 값을 모은다. Windows·macOS 진입점이 같이 쓴다.
//  - 진입점은 인자 목록을 구해 `parse_launch_options`에 넘기고, 단일 실행을 확인한 뒤 `prepare_launch`를 부른다.
//  - 창 설정(크기·자리·아이콘)과 실행 루프는 진입점의 몫이다.
namespace session_board {
    struct launch_options
    {
        std::filesystem::path data_directory {};
        bool custom_data { false };
        bool open_detail { false };
        std::filesystem::path codex_directory {};
        bool custom_codex { false };
        bool codex_discovery { true };
        bool codex_hooks { true };
        std::filesystem::path claude_directory {};
        bool custom_claude { false };
        bool claude_discovery { true };
        bool claude_hooks { true };
        std::filesystem::path antigravity_directory {};
        bool custom_antigravity { false };
        bool antigravity_discovery { true };
        // `--position=` 뒤의 글이다. 저장한 자리보다 앞선다.
        std::optional<luil::win32::window_position> position {};
    };

    // `arguments`의 첫 항목은 실행 파일이다. 모르는 인자는 무시한다.
    [[nodiscard]] launch_options parse_launch_options(const std::vector<std::u8string>& arguments);

    // driver·delegate의 생성 인자다.
    struct launch_state
    {
        std::filesystem::path data_directory {};
        bool open_detail { false };
        std::filesystem::path codex_directory {};
        std::filesystem::path claude_directory {};
        std::filesystem::path antigravity_directory {};
        std::optional<claude_hook_result> claude_hooks {};
        std::optional<codex_hook_result> codex_hooks {};
        // 비어 있으면 자리·외양을 저장하지 않는다 (테스트 데이터로 연 실행).
        std::filesystem::path placement_file {};
        std::filesystem::path detail_placement_file {};
        std::filesystem::path appearance_file {};
        widget_appearance appearance {};
        // 저장한 위젯 자리다. `--position`을 주면 비어 있다.
        std::optional<luil::win32::window_placement> placement {};
        bool header_bottom { false };
        bool collapsed { false };
        header_placement header { header_placement::automatic };
    };

    // 저장한 자리·외양을 읽고, 사용자의 실제 설정을 쓰는 실행이면 Claude·Codex Hook을 등록한다.
    //  - 테스트용 데이터·홈을 지정한 실행은 사용자의 실제 설정을 바꾸지 않는다.
    [[nodiscard]] launch_state prepare_launch(launch_options options);
} // namespace session_board
