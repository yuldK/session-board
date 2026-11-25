#include "app/board_app.h"
#include "app/launch.h"
#include "core/hook_command.h"

#include "luil/macos/macos_app.h"

#import <AppKit/AppKit.h>

#include <iostream>
#include <utility>

// macOS 진입점이다. 앱 쪽 절반(board_app)은 Windows와 같은 파일이고, 창은 luil의 AppKit host가 세운다.
//  - 주 창은 위젯이다. 테두리 없는 비치는 도구 창은 host 설정이 세우고, board_delegate의 위젯 창(widget_window_macos.mm)이 머릿줄 기준 끌기·접기·흐림을 더한다.
//  - 상세 화면(보조 창)도 Windows처럼 앱이 caption을 그린다. macOS host는 caption을 그리는가를 창마다 가르지 않는다.
int main(const int argc, const char* const* const argv)
{
    const auto arguments { luil::macos::command_line_arguments(argc, argv) };
    // Hook으로 불리면 창을 만들지 않고 이벤트 하나만 저장한다. 도구 호출마다 불리므로 단일 실행·AppKit 준비보다 먼저 가른다.
    if (arguments.size() > 1 && arguments[1] == session_board::hook_argument)
        return session_board::run_hook_command({ arguments.begin() + 2, arguments.end() }, std::cin, std::cout, std::cerr);
    try
    {
        auto options { session_board::parse_launch_options(arguments) };
        // 같은 구성·같은 데이터 폴더의 위젯이 떠 있으면 그 창을 앞으로 부르고 끝낸다. Hook 등록보다 먼저 본다.
        session_board::single_instance instance { options.data_directory };
        if (!instance.acquire())
            return 0;
        auto launch { session_board::prepare_launch(std::move(options)) };
        luil::macos::application_config config {};
        config.title = u8"Session Board";
        config.initial_width = session_board::widget_width;
        config.initial_height = session_board::widget_height;
        config.minimum_width = 320;
        config.minimum_height = 180;
        // 저장한 자리(펼친 크기)로 연다. 화면 밖이거나 깨진 자리는 host가 걸러 처음 크기로 연다.
        config.initial_placement = launch.placement;
        config.borderless = true;
        config.presentation = luil::win32::window_presentation::layered;
        config.corner_radius = 10.0f;
        // 항상 위로 시작한다. 실행 중에는 앱 상태가 `ui_frame::topmost`로 옮긴다.
        config.topmost = true;
        // 전체 화면 숨김을 끈 실행은 처음부터 모든 공간에 선다. 실행 중 전환은 위젯 창이 한다.
        config.all_spaces = !launch.appearance.hide_on_fullscreen;
        // Dock과 앱 전환기에 서지 않는다 (Windows의 도구 창). 번들의 LSUIElement와 같은 값이다.
        config.activation = luil::macos::activation_policy::accessory;
        // 위젯은 대개 뒤에 있으므로 앱이 앞에 있지 않아도 hover를 받는다.
        config.inactive_hover = true;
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
            std::move(launch.placement_file), restored, &instance, std::move(launch.appearance), launch.header_bottom, launch.collapsed, launch.header, std::move(launch.placement),
        };
        session_board::board_policy policy {};
        luil::macos::application_environment environment {};
        environment.driver = &driver;
        environment.delegate = &delegate;
        environment.policy = &policy;
        environment.instance = instance.instance();
        return luil::macos::run_application(config, environment);
    }
    catch (...)
    {
        @autoreleasepool
        {
            [NSApplication sharedApplication];
            NSAlert* const alert { [NSAlert new] };
            alert.messageText = @"Session Board";
            alert.informativeText = @"세션 저장 폴더 또는 창을 준비하지 못했습니다.";
            alert.alertStyle = NSAlertStyleCritical;
            [alert runModal];
        }
        return 1;
    }
}
