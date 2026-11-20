#pragma once

#include "core/widget_layout.h"

#include <windows.h>

#include <commctrl.h>

#include <cstdint>
#include <functional>

namespace session_board {
    inline constexpr std::uint32_t toggle_collapse_command { 2 };
    inline constexpr std::uint32_t toggle_pin_command { 3 };
    inline constexpr std::uint32_t backdrop_acrylic_command { 4 };
    inline constexpr std::uint32_t backdrop_transparent_command { 5 };
    // 진하기를 인자의 값으로 둔다 (자석에 붙음, 보조 기술의 값 정하기). 인자는 0~1의 수다.
    inline constexpr std::uint32_t opacity_command { 6 };
    // 진하기를 인자만큼 바꾼다 (끌기, 키).
    inline constexpr std::uint32_t opacity_change_command { 7 };
    inline constexpr std::uint32_t backdrop_blur_command { 8 };
    inline constexpr std::uint32_t header_automatic_command { 9 };
    inline constexpr std::uint32_t header_top_command { 10 };
    inline constexpr std::uint32_t header_bottom_command { 11 };
    // 전체 화면 앱이 뜨면 위젯을 숨길지를 뒤집는다.
    inline constexpr std::uint32_t toggle_fullscreen_hide_command { 12 };
    inline constexpr float widget_default_opacity { 0.35f };
    inline constexpr int widget_width { 400 };
    inline constexpr int widget_height { 560 };
    // 머릿줄은 창 너비 전체를 덮는다. 접은 위젯은 이 높이만 남는다.
    inline constexpr int widget_caption_height { 40 };

    // 목록 영역 뒤를 어떻게 보일지다. 앱 그림의 투명도는 그대로 두고 DWM이 뒤를 합성하는 방식만 바꾼다.
    // 진하기가 100%면 이 값과 관계없이 효과를 끄고 불투명하게 그린다.
    //  - 위젯은 레이어드 창이라 시스템 배경 효과(DWMSBT)가 단색 판이 된다. 흐림 둘은 비공개 accent API로 건다.
    //    그 API가 없는 Windows에서는 둘 다 투명처럼 뒤가 그대로 비친다.
    enum class widget_backdrop
    {
        // 뒤를 흐리고 명암에 맞춘 색 막을 덧씌운다 (accent acrylic).
        acrylic,
        // 뒤가 그대로 비친다.
        transparent,
        // 뒤를 흐리기만 하고 색을 덧씌우지 않는다.
        blur,
    };

    // 진하기가 100%로 보이는 값이다. 표시는 백분율로 반올림하므로 판정도 같은 눈금을 쓴다.
    [[nodiscard]] inline bool fully_opaque(const float opacity) noexcept
    {
        return opacity >= 0.995f;
    }

