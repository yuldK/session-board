#include "app/widget_window.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <utility>

// macOS 위젯 창이다. 창 모양(테두리 없음·비치는 바탕·둥근 모서리·늘 위·accessory·비활성 hover·저장 자리)은 luil 설정이 세운다.
//  - 셈은 화면 점(point)이고 y가 아래로 느는 좌표(주 화면 왼쪽 위가 원점)다. fit_widget이 Windows와 같은 규칙으로 자리를 고른다.
//  - 머릿줄 끌기는 luil이 게시된 caption으로 가르고 옮긴다. 걸음마다 `moving`이 머릿줄 기준으로 자리와 크기를 맞춘다.
//  - 흐림은 창 내용 맨 아래의 NSVisualEffectView다. 진하기 100%와 투명 배경에서는 숨긴다. luil의 배경 효과에는 색 막 없는 흐림이 없다.
//  - 전체 화면 앱은 macOS에서 따로 된 공간(Space)이다. 숨김을 켜면 위젯이 그 공간에 따라가지 않고, 끄면 모든 공간에 함께 선다.
//    luil의 `all_spaces`는 시작 값뿐이라 실행 중 전환은 이 파일이 한다.
@interface SessionBoardWidgetObserver : NSObject
@property(nonatomic, assign) session_board::widget_window* owner;
@property(nonatomic, copy) void (^moved)(void);
@property(nonatomic, copy) void (^resized)(void);
@end

@implementation SessionBoardWidgetObserver
- (void)windowDidMove:(NSNotification*)notification
{
    static_cast<void>(notification);
    if (self.moved != nil)
        self.moved();
}

- (void)windowDidResize:(NSNotification*)notification
{
    static_cast<void>(notification);
    if (self.resized != nil)
        self.resized();
}
@end

namespace session_board {
    namespace {
        constexpr double widget_minimum_width { 320.0 };
        constexpr double widget_minimum_height { 180.0 };
        constexpr double caption { static_cast<double>(widget_caption_height) };

        // 아래로 느는 화면 좌표의 사각형(점)이다.
        struct screen_box
        {
            double x { 0.0 };
            double y { 0.0 };
            double width { 0.0 };
            double height { 0.0 };
        };

        double primary_height()
        {
            NSArray<NSScreen*>* const screens { [NSScreen screens] };
            return screens.count > 0 ? NSMaxY(screens[0].frame) : 0.0;
        }

        screen_box to_box(const NSRect rect)
        {
            return { NSMinX(rect), primary_height() - NSMaxY(rect), NSWidth(rect), NSHeight(rect) };
        }

        NSRect to_rect(const screen_box& box)
        {
            return NSMakeRect(box.x, primary_height() - box.y - box.height, box.width, box.height);
        }

        // 그 사각형과 가장 많이 겹치는 화면이다. 어디와도 겹치지 않으면 가장 가까운 화면이다.
        NSScreen* screen_for(const NSRect rect)
        {
            NSScreen* best { nil };
            double best_area { -1.0 };
            double best_distance { 0.0 };
            for (NSScreen* const screen in [NSScreen screens])
            {
                const NSRect overlap { NSIntersectionRect(screen.frame, rect) };
                const double area { NSWidth(overlap) * NSHeight(overlap) };
                const double dx { std::max({ NSMinX(screen.frame) - NSMidX(rect), 0.0, NSMidX(rect) - NSMaxX(screen.frame) }) };
                const double dy { std::max({ NSMinY(screen.frame) - NSMidY(rect), 0.0, NSMidY(rect) - NSMaxY(screen.frame) }) };
                const double distance { dx * dx + dy * dy };
                if (area > best_area || (area == best_area && area <= 0.0 && distance < best_distance))
                {
                    best = screen;
                    best_area = area;
                    best_distance = distance;
                }
            }
            return best != nil ? best : [NSScreen mainScreen];
        }

        widget_area work_area(NSScreen* const screen)
        {
            const screen_box work { to_box(screen.visibleFrame) };
            return {
                static_cast<int>(std::lround(work.x)),
                static_cast<int>(std::lround(work.y)),
                static_cast<int>(std::lround(work.x + work.width)),
                static_cast<int>(std::lround(work.y + work.height)),
            };
        }

        int round(const double value)
        {
            return static_cast<int>(std::lround(value));
        }

        double main_scale()
        {
            NSArray<NSScreen*>* const screens { [NSScreen screens] };
            return screens.count > 0 ? screens[0].backingScaleFactor : 1.0;
        }
    } // namespace

