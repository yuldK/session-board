#include "app/board_app.h"
#include "app/launch.h"
#include "app/resource.h"
#include "core/hook_command.h"

#include <windows.h>

#include <iostream>
#include <utility>
#include <vector>

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int)
{
    // Hook으로 불리면 창을 만들지 않고 이벤트 하나만 저장한다. 도구 호출마다 불리므로 단일 실행·DPI·COM 준비보다 먼저 가른다.
    //  - 창이 없는 실행 파일이어도 부모가 넘긴 표준 입출력 핸들로 읽고 쓴다.
    if (const auto arguments { luil::win32::command_line_arguments() }; arguments.has_value() && arguments->size() > 1 && (*arguments)[1] == session_board::hook_argument)
        return session_board::run_hook_command({ arguments->begin() + 2, arguments->end() }, std::cin, std::cout, std::cerr);
    try
    {
        luil::win32::enable_per_monitor_dpi_awareness();
        const luil::win32::com_sta_scope com {};
        const auto arguments { luil::win32::command_line_arguments() };
        auto options { session_board::parse_launch_options(arguments.value_or(std::vector<std::u8string> {})) };
        luil::win32::window_config config {};
        config.class_name = L"SessionBoard.Main";
        config.caption = session_board::widget_caption();
        config.icon_resource = IDI_SESSION_BOARD;
        // 머릿줄을 아래에 둔 위젯은 위쪽 끝을 움직여 접고 펼친다. 창 배치와 그 크기의 frame을 한 합성에 내야 머릿줄이
        // 한 frame 동안 위로 튀지 않는다.
        config.presentation = luil::win32::window_presentation::layered;
        // 주 창은 위젯이다. 상세 화면은 위젯에서 여는 독립 창이다.
        config.initial_width = session_board::widget_width;
        config.initial_height = session_board::widget_height;
        config.minimum_client_width = 320;
        config.minimum_client_height = 180;
        config.resize_border_thickness = 6;
        config.resize_corner_thickness = 14;
        config.initial_position = options.position;
        // 같은 구성·같은 데이터 폴더의 위젯이 떠 있으면 그 창을 앞으로 부르고 끝낸다. Hook 등록보다 먼저 본다.
        session_board::single_instance instance { options.data_directory };
        if (!instance.acquire())
            return 0;
        auto launch { session_board::prepare_launch(std::move(options)) };
        config.initial_placement = launch.placement;
        session_board::board_driver driver {
            std::move(launch.data_directory),
            launch.open_detail,
            std::move(launch.codex_directory),
            std::move(launch.claude_directory),
            std::move(launch.claude_hooks),
            std::move(launch.codex_hooks),
            std::move(launch.detail_placement_file),
            launch.appearance,
            std::move(launch.appearance_file),
            std::move(launch.antigravity_directory),
        };
        const bool restored { launch.placement.has_value() };
        session_board::board_delegate delegate {
            std::move(launch.placement_file), restored, &instance, std::move(launch.appearance), launch.header_bottom, launch.collapsed, launch.header,
        };
        session_board::board_policy policy {};
        luil::win32::window_environment environment {};
        environment.driver = &driver;
        environment.delegate = &delegate;
        environment.policy = &policy;
        return luil::win32::run_application_window(config, environment);
    }
    catch (...)
    {
        MessageBoxW(nullptr, L"세션 저장 폴더 또는 창을 준비하지 못했습니다.", L"Session Board", MB_OK | MB_ICONERROR);
        return 1;
    }
}
