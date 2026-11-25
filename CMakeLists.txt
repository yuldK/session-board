cmake_minimum_required(VERSION 4.2 FATAL_ERROR)
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(session_board VERSION 0.1.0 LANGUAGES CXX)

# 플랫폼은 둘이다. 이름으로 가르고 "Windows가 아니면 macOS"처럼 나머지로 받지 않는다.
#  - Windows는 실행 파일 resource(.rc)에 아이콘과 고지를 싣는다.
#  - macOS는 앱 번들이다. 창·트레이·실행 파일 찾기가 AppKit(Objective-C++)이다.
if(WIN32)
    set(SESSION_BOARD_PLATFORM "windows")
    enable_language(RC)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(SESSION_BOARD_PLATFORM "macos")
    enable_language(OBJCXX)
else()
    message(FATAL_ERROR "Session Board builds on Windows and macOS only. Current system: ${CMAKE_SYSTEM_NAME}")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
option(SESSION_BOARD_BUILD_TESTS "Build the session state and storage tests." ON)

set(LUIL_BUILD_TESTS OFF)
set(LUIL_BUILD_EXAMPLES OFF)
set(LUIL_BUILD_TOOLING OFF)
set(LUIL_INSTALL OFF)
set(LUIL_ENABLE_DIRECT3D OFF)
set(LUIL_ENABLE_WEBVIEW OFF)
add_subdirectory(third_party/luil SYSTEM)