    struct widget_window::native_state
    {
        NSWindow* __weak window { nil };
        NSVisualEffectView* effect { nil };
        SessionBoardWidgetObserver* observer { nil };
        id monitor { nil };
        std::function<bool(float, float)> interactive {};
        // 끌기를 시작한 누름에서 창 위 끝부터 머릿줄 위 끝까지의 거리(점)다. luil이 넘기는 끌기 자리는 누를 때의 창 사각형 기준이다.
        double drag_offset { 0.0 };
        // 걸러 낸 두 번 누르기의 뗌도 luil에 넘기지 않는다.
        bool swallow_release { false };
        // 이 창이 창 사각형을 바꾸는 중이다. 그 사이 오는 옮김·크기 알림으로 다시 맞추지 않는다.
        bool fitting { false };
        bool changing_collapse { false };
        // 붙이기를 마쳤다. 그 전에는 창 핸들을 내지 않는다 (delegate가 그것으로 자리 알림을 거른다).
        bool ready { false };
    };

    widget_window::widget_window() = default;

    widget_window::~widget_window()
    {
        if (native_ == nullptr)
            return;
        if (native_->monitor != nil)
            [NSEvent removeMonitor:native_->monitor];
        if (native_->observer != nil)
            [[NSNotificationCenter defaultCenter] removeObserver:native_->observer];
    }

