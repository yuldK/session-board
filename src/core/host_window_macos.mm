#include "core/host_window.h"

#import <AppKit/AppKit.h>

#include <sys/sysctl.h>
#include <unistd.h>

#include <cstdlib>

// macOS에는 다른 앱의 창 하나를 골라 앞으로 세우는 공개 API가 없다 (손쉬운 사용 권한이 필요하다).
// 그래서 세션이 도는 앱(터미널·편집기)을 기록하고, 이동하면 그 앱을 앞으로 세운다.
//  - `window`와 `process_id`는 둘 다 그 앱의 프로세스 번호다. `window`가 0이 아니어야 이동 단추가 선다.
namespace session_board {
    namespace {
        constexpr int maximum_depth { 16 };

        pid_t parent_of(const pid_t process)
        {
            int name[] { CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(process) };
            kinfo_proc info {};
            std::size_t size { sizeof(info) };
            if (::sysctl(name, 4, &info, &size, nullptr, 0) != 0 || size == 0)
                return 0;
            return info.kp_eproc.e_ppid;
        }

        // 사용자가 보는 앱인가다. Dock에 서는 보통 앱만 센다 (메뉴 막대 앱·데몬은 앞으로 세울 창이 없다).
        bool regular_application(const pid_t process)
        {
            NSRunningApplication* const application { [NSRunningApplication runningApplicationWithProcessIdentifier:process] };
            return application != nil && application.activationPolicy == NSApplicationActivationPolicyRegular && !application.terminated;
        }

        host_window describe(const pid_t process)
        {
            return { .window = static_cast<std::uint64_t>(process), .process_id = static_cast<std::uint32_t>(process) };
        }
    } // namespace

    std::optional<host_window> find_host_window(const std::wstring_view)
    {
        @autoreleasepool
        {
            // 부모를 거슬러 올라가며 처음 만나는 보통 앱이다 (Terminal → login → 셸 → Claude Code → Hook).
            pid_t process { getppid() };
            for (int depth { 0 }; depth < maximum_depth && process > 1; ++depth)
            {
                if (regular_application(process))
                    return describe(process);
                const pid_t parent { parent_of(process) };
                if (parent == process)
                    break;
                process = parent;
            }
            // 부모 사슬이 launchd에서 끊기는 터미널(iTerm2의 서버 프로세스 등)은 앱을 띄울 때 상속된 번들 id로 찾는다.
            if (const char* const bundle { std::getenv("__CFBundleIdentifier") }; bundle != nullptr && *bundle != '\0')
            {
                NSString* const identifier { [NSString stringWithUTF8String:bundle] };
                if (identifier != nil)
                    for (NSRunningApplication* const application in [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier])
                        if (application.activationPolicy == NSApplicationActivationPolicyRegular && !application.terminated)
                            return describe(application.processIdentifier);
            }
            return std::nullopt;
        }
    }

    bool focus_host_window(const host_window& target)
    {
        @autoreleasepool
        {
            if (target.window == 0 || target.process_id == 0 || target.window != target.process_id)
                return false;
            NSRunningApplication* const application { [NSRunningApplication runningApplicationWithProcessIdentifier:static_cast<pid_t>(target.process_id)] };
            if (application == nil || application.terminated)
                return false;
            if (application.hidden)
                [application unhide];
            return [application activateWithOptions:NSApplicationActivateAllWindows];
        }
    }
} // namespace session_board
