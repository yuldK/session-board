#pragma once

#include "app/widget_window.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <functional>
#include <memory>

namespace session_board {
    // 알림 영역의 아이콘이다. 위젯은 작업 표시줄에 서지 않으므로 숨긴 위젯을 다시 부르고 앱을 끝낼 자리가 여기다.
    //  - 아이콘을 누르면 위젯을 숨기거나 보인다. 오른쪽 단추·메뉴 키는 메뉴를 연다.
    //  - 등록에 실패해도 위젯은 그대로 돈다. 탐색기가 다시 뜨면 다시 등록한다.
    //  - macOS(tray_icon_macos.mm)는 메뉴 막대 상태 항목이다. 누르면 같은 메뉴가 열리고, 메뉴의 첫 항목이 위젯을 숨기거나 보인다.
#ifdef _WIN32
    class tray_icon final
    {
    public:
        tray_icon() = default;
        ~tray_icon();
        tray_icon(const tray_icon&) = delete;
        tray_icon& operator=(const tray_icon&) = delete;
        // 위젯 창의 메시지로 아이콘 알림을 받는다. `open_detail`·`open_licenses`는 메뉴의 상세 화면·라이선스 항목이 UI thread에서 부른다.
        void attach(HWND window, std::function<void()> open_detail, std::function<void()> open_licenses);

    private:
        void add() noexcept;
        void remove() noexcept;
        void toggle_widget() const;
        void show_menu(POINT anchor);
        static LRESULT CALLBACK subclass(HWND window, UINT message, WPARAM word, LPARAM data, UINT_PTR id, DWORD_PTR reference);
        HWND window_ { nullptr };
        HICON icon_ { nullptr };
        UINT callback_message_ { 0 };
        UINT created_message_ { 0 };
        bool added_ { false };
        // 창을 닫기 시작했으면 탐색기가 다시 떠도 아이콘을 되살리지 않는다.
        bool closing_ { false };
        std::function<void()> open_detail_ {};
        std::function<void()> open_licenses_ {};
    };
#else
    class tray_icon final
    {
    public:
        tray_icon();
        ~tray_icon();
        tray_icon(const tray_icon&) = delete;
        tray_icon& operator=(const tray_icon&) = delete;
        // `window`는 위젯 창(`NSWindow*`)이다. 메뉴의 종료는 그 창의 닫힘으로 앱을 끝낸다 (위젯 닫기 단추와 같다).
        void attach(native_window window, std::function<void()> open_detail, std::function<void()> open_licenses);

    private:
        struct native_state;
        std::unique_ptr<native_state> native_ {};
    };
#endif
} // namespace session_board