    // 주 창을 위젯으로 쓴다: 테두리·작업 표시줄 없이 항상 위에 뜨고, 그림의 투명도대로 뒤가 비친다.
    // 상세 화면은 따로 뜨는 독립 창이라 이 창은 위젯 모양에서 바뀌지 않는다.
    class widget_window final
    {
    public:
        widget_window() = default;
        ~widget_window();
        widget_window(const widget_window&) = delete;
        widget_window& operator=(const widget_window&) = delete;
        // 저장한 배치로 연 창이면 `keep_size`를 켠다. luil이 이미 그 크기로 세웠다.
        // `dark`는 지금 앱 테마가 어두운가다. acrylic 색 막을 명암에 맞춘다.
        //  - 머릿줄 위치를 위·아래로 정해 두었으면 저장한 방향보다 그것을 따른다.
        //  - `fullscreen_changed`는 전체 화면 앱에 가려 숨었는가가 바뀔 때 부른다. 참이면 숨었다.
        [[nodiscard]] bool attach(bool keep_size, bool header_bottom, header_placement placement
            , std::function<void()> layout_changed, std::function<bool()> dark, std::function<void(bool)> fullscreen_changed
        );
        void set_backdrop(widget_backdrop backdrop);
        // 위젯이 있는 모니터를 통째로 덮는 앱이 앞에 오면 위젯을 숨길지다. 창을 붙이기 전에는 값만 둔다.
        //  - 최대화한 보통 창과 다른 모니터의 전체 화면 앱은 셈하지 않는다.
        //  - 사용자가 알림 영역에서 숨긴 위젯은 전체 화면이 풀려도 되살리지 않는다.
        void set_hide_on_fullscreen(bool hide);
        // 진하기를 0~1로 다듬어 둔다. 100%에 들어서거나 벗어날 때만 합성을 다시 건다.
        void set_opacity(float opacity);
        void toggle_collapse();
        // 창 사각형은 그대로 두고 머릿줄을 정한 끝으로 옮긴다. 자동이면 지금 방향에서 다시 맞춘다.
        void set_header_placement(header_placement placement);
        void toggle_pin();
        [[nodiscard]] HWND handle() const noexcept;
        [[nodiscard]] bool collapsed() const noexcept;
        [[nodiscard]] bool header_bottom() const noexcept;
        [[nodiscard]] header_placement placement() const noexcept;
        // 마지막으로 맞춘 창 사각형이다. luil이 크기 변경을 새 frame과 함께 내려고 미루는 동안에도 그 목표 자리다.
        [[nodiscard]] RECT bounds() const noexcept;
        [[nodiscard]] int notification_room() const noexcept;
        // 창 왼쪽·오른쪽으로 작업 영역 끝까지 남은 폭(물리 픽셀)이다. 세부 정보 팝업을 띄울 쪽을 고른다.
        [[nodiscard]] int side_room(bool left) const noexcept;
        // 접기 전 높이(물리 픽셀)다. 접힌 채 닫아도 다음 실행은 펼친 크기로 연다.
        [[nodiscard]] int expanded_height() const noexcept;
        [[nodiscard]] bool pinned() const noexcept;
        [[nodiscard]] bool hide_on_fullscreen() const noexcept;
        [[nodiscard]] widget_backdrop backdrop() const noexcept;
        [[nodiscard]] float opacity() const noexcept;

    private:
        // luil이 창 상태가 바뀔 때 DWM 테두리를 자기 값으로 되돌리므로 그 뒤에 다시 건다.
        void apply_composition();
        // 머릿줄 화면 좌표를 두고 작업 영역 안에 창을 맞춘다. 높이는 접기 전 높이다.
        [[nodiscard]] widget_layout fit(const RECT& work, int x, int header_y, int width, int height, int caption) const noexcept;
        void fit_position(WINDOWPOS& position);
        // 항상 위를 켜 두었고 창이 보이는데 OS의 항상 위가 풀렸는가다. 소유한 popup과 함께 내려가면 그렇게 된다.
        [[nodiscard]] bool lost_topmost() const noexcept;
        // 전체 화면 숨김 설정에 맞춰 앞 창 훅을 걸거나 거둔다. 이미 맞으면 아무것도 하지 않는다.
        void watch_fullscreen();
        void unwatch_fullscreen();
        // 앞 창의 프로세스가 바뀌었으면 크기 변화를 지켜볼 프로세스를 그쪽으로 옮긴다.
        void watch_foreground_process();
        // 앞 창이 위젯의 모니터를 덮는지 보고 숨기거나 되살린다.
        void check_fullscreen();
        static void CALLBACK fullscreen_event(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child, DWORD thread, DWORD time);
        static LRESULT CALLBACK subclass(HWND window, UINT message, WPARAM word, LPARAM data, UINT_PTR id, DWORD_PTR reference);
        HWND window_ { nullptr };
        RECT bounds_ {};
        bool collapsed_ { false };
        bool pinned_ { true };
        bool hide_on_fullscreen_ { true };
        // 전체 화면 앱 때문에 이 창이 숨겼는가다. 사용자가 알림 영역에서 숨긴 것과 따로 센다.
        bool hidden_by_fullscreen_ { false };
        HWINEVENTHOOK foreground_hook_ { nullptr };
        HWINEVENTHOOK location_hook_ { nullptr };
        DWORD location_process_ { 0 };
        std::function<void(bool)> fullscreen_changed_ {};
        widget_backdrop backdrop_ { widget_backdrop::acrylic };
        float opacity_ { widget_default_opacity };
        int expanded_height_ { widget_height };
        bool header_bottom_ { false };
        header_placement placement_ { header_placement::automatic };
        bool changing_collapse_ { false };
        bool dragging_caption_ { false };
        POINT drag_offset_ {};
        std::function<void()> layout_changed_ {};
        std::function<bool()> dark_ {};
        // acrylic 색 막을 건 명암이다. 테마가 바뀌면 다시 건다.
        bool tinted_dark_ { true };
    };
} // namespace session_board
