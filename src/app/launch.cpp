#include "app/launch.h"

#include "app/single_instance.h"
#include "core/antigravity_monitor.h"
#include "core/claude_monitor.h"
#include "core/codex_monitor.h"
#include "core/store.h"

#include <string_view>
#include <utility>

namespace session_board {
    launch_options parse_launch_options(const std::vector<std::u8string>& arguments)
    {
        launch_options options {};
        options.data_directory = default_data_directory();
        options.codex_directory = default_codex_directory();
        options.claude_directory = default_claude_directory();
        options.antigravity_directory = default_antigravity_directory();
        for (std::size_t index { 1 }; index < arguments.size(); ++index)
        {
            const auto& argument { arguments[index] };
            if (argument == u8"--data-dir" && index + 1 < arguments.size())
            {
                options.data_directory = std::filesystem::path { arguments[++index] };
                options.custom_data = true;
            }
            else if (argument == u8"--codex-home" && index + 1 < arguments.size())
            {
                options.codex_directory = std::filesystem::path { arguments[++index] };
                options.custom_codex = true;
            }
            else if (argument == u8"--no-codex-discovery")
                options.codex_discovery = false;
            else if (argument == u8"--no-codex-hooks")
                options.codex_hooks = false;
            else if (argument == u8"--claude-home" && index + 1 < arguments.size())
            {
                options.claude_directory = std::filesystem::path { arguments[++index] };
                options.custom_claude = true;
            }
            else if (argument == u8"--no-claude-discovery")
                options.claude_discovery = false;
            else if (argument == u8"--no-claude-hooks")
                options.claude_hooks = false;
            else if (argument == u8"--antigravity-home" && index + 1 < arguments.size())
            {
                options.antigravity_directory = std::filesystem::path { arguments[++index] };
                options.custom_antigravity = true;
            }
            else if (argument == u8"--no-antigravity-discovery")
                options.antigravity_discovery = false;
            else if (argument == u8"--detail")
                options.open_detail = true;
            // 예전 실행 인자다. 이제 위젯이 기본이라 하는 일이 없다.
            else if (argument == u8"--compact")
                continue;
            else if (argument.starts_with(u8"--position="))
                options.position = luil::win32::parse_window_position(std::u8string_view { argument }.substr(11));
        }
        return options;
    }

    launch_state prepare_launch(launch_options options)
    {
        launch_state state {};
        state.open_detail = options.open_detail;
        // 테스트 데이터로 연 실행은 사용자의 위젯 자리를 바꾸지 않는다. `--position`을 주면 저장한 자리보다 앞선다.
        if (!options.custom_data)
        {
            const std::wstring flavor { build_flavor() };
            const auto parent { options.data_directory.parent_path() };
            state.placement_file = parent / (L"widget-" + flavor + L".json");
            state.detail_placement_file = parent / (L"detail-" + flavor + L".json");
            state.appearance_file = parent / (L"appearance-" + flavor + L".json");
            state.appearance = load_widget_appearance(state.appearance_file);
        }
        if (!state.placement_file.empty() && !options.position.has_value())
            state.placement = load_window_placement(state.placement_file);
        if (options.codex_hooks && options.codex_discovery && !options.custom_data && !options.custom_codex && !options.codex_directory.empty())
            try
            {
                state.codex_hooks = ensure_codex_hooks(options.codex_directory / L"hooks.json", app_executable(), default_hook_install_directory());
            }
            catch (...)
            {
                state.codex_hooks = codex_hook_result { .error = "Codex Hook 설치 위치를 찾지 못했습니다." };
            }
        if (!options.codex_discovery || (options.custom_data && !options.custom_codex))
            options.codex_directory.clear();
        // 테스트용 데이터·Claude 홈을 지정한 실행은 사용자의 실제 Claude 설정을 바꾸지 않는다.
        if (options.claude_hooks && options.claude_discovery && !options.custom_data && !options.custom_claude && !options.claude_directory.empty())
            try
            {
                state.claude_hooks = ensure_claude_hooks(options.claude_directory / L"settings.json", app_executable(), default_hook_install_directory());
            }
            catch (...)
            {
                state.claude_hooks = claude_hook_result { .error = "Claude Hook 설치 위치를 찾지 못했습니다." };
            }
        if (!options.claude_discovery || (options.custom_data && !options.custom_claude))
            options.claude_directory.clear();
        // Antigravity는 아직 Hook을 등록하지 않고 로컬 기록만 읽는다. 테스트 데이터로 연 실행은 지정한 홈만 읽는다.
        if (!options.antigravity_discovery || (options.custom_data && !options.custom_antigravity))
            options.antigravity_directory.clear();
        state.header_bottom = state.placement.has_value() && load_widget_header_bottom(state.placement_file);
        state.collapsed = state.placement.has_value() && load_widget_collapsed(state.placement_file);
        state.header = load_widget_header_placement(state.placement_file);
        state.data_directory = std::move(options.data_directory);
        state.codex_directory = std::move(options.codex_directory);
        state.claude_directory = std::move(options.claude_directory);
        state.antigravity_directory = std::move(options.antigravity_directory);
        return state;
    }
} // namespace session_board
