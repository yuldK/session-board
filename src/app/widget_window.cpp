#include "app/widget_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string_view>
#include <utility>

namespace session_board {
    namespace {
        constexpr UINT_PTR subclass_id { 1 };
        // 전체 화면 감지 훅이 부를 창이다. 위젯 창은 프로세스에 하나다.
        widget_window* fullscreen_owner { nullptr };

        // 그 창이 모니터를 통째로 덮는 전체 화면 앱인가다.
        //  - 최대화한 보통 창은 아니다. 작업 표시줄이 자동 숨김이면 모니터를 다 덮지만 캡션이 있다.
        //  - 바탕 화면과 작업 표시줄, 이 앱의 창(상세 화면)은 셈하지 않는다.
        bool covers_monitor(const HWND window, const RECT& bounds)
        {
            if (window == nullptr
                || IsWindowVisible(window) == FALSE
                || IsIconic(window) != FALSE
                || window == GetShellWindow()
                || window == GetDesktopWindow())
                return false;

            DWORD process_id {};
            GetWindowThreadProcessId(window, &process_id);
            if (process_id == GetCurrentProcessId())
                return false;

            wchar_t class_name[64] {};
            GetClassNameW(window, class_name, static_cast<int>(std::size(class_name)));
            const std::wstring_view name { class_name };
            if (name == L"Progman"
                || name == L"WorkerW"
                || name == L"Shell_TrayWnd"
                || name == L"Shell_SecondaryTrayWnd")
                return false;

            if (IsZoomed(window) != FALSE
                && (GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) == WS_CAPTION)
                return false;

            // 그림자를 뺀 보이는 테두리로 잰다. DWM이 답하지 못하면 창 사각형으로 물러선다.
            RECT box {};
            if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &box, sizeof(box))))
                GetWindowRect(window, &box);
            return box.left <= bounds.left
                && box.top <= bounds.top
                && box.right >= bounds.right
                && box.bottom >= bounds.bottom
                ;
        }
        constexpr int widget_minimum_width { 320 };
        constexpr int widget_minimum_height { 180 };

        BOOL CALLBACK find_main_window(const HWND window, const LPARAM result)
        {
            wchar_t name[80] {};
            GetClassNameW(window, name, static_cast<int>(std::size(name)));
            if (std::wcscmp(name, L"SessionBoard.Main") == 0)
            {
                *reinterpret_cast<HWND*>(result) = window;
                return FALSE;
            }
            return TRUE;
        }

        // 흐림을 거는 Windows 비공개 API다 (user32의 SetWindowCompositionAttribute, WCA_ACCENT_POLICY).
        //  - 레이어드 창에서는 공개 API(DWMWA_SYSTEMBACKDROP_TYPE)가 흐림 없는 단색 판이 되어 Acrylic도 이것으로 건다.
        //  - 모양은 널리 쓰이는 비공개 정의를 따른다. 없는 Windows에서는 함수가 비어 효과 없이 뒤가 비친다.
        constexpr int accent_disabled { 0 };
        constexpr int accent_blur_behind { 3 };
        constexpr int accent_acrylic_blur_behind { 4 };
        constexpr int window_composition_accent_policy { 19 };
        // acrylic 색 막(AABBGGRR)이다. 플래그 0과 이 값이 시스템 Acrylic과 가장 가까운 밝기다 (luil 실측).
        constexpr DWORD acrylic_dark_tint { 0x40202020 };
        constexpr DWORD acrylic_light_tint { 0x40f3f3f3 };

        struct accent_policy
        {
            int state { 0 };
            int flags { 0 };
            DWORD gradient { 0 };
            int animation { 0 };
        };

        struct composition_data
        {
            int attribute { 0 };
            void* data { nullptr };
            SIZE_T size { 0 };
        };

        using set_composition = BOOL(WINAPI*)(HWND, composition_data*);

        set_composition composition_function()
        {
            static const auto function { reinterpret_cast<set_composition>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute")) };
            return function;
        }

        void set_accent(const HWND window, const int state, const DWORD tint = 0)
        {
            const auto function { composition_function() };
            if (function == nullptr)
                return;
            accent_policy policy { .state = state, .gradient = tint };
            composition_data data { .attribute = window_composition_accent_policy, .data = &policy, .size = sizeof(policy) };
            function(window, &data);
        }

        // 풀린 항상 위를 되돌리라고 위젯이 자기 창에 게시하는 메시지다.
        //  - luil이 주 창에서 WM_APP 대역을 쓰므로 등록한 메시지로 받는다. 등록하지 못하면 0이고 그때는 되돌리지 않는다.
        UINT restore_topmost_message()
        {
            static const UINT message { RegisterWindowMessageW(L"SessionBoard.RestoreTopmost.v1") };
            return message;
        }

        // 창 상태가 바뀌어 luil이 DWM 테두리를 다시 거는 메시지들이다.
        bool resets_composition(const UINT message) noexcept
        {
            return message == WM_ACTIVATE || message == WM_SIZE || message == WM_DPICHANGED || message == WM_DWMCOMPOSITIONCHANGED || message == WM_THEMECHANGED || message == WM_SETTINGCHANGE;
        }
    } // namespace

    widget_window::widget_window() = default;

    widget_window::~widget_window()
    {
        unwatch_fullscreen();
        if (window_ != nullptr)
            RemoveWindowSubclass(window_, subclass, subclass_id);
    }

    bool widget_window::attach(const bool keep_size, const bool header_bottom, const header_placement placement
        , std::function<void()> layout_changed, std::function<bool()> dark, std::function<void(bool)> fullscreen_changed
        , const native_window, const luil::win32::window_placement*
    )
    {
        EnumThreadWindows(GetCurrentThreadId(), find_main_window, reinterpret_cast<LPARAM>(&window_));
        if (window_ == nullptr)
            return false;
        if (!SetWindowSubclass(window_, subclass, subclass_id, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        placement_ = placement;
        header_bottom_ = placement == header_placement::automatic ? header_bottom : placement == header_placement::bottom;
        layout_changed_ = std::move(layout_changed);
        dark_ = std::move(dark);
        fullscreen_changed_ = std::move(fullscreen_changed);
        tinted_dark_ = dark_ && dark_();
        GetWindowRect(window_, &bounds_);
        const LONG_PTR visible { GetWindowLongPtrW(window_, GWL_STYLE) & WS_VISIBLE };
        SetWindowLongPtrW(window_, GWL_STYLE, WS_POPUP | WS_THICKFRAME | visible);
        // 레이어드 표시는 luil이 세운 WS_EX_LAYERED에 기댄다. 그것은 남긴다.
        const LONG_PTR extended { GetWindowLongPtrW(window_, GWL_EXSTYLE) };
        SetWindowLongPtrW(window_, GWL_EXSTYLE, (extended & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW);
        const DWM_WINDOW_CORNER_PREFERENCE corner { DWMWCP_ROUND };
        DwmSetWindowAttribute(window_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        const UINT dpi { GetDpiForWindow(window_) };
        const UINT size_flag { keep_size ? static_cast<UINT>(SWP_NOSIZE) : 0u };
        SetWindowPos(
            window_, HWND_TOPMOST, 0, 0, MulDiv(widget_width, static_cast<int>(dpi), 96), MulDiv(widget_height, static_cast<int>(dpi), 96), SWP_NOMOVE | SWP_NOACTIVATE | SWP_FRAMECHANGED | size_flag);
        apply_composition();
        // 이미 전체 화면 앱이 앞에 있는 채로 뜨면 처음부터 숨는다.
        watch_fullscreen();
        return true;
    }

    void widget_window::set_hide_on_fullscreen(const bool hide)
    {
        hide_on_fullscreen_ = hide;
        if (window_ == nullptr)
            return;

        // 켜고 끈 것이 바로 반영되게 훅을 맞추고 다시 판정한다. 끄면 숨겨 둔 위젯이 여기서 되살아난다.
        watch_fullscreen();
        check_fullscreen();
    }

    void widget_window::watch_fullscreen()
    {
        // 숨기지 않기로 했으면 지켜볼 것이 없다. 앞 창이 바뀔 때마다 깨어나지 않게 훅을 거둔다.
        if (!hide_on_fullscreen_)
        {
            unwatch_fullscreen();
            return;
        }
        if (fullscreen_owner != nullptr)
            return;

        fullscreen_owner = this;
        // 이 thread의 메시지 루프로 받는다 (OUTOFCONTEXT). 앞 창이 바뀔 때만 깨어난다.
        foreground_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, fullscreen_event, 0, 0
            , WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
        );
        watch_foreground_process();
        check_fullscreen();
    }

    void widget_window::unwatch_fullscreen()
    {
        if (fullscreen_owner != this)
            return;

        if (foreground_hook_ != nullptr)
            UnhookWinEvent(std::exchange(foreground_hook_, nullptr));
        if (location_hook_ != nullptr)
            UnhookWinEvent(std::exchange(location_hook_, nullptr));
        location_process_ = 0;
        fullscreen_owner = nullptr;
    }

    void widget_window::watch_foreground_process()
    {
        // 브라우저의 F11처럼 앞 창이 바뀌지 않고 전체 화면이 되는 경우가 있어 앞 창의 크기 변화도 본다.
        // 모든 프로세스의 위치 변화를 받으면 가만히 있는 동안에도 자주 깨어나므로 앞 창의 프로세스만 본다.
        DWORD process_id {};
        if (const HWND foreground { GetForegroundWindow() }; foreground != nullptr)
            GetWindowThreadProcessId(foreground, &process_id);
        if (process_id == location_process_)
            return;

        if (location_hook_ != nullptr)
            UnhookWinEvent(std::exchange(location_hook_, nullptr));
        location_process_ = process_id;
        if (process_id == 0
            || process_id == GetCurrentProcessId())
            return;

        location_hook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, fullscreen_event, process_id, 0
            , WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
        );
    }

    void widget_window::check_fullscreen()
    {
        if (window_ == nullptr)
            return;

        // 위젯이 있는 모니터를 덮을 때만 숨는다. 다른 모니터의 전체 화면 앱 때문에 숨지는 않는다.
        bool covered { false };
        if (hide_on_fullscreen_)
        {
            MONITORINFO monitor { .cbSize = sizeof(monitor) };
            covered = GetMonitorInfoW(MonitorFromRect(&bounds_, MONITOR_DEFAULTTONEAREST), &monitor) != FALSE
                && covers_monitor(GetForegroundWindow(), monitor.rcMonitor)
                ;
        }
        if (covered)
        {
            // 보이지 않으면 이미 숨겼거나 사용자가 알림 영역에서 숨긴 것이다. 뒤쪽이면 전체 화면이 풀려도 되살리지 않는다.
            if (IsWindowVisible(window_) == FALSE)
                return;

            hidden_by_fullscreen_ = true;
            ShowWindow(window_, SW_HIDE);
            if (fullscreen_changed_)
                fullscreen_changed_(true);
            return;
        }
        if (!hidden_by_fullscreen_)
            return;

        // 숨기기 전의 자리와 항상 위는 창에 그대로 남아 있다. 앞 창을 빼앗지 않고 보이기만 한다.
        hidden_by_fullscreen_ = false;
        if (IsWindowVisible(window_) == FALSE)
            ShowWindow(window_, SW_SHOWNA);
        if (fullscreen_changed_)
            fullscreen_changed_(false);
    }

    void CALLBACK widget_window::fullscreen_event(const HWINEVENTHOOK, const DWORD event, const HWND window, const LONG object, const LONG child, const DWORD, const DWORD)
    {
        auto* const owner { fullscreen_owner };
        if (owner == nullptr)
            return;

        if (event == EVENT_SYSTEM_FOREGROUND)
        {
            owner->watch_foreground_process();
            owner->check_fullscreen();
            return;
        }
        if (object == OBJID_WINDOW
            && child == CHILDID_SELF
            && window == GetForegroundWindow())
            owner->check_fullscreen();
    }

    void widget_window::set_backdrop(const widget_backdrop backdrop)
    {
        backdrop_ = backdrop;
        apply_composition();
    }

    void widget_window::set_opacity(const float opacity)
    {
        const bool was_opaque { fully_opaque(opacity_) };
        opacity_ = std::clamp(opacity, 0.0f, 1.0f);
        if (was_opaque != fully_opaque(opacity_))
            apply_composition();
    }

    void widget_window::apply_composition()
    {
        if (window_ == nullptr)
            return;
        // 레이어드 창은 그림의 알파대로 뒤와 섞이므로 투명은 따로 걸 것이 없다. 흐림만 accent로 깐다.
        //  - 100%면 비칠 자리가 없으므로 흐림도 끈다. DWM이 뒤를 읽어 섞지 않는다.
        //  - 흐림 판은 그림의 알파와 관계없이 창 사각형 전체에 깔리고, 모서리는 luil이 건 둥근 모서리가 깎는다.
        const bool opaque { fully_opaque(opacity_) };
        tinted_dark_ = dark_ && dark_();
        int accent { accent_disabled };
        if (!opaque && backdrop_ == widget_backdrop::acrylic)
            accent = accent_acrylic_blur_behind;
        else if (!opaque && backdrop_ == widget_backdrop::blur)
            accent = accent_blur_behind;
        set_accent(window_, accent, accent == accent_acrylic_blur_behind ? (tinted_dark_ ? acrylic_dark_tint : acrylic_light_tint) : 0);
        // 비치는 가장자리에 OS 테두리 선이 남지 않게 한다.
        const COLORREF border { DWMWA_COLOR_NONE };
        DwmSetWindowAttribute(window_, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }

    void widget_window::toggle_collapse()
    {
        // luil이 크기 변경을 새 frame과 함께 내려고 미루는 동안에는 창 사각형이 아직 옛 자리다. 목표 자리에서 셈한다.
        const RECT box { bounds_ };
        if (!collapsed_)
            expanded_height_ = box.bottom - box.top;
        const int caption { MulDiv(widget_caption_height, static_cast<int>(GetDpiForWindow(window_)), 96) };
        const int header_y { header_bottom_ ? box.bottom - caption : box.top };
        MONITORINFO monitor { .cbSize = sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromRect(&box, MONITOR_DEFAULTTONEAREST), &monitor))
            return;
        collapsed_ = !collapsed_;
        const int height { collapsed_ ? caption : expanded_height_ };
        const auto& work { monitor.rcWork };
        const auto layout { fit(work, box.left, header_y, box.right - box.left, collapsed_ ? expanded_height_ : height, caption) };
        header_bottom_ = layout.header_bottom;
        const int target_height { collapsed_ ? caption : layout.height };
        const int target_y { collapsed_ && header_bottom_ ? layout.y + layout.height - caption : layout.y };
        // 레이어드 표시라 luil이 이 크기의 tree가 올 때까지 미뤘다가 그 frame과 한 번에 낸다. 접힘 상태는 그 크기의
        // metrics에 함께 실리므로 새 크기의 첫 tree가 새 상태도 담는다.
        changing_collapse_ = true;
        SetWindowPos(window_, nullptr, layout.x, target_y, layout.width, target_height, SWP_NOACTIVATE | SWP_NOZORDER);
        changing_collapse_ = false;
    }

    widget_layout widget_window::fit(const RECT& work, const int x, const int header_y, const int width, const int height, const int caption) const noexcept
    {
        const int minimum { MulDiv(widget_minimum_height, static_cast<int>(GetDpiForWindow(window_)), 96) };
        return fit_widget({ work.left, work.top, work.right, work.bottom }, x, header_y, width, height, caption, header_bottom_, placement_ != header_placement::automatic, minimum);
    }

    void widget_window::fit_position(WINDOWPOS& position)
    {
        const RECT box { bounds_ };
        const bool moving { (position.flags & SWP_NOMOVE) == 0 };
        const bool sizing { (position.flags & SWP_NOSIZE) == 0 };
        if (!moving && !sizing)
            return;
        const int width { sizing ? position.cx : box.right - box.left };
        const int height { sizing ? position.cy : box.bottom - box.top };
        const int caption { MulDiv(widget_caption_height, static_cast<int>(GetDpiForWindow(window_)), 96) };
        const int x { moving ? position.x : box.left };
        const int y { moving ? position.y : box.top };
        const int header_y { header_bottom_ ? y + height - caption : y };
        const RECT header { x, header_y, x + width, header_y + caption };
        MONITORINFO monitor { .cbSize = sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromRect(&header, MONITOR_DEFAULTTONEAREST), &monitor))
            return;
        const auto& work { monitor.rcWork };
        const auto layout { fit(work, x, header_y, width, collapsed_ ? expanded_height_ : height, caption) };
        header_bottom_ = layout.header_bottom;
        const int fitted_header { layout.y + (header_bottom_ ? layout.height - caption : 0) };
        position.x = layout.x;
        position.y = collapsed_ ? fitted_header : layout.y;
        position.cx = layout.width;
        position.cy = collapsed_ ? std::min(caption, layout.height) : layout.height;
        position.flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
        if (!changing_collapse_)
            expanded_height_ = layout.height;
        bounds_ = { position.x, position.y, position.x + position.cx, position.y + position.cy };
    }

    void widget_window::set_header_placement(const header_placement placement)
    {
        placement_ = placement;
        if (placement != header_placement::automatic)
            header_bottom_ = placement == header_placement::bottom;
        // 같은 사각형으로 다시 맞추면 바뀐 끝에 머릿줄을 두고 목록을 반대쪽으로 편다. 접혀 있으면 머릿줄 자리가 그대로다.
        const RECT box { bounds_ };
        SetWindowPos(window_, nullptr, box.left, box.top, box.right - box.left, box.bottom - box.top, SWP_NOZORDER | SWP_NOACTIVATE);
        // 사각형이 그대로면 옮김 알림이 오지 않는다. 머릿줄 방향이 바뀐 것은 여기서 알린다.
        if (layout_changed_)
            layout_changed_();
    }

    void widget_window::toggle_pin()
    {
        pinned_ = !pinned_;
        SetWindowPos(window_, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    bool widget_window::lost_topmost() const noexcept
    {
        return pinned_ && IsWindowVisible(window_) != FALSE && (GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;
    }

    void widget_window::toggle_visible()
    {
        if (visible())
        {
            ShowWindow(window_, SW_HIDE);
            return;
        }
        show();
    }

    void widget_window::show()
    {
        ShowWindow(window_, IsIconic(window_) != FALSE ? SW_RESTORE : SW_SHOWNA);
        SetForegroundWindow(window_);
    }

    bool widget_window::visible() const noexcept
    {
        return window_ != nullptr && IsWindowVisible(window_) != FALSE && IsIconic(window_) == FALSE;
    }

    native_window widget_window::handle() const noexcept
    {
        return window_;
    }

    bool widget_window::collapsed() const noexcept
    {
        return collapsed_;
    }

    bool widget_window::header_bottom() const noexcept
    {
        return header_bottom_;
    }

    header_placement widget_window::placement() const noexcept
    {
        return placement_;
    }

    widget_pixel_size widget_window::pixel_size() const noexcept
    {
        const float scale { window_ != nullptr ? static_cast<float>(GetDpiForWindow(window_)) / 96.0f : 1.0f };
        return { static_cast<float>(bounds_.right - bounds_.left), static_cast<float>(bounds_.bottom - bounds_.top), scale };
    }

    int widget_window::notification_room() const noexcept
    {
        const RECT box { bounds_ };
        MONITORINFO monitor { .cbSize = sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromRect(&box, MONITOR_DEFAULTTONEAREST), &monitor))
            return 0;
        return std::max(0L, header_bottom_ ? box.top - monitor.rcWork.top : monitor.rcWork.bottom - box.bottom);
    }

    int widget_window::side_room(const bool left) const noexcept
    {
        const RECT box { bounds_ };
        MONITORINFO monitor { .cbSize = sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromRect(&box, MONITOR_DEFAULTTONEAREST), &monitor))
            return 0;
        return std::max(0L, left ? box.left - monitor.rcWork.left : monitor.rcWork.right - box.right);
    }

    int widget_window::expanded_height() const noexcept
    {
        return expanded_height_;
    }

    bool widget_window::pinned() const noexcept
    {
        return pinned_;
    }

    bool widget_window::hide_on_fullscreen() const noexcept
    {
        return hide_on_fullscreen_;
    }

    widget_backdrop widget_window::backdrop() const noexcept
    {
        return backdrop_;
    }

    float widget_window::opacity() const noexcept
    {
        return opacity_;
    }

    LRESULT CALLBACK widget_window::subclass(const HWND window, const UINT message, const WPARAM word, const LPARAM data, const UINT_PTR id, const DWORD_PTR reference)
    {
        auto* const state { reinterpret_cast<widget_window*>(reference) };
        if (message == WM_NCDESTROY)
        {
            state->unwatch_fullscreen();
            RemoveWindowSubclass(window, subclass, id);
            state->window_ = nullptr;
            return DefSubclassProc(window, message, word, data);
        }
        const UINT restore_topmost { restore_topmost_message() };
        if (restore_topmost != 0 && message == restore_topmost)
        {
            // 게시한 뒤 사용자가 항상 위를 껐거나 이미 되돌아왔으면 건드리지 않는다. 자리·크기·활성 창은 그대로 둔다.
            if (state->lost_topmost())
                SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return 0;
        }
        const int dpi { static_cast<int>(GetDpiForWindow(window)) };
        if (message == WM_NCCALCSIZE)
            return 0;
        // DWM은 비활성 창의 Acrylic을 단색 판으로 바꾼다. 위젯은 대개 비활성이므로 늘 활성으로 알린다.
        // lParam -1은 비클라이언트 영역을 다시 그리지 않게 한다.
        if (message == WM_NCACTIVATE)
            return DefWindowProcW(window, message, TRUE, -1);
        if (message == WM_GETMINMAXINFO)
        {
            const LRESULT result { DefSubclassProc(window, message, word, data) };
            auto* const limits { reinterpret_cast<MINMAXINFO*>(data) };
            const int minimum_height { state->collapsed_ ? widget_caption_height : widget_minimum_height };
            limits->ptMinTrackSize = { MulDiv(widget_minimum_width, dpi, 96), MulDiv(minimum_height, dpi, 96) };
            MONITORINFO monitor { .cbSize = sizeof(monitor) };
            if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                limits->ptMaxTrackSize = { monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top };
                limits->ptMinTrackSize.x = std::min(limits->ptMinTrackSize.x, limits->ptMaxTrackSize.x);
                limits->ptMinTrackSize.y = std::min(limits->ptMinTrackSize.y, limits->ptMaxTrackSize.y);
            }
            return result;
        }
        if (message == WM_WINDOWPOSCHANGING)
            state->fit_position(*reinterpret_cast<WINDOWPOS*>(data));
        if (message == WM_NCLBUTTONDOWN && word == HTCAPTION)
        {
            RECT box {};
            GetWindowRect(window, &box);
            POINT cursor {};
            GetCursorPos(&cursor);
            const int caption { MulDiv(widget_caption_height, dpi, 96) };
            state->drag_offset_ = { cursor.x - box.left, cursor.y - (state->header_bottom_ ? box.bottom - caption : box.top) };
            state->dragging_caption_ = true;
            const LRESULT result { DefSubclassProc(window, message, word, data) };
            state->dragging_caption_ = false;
            return result;
        }
        if (message == WM_MOVING && state->dragging_caption_)
        {
            auto& box { *reinterpret_cast<RECT*>(data) };
            POINT cursor {};
            GetCursorPos(&cursor);
            const int width { box.right - box.left };
            const int height { box.bottom - box.top };
            const int caption { MulDiv(widget_caption_height, dpi, 96) };
            box.left = cursor.x - state->drag_offset_.x;
            box.top = cursor.y - state->drag_offset_.y - (state->header_bottom_ ? height - caption : 0);
            box.right = box.left + width;
            box.bottom = box.top + height;
        }
        if (message == WM_NCHITTEST && state->collapsed_)
        {
            // 끌기·단추 판정은 게시된 캡션 tree를 따르는 luil에 맡긴다. 접힌 동안은 크기 조절만 막는다.
            const LRESULT hit { DefSubclassProc(window, message, word, data) };
            return hit >= HTLEFT && hit <= HTBOTTOMRIGHT ? HTCLIENT : hit;
        }
        const LRESULT result { DefSubclassProc(window, message, word, data) };
        // 자리만 옮긴 배치는 OS가 바로 옮기므로 머릿줄 방향·알림 자리를 여기서 알린다.
        // 크기가 바뀌는 배치는 luil이 미루며 그 크기의 metrics를 알린다. 그때 여기 오는 것은 옮기지 않은 알림이다.
        if (message == WM_WINDOWPOSCHANGED && state->layout_changed_ && (reinterpret_cast<const WINDOWPOS*>(data)->flags & SWP_NOMOVE) == 0)
            state->layout_changed_();
        // 위젯이 소유한 popup(알림 카드·세부 정보·설정 판)이 일반 창 뒤로 내려가면 Windows가 위젯도 함께 내려 항상 위가 풀린다.
        // 같은 배치에서 여러 창이 통지를 받으므로 그 변경이 끝난 뒤에 되돌린다 (luil 도킹 표면과 같은 길이다).
        if (message == WM_WINDOWPOSCHANGED && restore_topmost != 0 && state->lost_topmost())
            PostMessageW(window, restore_topmost, 0, 0);
        if (message == WM_DISPLAYCHANGE || message == WM_SETTINGCHANGE)
        {
            const RECT box { state->bounds_ };
            SetWindowPos(window, nullptr, box.left, box.top, box.right - box.left, box.bottom - box.top, SWP_NOZORDER | SWP_NOACTIVATE);
            // 해상도나 모니터 배치가 바뀌면 같은 앞 창이 모니터를 덮는지도 달라진다.
            state->check_fullscreen();
        }
        // 전체 화면 때문에 숨긴 위젯을 사용자가 알림 영역에서 다시 불렀다. 그 뒤로는 사용자가 보인 창으로 다룬다.
        //  - 전체 화면 앱으로 돌아가면 앞 창이 바뀌므로 그때 다시 숨는다.
        if (message == WM_SHOWWINDOW && word != FALSE && std::exchange(state->hidden_by_fullscreen_, false) && state->fullscreen_changed_)
            state->fullscreen_changed_(false);
        // 테마 변경은 luil이 새 frame을 그리며 반영한다. 명암이 바뀌었으면 acrylic 색 막과 테두리를 다시 건다.
        if (resets_composition(message) || (message == WM_PAINT && state->dark_ && state->dark_() != state->tinted_dark_))
            state->apply_composition();
        return result;
    }
} // namespace session_board