    bool widget_window::attach(const bool keep_size, const bool header_bottom, const header_placement placement, std::function<void()> layout_changed, std::function<bool()> dark,
        std::function<void(bool)> fullscreen_changed, const native_window handle)
    {
        // 저장한 자리와 처음 크기는 luil이 설정(`initial_placement`)으로 세웠다.
        static_cast<void>(keep_size);
        static_cast<void>(fullscreen_changed);
        NSWindow* const window { (__bridge NSWindow*)handle };
        if (window == nil)
            return false;
        native_ = std::make_unique<native_state>();
        native_->window = window;
        placement_ = placement;
        header_bottom_ = placement == header_placement::automatic ? header_bottom : placement == header_placement::bottom;
        layout_changed_ = std::move(layout_changed);
        dark_ = std::move(dark);

        window.hidesOnDeactivate = NO;
        const NSRect frame { window.frame };
        expanded_height_ = NSHeight(frame);
        refit();

        native_->observer = [SessionBoardWidgetObserver new];
        native_->observer.owner = this;
        widget_window* const owner { this };
        native_->observer.moved = ^{
          if (owner->native_ == nullptr || owner->native_->fitting)
              return;
          owner->refit();
          if (owner->layout_changed_)
              owner->layout_changed_();
        };
        native_->observer.resized = ^{
          if (owner->native_ == nullptr || owner->native_->fitting)
              return;
          owner->refit();
        };
        [[NSNotificationCenter defaultCenter] addObserver:native_->observer selector:@selector(windowDidMove:) name:NSWindowDidMoveNotification object:window];
        [[NSNotificationCenter defaultCenter] addObserver:native_->observer selector:@selector(windowDidResize:) name:NSWindowDidResizeNotification object:window];
        [[NSNotificationCenter defaultCenter] addObserver:native_->observer selector:@selector(windowDidMove:) name:NSApplicationDidChangeScreenParametersNotification object:nil];

        // 머릿줄 누름은 luil이 끌기로 받는다. 그 앞에서 끌기의 머릿줄 자리를 들고, 끌기 띠의 두 번 누르기(창 확대)를 거른다.
        native_->monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp
                                                                 handler:^NSEvent*(NSEvent* event) {
                                                                   if (owner->native_ == nullptr || event.window != owner->native_->window)
                                                                       return event;
                                                                   if (event.type == NSEventTypeLeftMouseUp)
                                                                       return std::exchange(owner->native_->swallow_release, false) ? nil : event;
                                                                   if (!owner->header_pressed((__bridge void*)event))
                                                                       return event;
                                                                   owner->native_->swallow_release = true;
                                                                   return nil;
                                                                 }];
        apply_spaces();
        apply_composition();
        native_->ready = true;
        // luil은 이 창을 붙이기 전에 첫 metrics를 알렸다. 그때는 머릿줄 방향을 몰랐으므로 붙인 뒤의 방향·알림 자리를 다시 알린다.
        if (layout_changed_)
            layout_changed_();
        return true;
    }

    void widget_window::set_hit_test(std::function<bool(float x, float y)> interactive)
    {
        if (native_ != nullptr)
            native_->interactive = std::move(interactive);
    }

    bool widget_window::header_pressed(void* const native_event)
    {
        NSEvent* const event { (__bridge NSEvent*)native_event };
        NSWindow* const window { native_->window };
        NSView* const container { window.contentView };
        const NSPoint local { [container convertPoint:event.locationInWindow fromView:nil] };
        const double height { NSHeight(container.bounds) };
        // 아래로 느는 창 안 좌표다.
        const double y { container.isFlipped ? local.y : height - local.y };
        const bool in_header { header_bottom_ ? y >= height - caption : y < caption };
        if (!in_header || local.x < 0.0 || local.x > NSWidth(container.bounds))
            return false;
        const double scale { window.backingScaleFactor };
        if (native_->interactive && native_->interactive(static_cast<float>(local.x * scale), static_cast<float>(y * scale)))
            return false;
        native_->drag_offset = header_bottom_ ? NSHeight(window.frame) - caption : 0.0;
        // Windows의 위젯(WS_POPUP, 확대 단추 없음)은 머릿줄을 두 번 눌러도 확대하지 않는다.
        return event.clickCount >= 2;
    }

    void widget_window::moving(luil::screen_rect& bounds)
    {
        if (native_ == nullptr || native_->window == nil)
            return;
        // 머릿줄이 포인터를 따라가고, 목록은 들어갈 쪽으로 편다 (Windows의 WM_MOVING·WM_WINDOWPOSCHANGING과 같다).
        //  - luil의 자리는 점에 주 화면 배율을 곱한 픽셀이다. 크기를 바꾸는 것은 여기서 창에 바로 건다 (luil은 왼쪽 위만 쓴다).
        const double scale { main_scale() };
        const screen_box box { to_box(native_->window.frame) };
        place(bounds.left / scale, bounds.top / scale + native_->drag_offset, box.width, box.height);
        const screen_box fitted { to_box(native_->window.frame) };
        bounds.left = round(fitted.x * scale);
        bounds.top = round(fitted.y * scale);
        bounds.right = bounds.left + round(fitted.width * scale);
        bounds.bottom = bounds.top + round(fitted.height * scale);
        if (layout_changed_)
            layout_changed_();
    }

    void widget_window::place(const double x, const double header_y, const double width, const double height)
    {
        NSWindow* const window { native_->window };
        const NSRect header_rect { to_rect({ x, header_y, width, caption }) };
        const widget_area work { work_area(screen_for(header_rect)) };
        const int minimum { round(std::min(widget_minimum_height, static_cast<double>(work.bottom - work.top))) };
        const bool fixed { placement_ != header_placement::automatic };
        const int list_height { round(collapsed_ ? expanded_height_ : height) };
        const auto layout { fit_widget(work, round(x), round(header_y), round(width), list_height, round(caption), header_bottom_, fixed, minimum) };
        header_bottom_ = layout.header_bottom;
        const double fitted_header { static_cast<double>(layout.y + (header_bottom_ ? layout.height - round(caption) : 0)) };
        const screen_box target {
            static_cast<double>(layout.x),
            collapsed_ ? fitted_header : static_cast<double>(layout.y),
            static_cast<double>(layout.width),
            collapsed_ ? std::min(caption, static_cast<double>(layout.height)) : static_cast<double>(layout.height),
        };
        if (!collapsed_ && !native_->changing_collapse)
            expanded_height_ = target.height;
        const NSRect frame { to_rect(target) };
        if (NSEqualRects(frame, window.frame))
            return;
        native_->fitting = true;
        [window setFrame:frame display:YES];
        native_->fitting = false;
    }

    void widget_window::refit()
    {
        if (native_ == nullptr || native_->window == nil)
            return;
        const screen_box box { to_box(native_->window.frame) };
        place(box.x, header_bottom_ ? box.y + box.height - caption : box.y, box.width, box.height);
    }

    void widget_window::apply_spaces()
    {
        if (native_ == nullptr || native_->window == nil)
            return;
        // 숨김을 켜면 지금 공간에만 서서 전체 화면 앱의 공간에는 나타나지 않는다. 끄면 모든 공간과 전체 화면 위에 함께 선다.
        NSWindowCollectionBehavior behavior { NSWindowCollectionBehaviorIgnoresCycle };
        behavior |= hide_on_fullscreen_ ? NSWindowCollectionBehaviorManaged : NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
        native_->window.collectionBehavior = behavior;
    }

    void widget_window::set_hide_on_fullscreen(const bool hide)
    {
        hide_on_fullscreen_ = hide;
        apply_spaces();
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
        if (native_ == nullptr || native_->window == nil)
            return;
        NSView* const container { native_->window.contentView };
        const bool blur { !fully_opaque(opacity_) && backdrop_ != widget_backdrop::transparent };
        if (!blur)
        {
            native_->effect.hidden = YES;
            return;
        }
        if (native_->effect == nil)
        {
            native_->effect = [[NSVisualEffectView alloc] initWithFrame:container.bounds];
            native_->effect.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            native_->effect.blendingMode = NSVisualEffectBlendingModeBehindWindow;
            // 위젯은 대개 비활성 창이다. 비활성이어도 흐림을 단색으로 바꾸지 않는다.
            native_->effect.state = NSVisualEffectStateActive;
            [container addSubview:native_->effect positioned:NSWindowBelow relativeTo:nil];
        }
        const bool dark { dark_ && dark_() };
        tinted_dark_ = dark;
        // acrylic은 명암에 맞춘 색 막이 있는 떠 있는 판 재질, 흐림은 색을 덜 얹는 전체 화면 UI 재질이다.
        native_->effect.material = backdrop_ == widget_backdrop::acrylic ? NSVisualEffectMaterialHUDWindow : NSVisualEffectMaterialFullScreenUI;
        native_->effect.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        native_->effect.hidden = NO;
    }

    void widget_window::sync_theme()
    {
        if (dark_ && dark_() != tinted_dark_)
            apply_composition();
    }

    void widget_window::toggle_collapse()
    {
        if (native_ == nullptr || native_->window == nil)
            return;
        NSWindow* const window { native_->window };
        const screen_box box { to_box(window.frame) };
        if (!collapsed_)
            expanded_height_ = box.height;
        const double header_y { header_bottom_ ? box.y + box.height - caption : box.y };
        collapsed_ = !collapsed_;
        // 접힌 동안은 크기를 바꾸지 않는다. 머릿줄 높이만 남긴다. 나머지 모양(최소화 등)은 luil이 세운 그대로 둔다.
        window.styleMask = collapsed_ ? window.styleMask & ~NSWindowStyleMaskResizable : window.styleMask | NSWindowStyleMaskResizable;
        window.contentMinSize = NSMakeSize(widget_minimum_width, collapsed_ ? caption : widget_minimum_height);
        native_->changing_collapse = true;
        place(box.x, header_y, box.width, collapsed_ ? caption : expanded_height_);
        native_->changing_collapse = false;
    }

    void widget_window::set_header_placement(const header_placement placement)
    {
        placement_ = placement;
        if (placement != header_placement::automatic)
            header_bottom_ = placement == header_placement::bottom;
        refit();
        if (layout_changed_)
            layout_changed_();
    }

    void widget_window::toggle_pin()
    {
        // 창 층은 앱 상태가 frame에 싣는 `ui_frame::topmost`로 luil이 옮긴다.
        pinned_ = !pinned_;
    }

    void widget_window::toggle_visible()
    {
        if (visible())
        {
            [native_->window orderOut:nil];
            return;
        }
        show();
    }

    void widget_window::show()
    {
        if (native_ == nullptr || native_->window == nil)
            return;
        [native_->window orderFrontRegardless];
        [NSApp activateIgnoringOtherApps:YES];
    }

    bool widget_window::visible() const noexcept
    {
        return native_ != nullptr && native_->window != nil && native_->window.visible;
    }

    native_window widget_window::handle() const noexcept
    {
        return native_ != nullptr && native_->ready ? (__bridge void*)native_->window : nullptr;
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
        if (native_ == nullptr || native_->window == nil)
            return {};
        NSWindow* const window { native_->window };
        const NSRect content { [window contentRectForFrameRect:window.frame] };
        const float scale { static_cast<float>(window.backingScaleFactor) };
        return { static_cast<float>(NSWidth(content)) * scale, static_cast<float>(NSHeight(content)) * scale, scale };
    }

    int widget_window::notification_room() const noexcept
    {
        if (native_ == nullptr || native_->window == nil)
            return 0;
        NSWindow* const window { native_->window };
        const screen_box box { to_box(window.frame) };
        const widget_area work { work_area(screen_for(window.frame)) };
        const double room { header_bottom_ ? box.y - work.top : work.bottom - (box.y + box.height) };
        return std::max(0, round(room * window.backingScaleFactor));
    }

    int widget_window::side_room(const bool left) const noexcept
    {
        if (native_ == nullptr || native_->window == nil)
            return 0;
        NSWindow* const window { native_->window };
        const screen_box box { to_box(window.frame) };
        const widget_area work { work_area(screen_for(window.frame)) };
        const double room { left ? box.x - work.left : work.right - (box.x + box.width) };
        return std::max(0, round(room * window.backingScaleFactor));
    }

    int widget_window::expanded_height() const noexcept
    {
        // 저장할 자리(luil의 창 배치)와 같은 단위다: 점에 주 화면 배율을 곱한 픽셀.
        return round(expanded_height_ * main_scale());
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
} // namespace session_board