add_library(session_board_options INTERFACE)
if(SESSION_BOARD_PLATFORM STREQUAL "windows")
    target_compile_definitions(session_board_options INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(session_board_options INTERFACE /W4 /utf-8 /permissive- /EHsc)
    target_link_options(session_board_options INTERFACE $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
else()
    # Objective-C++ 파일은 ARC로 짓는다. Apple의 AssertMacros.h가 luil 헤더의 `check`를 매크로로 덮지 않게 한다.
    target_compile_definitions(session_board_options INTERFACE __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES=0)
    target_compile_options(session_board_options INTERFACE -Wall -Wextra $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
endif()

set(session_board_core_sources
    src/core/session.cpp src/core/session.h src/core/store.cpp src/core/store.h src/core/codex_monitor.cpp src/core/codex_monitor.h
    src/core/claude_monitor.cpp src/core/claude_monitor.h
    src/core/antigravity_monitor.cpp src/core/antigravity_monitor.h
    src/core/local_record.cpp src/core/local_record.h src/core/providers.h
    src/core/claude_desktop.cpp src/core/claude_desktop.h
    src/core/claude_hooks.cpp src/core/claude_hooks.h
    src/core/codex_hooks.cpp src/core/codex_hooks.h src/core/hook_installation.h
    src/core/hook_command.cpp src/core/hook_command.h
    src/core/host_window.h
    src/core/notices.cpp src/core/notices.h
    src/core/platform.h
    src/core/widget_layout.cpp src/core/widget_layout.h
    src/core/session_updates.cpp src/core/session_updates.h)
if(SESSION_BOARD_PLATFORM STREQUAL "windows")
    list(APPEND session_board_core_sources src/core/platform_win32.cpp src/core/host_window.cpp)
else()
    list(APPEND session_board_core_sources src/core/platform_macos.mm src/core/host_window_macos.mm)
endif()
add_library(session_board_core STATIC ${session_board_core_sources})
target_include_directories(session_board_core PUBLIC src)
target_link_libraries(session_board_core PUBLIC session_board_options luil::nlohmann_json)
if(SESSION_BOARD_PLATFORM STREQUAL "windows")
    target_link_libraries(session_board_core PUBLIC shell32 ole32)
else()
    target_link_libraries(session_board_core PUBLIC "-framework AppKit")
endif()

set(LUIL_SOURCE_DIRECTORY "${PROJECT_SOURCE_DIR}/third_party/luil/src")
set(LUIL_ASSET_DIRECTORY "${PROJECT_SOURCE_DIR}/third_party/luil/assets/codicons")
set(LUIL_NLOHMANN_JSON_ROOT "${PROJECT_SOURCE_DIR}/third_party/luil/third_party/nlohmann_json")
set(session_board_notices "${CMAKE_BINARY_DIR}/generated/third_party_notices.txt")
luil_generate_third_party_notices("${session_board_notices}")

set(session_board_app_sources
    src/app/board_app.cpp src/app/board_app.h
    src/app/launch.cpp src/app/launch.h
    src/app/resource.h
    src/app/single_instance.h
    src/app/tray_icon.h
    src/app/widget_window.h)

if(SESSION_BOARD_PLATFORM STREQUAL "windows")
    luil_configure_resource_script("${CMAKE_BINARY_DIR}/generated/luil_resources.rc" "${session_board_notices}")
    add_executable(session_board WIN32 ${session_board_app_sources}
        src/app/main.cpp
        src/app/single_instance.cpp
        src/app/tray_icon.cpp
        src/app/widget_window.cpp
        resources/session_board.rc "${CMAKE_BINARY_DIR}/generated/luil_resources.rc")
    # 라이선스 화면이 고지 resource의 ID를 luil 머리에서 읽는다. 생성한 .rc 조각도 같은 머리를 쓴다.
    target_include_directories(session_board PRIVATE "${PROJECT_SOURCE_DIR}/assets" "${LUIL_SOURCE_DIRECTORY}")
    target_link_libraries(session_board PRIVATE session_board_core luil::luil comctl32 dwmapi)
    # 제3자 고지는 실행 파일 resource에 실려 앱의 라이선스 화면이 보이므로 배포 파일은 실행 파일 하나다.
    install(TARGETS session_board RUNTIME DESTINATION .)
else()
    # 앱 번들 `session-board.app`이다. 실행 파일은 `Contents/MacOS/session-board`이고 Hook도 그것을 `--hook`으로 부른다.
    #  - 아이콘(.icns)은 assets/session-board.png에서 빌드 때 만든다 (sips·iconutil은 macOS에 들어 있다).
    #  - 제3자 고지는 `Contents/Resources/third_party_notices.txt`다. 라이선스 화면이 그것을 읽는다.
    set(session_board_icon "${CMAKE_BINARY_DIR}/generated/session-board.icns")
    add_custom_command(OUTPUT "${session_board_icon}"
        COMMAND "${CMAKE_COMMAND}" -DSOURCE=${PROJECT_SOURCE_DIR}/assets/session-board.png -DOUTPUT=${session_board_icon} -P "${PROJECT_SOURCE_DIR}/cmake/make_icns.cmake"
        DEPENDS "${PROJECT_SOURCE_DIR}/assets/session-board.png" "${PROJECT_SOURCE_DIR}/cmake/make_icns.cmake"
        COMMENT "Building the macOS app icon"
        VERBATIM)
    set_source_files_properties("${session_board_icon}" "${session_board_notices}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    add_executable(session_board MACOSX_BUNDLE ${session_board_app_sources}
        src/app/main_macos.mm
        src/app/single_instance_macos.mm
        src/app/tray_icon_macos.mm
        src/app/widget_window_macos.mm
        "${session_board_icon}"
        "${session_board_notices}")
    set(SESSION_BOARD_BUNDLE_VERSION "${PROJECT_VERSION}")
    configure_file("${PROJECT_SOURCE_DIR}/resources/macos/Info.plist.in" "${CMAKE_BINARY_DIR}/generated/Info.plist" @ONLY)
    set_target_properties(session_board PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/generated/Info.plist")
    target_link_libraries(session_board PRIVATE session_board_core luil::luil "-framework AppKit" "-framework QuartzCore")
    # 링커가 실행 파일에만 한 서명으로는 번들의 Info.plist와 자원이 봉인되지 않는다. 자원을 다 넣은 뒤 번들째 ad-hoc 서명한다.
    #  - 배포용 서명(Developer ID·공증)이 아니다. 이 기계에서 돌리는 개발 빌드용이다.
    add_custom_command(TARGET session_board POST_BUILD
        COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:session_board>"
        COMMENT "Signing the Session Board app bundle (ad hoc)"
        VERBATIM)
    install(TARGETS session_board BUNDLE DESTINATION .)
endif()
set_target_properties(session_board PROPERTIES OUTPUT_NAME session-board)

if(SESSION_BOARD_BUILD_TESTS)
    enable_testing()
    add_executable(session_board_tests tests/session_tests.cpp)
    target_link_libraries(session_board_tests PRIVATE session_board_core)
    # 실행 파일에 싣는 고지 원문 그대로 나눠 본다. 생성기의 꼴이 바뀌면 라이선스 화면보다 먼저 여기서 깨진다.
    target_compile_definitions(session_board_tests PRIVATE SESSION_BOARD_NOTICES_FILE="${session_board_notices}")
    add_test(NAME session_board_core COMMAND session_board_tests)
    add_executable(session_board_claude_tests tests/claude_tests.cpp)
    target_link_libraries(session_board_claude_tests PRIVATE session_board_core)
    add_test(NAME session_board_claude COMMAND session_board_claude_tests)
    add_executable(session_board_antigravity_tests tests/antigravity_tests.cpp)
    target_link_libraries(session_board_antigravity_tests PRIVATE session_board_core)
    add_test(NAME session_board_antigravity COMMAND session_board_antigravity_tests)
    add_executable(session_board_hook_install_tests tests/codex_hooks_tests.cpp)
    target_link_libraries(session_board_hook_install_tests PRIVATE session_board_core)
    add_test(NAME session_board_hook_installation COMMAND session_board_hook_install_tests)
    find_program(SESSION_BOARD_POWERSHELL NAMES pwsh)
    # 통합 테스트는 Windows 창(UI Automation)과 .exe 실행을 전제한다.
    if(SESSION_BOARD_POWERSHELL AND SESSION_BOARD_PLATFORM STREQUAL "windows")
        add_test(NAME session_board_integration
            COMMAND "${SESSION_BOARD_POWERSHELL}" -NoProfile -File "${PROJECT_SOURCE_DIR}/tests/integration.ps1"
                -Executable "$<TARGET_FILE:session_board>"
                -WorkDirectory "${CMAKE_BINARY_DIR}/integration-test")
    endif()
    if(SESSION_BOARD_PLATFORM STREQUAL "macos")
        # 번들의 실행 파일을 Hook으로 불러 이벤트 하나를 저장하고 읽는다 (창을 띄우지 않는다).
        add_test(NAME session_board_hook_smoke
            COMMAND /bin/sh "${PROJECT_SOURCE_DIR}/tests/hook-smoke.sh" "$<TARGET_FILE:session_board>" "${CMAKE_BINARY_DIR}/hook-smoke")
    endif()
endif()
