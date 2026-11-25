#include "app/tray_icon.h"

#include "app/single_instance.h"

#import <AppKit/AppKit.h>

// 메뉴 막대 상태 항목이다. 위젯은 Dock에 서지 않으므로(LSUIElement) 숨긴 위젯을 다시 부르고 앱을 끝낼 자리가 여기다.
//  - 누르면 메뉴가 열린다 (macOS 메뉴 막대 항목의 관례). 첫 항목이 위젯을 숨기거나 보인다.
//  - 메뉴의 글은 열 때마다 위젯이 보이는지에 맞춘다.
@interface SessionBoardTrayTarget : NSObject <NSMenuDelegate>
@property(nonatomic, weak) NSWindow* window;
@property(nonatomic, strong) NSMenuItem* toggle;
@property(nonatomic, copy) void (^detail)(void);
@property(nonatomic, copy) void (^licenses)(void);
@end

@implementation SessionBoardTrayTarget
- (void)menuNeedsUpdate:(NSMenu*)menu
{
    static_cast<void>(menu);
    self.toggle.title = self.window != nil && self.window.visible ? @"위젯 숨기기" : @"위젯 보이기";
}

- (void)toggleWidget:(id)sender
{
    static_cast<void>(sender);
    NSWindow* const window { self.window };
    if (window == nil)
        return;
    if (window.visible)
        [window orderOut:nil];
    else
    {
        [window orderFrontRegardless];
        [NSApp activateIgnoringOtherApps:YES];
    }
}

- (void)openDetail:(id)sender
{
    static_cast<void>(sender);
    [NSApp activateIgnoringOtherApps:YES];
    if (self.detail != nil)
        self.detail();
}

- (void)openLicenses:(id)sender
{
    static_cast<void>(sender);
    [NSApp activateIgnoringOtherApps:YES];
    if (self.licenses != nil)
        self.licenses();
}

- (void)quit:(id)sender
{
    static_cast<void>(sender);
    // 위젯 닫기 단추와 같이 주 창 닫힘으로 끝낸다. luil이 그 닫힘에서 앱의 종료 저장을 기다린다.
    //  - 테두리 없는 창은 닫기 단추가 없어 performClose:가 소리만 낸다. 창의 delegate에 닫힘을 바로 묻는다.
    NSWindow* const window { self.window };
    if (window != nil && [window.delegate respondsToSelector:@selector(windowShouldClose:)])
        static_cast<void>([window.delegate windowShouldClose:window]);
    else
        [NSApp terminate:nil];
}
@end

namespace session_board {
    struct tray_icon::native_state
    {
        NSStatusItem* item { nil };
        SessionBoardTrayTarget* target { nil };
    };

    tray_icon::tray_icon() = default;

    tray_icon::~tray_icon()
    {
        if (native_ != nullptr && native_->item != nil)
            [[NSStatusBar systemStatusBar] removeStatusItem:native_->item];
    }

    void tray_icon::attach(const native_window window, std::function<void()> open_detail, std::function<void()> open_licenses)
    {
        if (window == nullptr || native_ != nullptr)
            return;
        native_ = std::make_unique<native_state>();
        native_->target = [SessionBoardTrayTarget new];
        native_->target.window = (__bridge NSWindow*)window;
        auto detail { std::move(open_detail) };
        auto licenses { std::move(open_licenses) };
        native_->target.detail = ^{
          if (detail)
              detail();
        };
        native_->target.licenses = ^{
          if (licenses)
              licenses();
        };

        native_->item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
        if (native_->item == nil)
            return;
        // 메뉴 막대 높이에 맞춘 앱 아이콘이다. 디버그·릴리스 위젯이 함께 뜨면 툴팁으로 가른다.
        NSImage* const icon { [NSApp.applicationIconImage copy] };
        icon.size = NSMakeSize(18.0, 18.0);
        native_->item.button.image = icon;
        native_->item.button.toolTip = build_flavor() == L"release" ? @"Session Board" : @"Session Board (debug)";

        NSMenu* const menu { [[NSMenu alloc] initWithTitle:@"Session Board"] };
        menu.autoenablesItems = NO;
        menu.delegate = native_->target;
        const auto add = [&](NSString* const title, const SEL action) {
            NSMenuItem* const item { [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:@""] };
            item.target = native_->target;
            [menu addItem:item];
            return item;
        };
        native_->target.toggle = add(@"위젯 숨기기", @selector(toggleWidget:));
        add(@"상세 화면 열기", @selector(openDetail:));
        add(@"오픈 소스 라이선스", @selector(openLicenses:));
        [menu addItem:[NSMenuItem separatorItem]];
        add(@"종료", @selector(quit:));
        native_->item.menu = menu;
    }
} // namespace session_board
