#requires -Version 7.2
[CmdletBinding()]
param(
    [string]$UiaScript = (Join-Path $env:USERPROFILE '.codex/skills/luil-uia/scripts/uia.ps1'),
    [string]$Executable = (Join-Path $PSScriptRoot '../build/vs2026/bin/Release/session-board.exe'),
    [string]$HookExecutable = (Join-Path $PSScriptRoot '../build/vs2026/bin/Release/session-board.exe')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. $UiaScript
$project_root = Split-Path -Parent $PSScriptRoot
$data_directory = Join-Path $project_root ('build/ui-smoke-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $data_directory -Force | Out-Null
$app_path = (Resolve-Path -LiteralPath $Executable).Path

. (Join-Path $PSScriptRoot 'isolated-uia.ps1')

# 격리 데스크톱 안에서 한 단계를 돈다. 요소는 데스크톱을 건널 수 없어 글로 보낸다.
function Step([string]$code) {
    return Invoke-LuilStep ([scriptblock]::Create($code))
}

function Send-Codex([string]$event_name, [string]$prompt = 'UI 실시간 갱신') {
    $payload = @{ hook_event_name = $event_name; session_id = 'uia-codex'; turn_id = 'uia-turn'; prompt = $prompt; tool_name = 'exec_command'; tool_use_id = 'uia-tool'; model = 'Codex'; cwd = $project_root }
    $payload | ConvertTo-Json -Compress | & $HookExecutable --hook --provider codex --strict --data-dir $data_directory | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw 'UI test hook failed.'
    }
    if ($event_name -eq 'UserPromptSubmit') {
        $work = @{schema_version=1;provider='codex';session_id='uia-codex';turn_id='uia-turn';event='turn_started';timestamp_ms=[DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds();summary=$prompt}
        $work | ConvertTo-Json -Compress | & $HookExecutable --hook --normalized --strict --data-dir $data_directory | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'UI work summary fixture failed.' }
    }
}

function Send-Claude([string]$event_name, [string]$session_id = 'uia-claude') {
    $title = if ($session_id -eq 'uia-claude') { 'Claude 공통 규격' } else { "스크롤 세션 $session_id" }
    $payload = @{ schema_version = 1; provider = 'claude'; session_id = $session_id; event = $event_name; timestamp_ms = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds(); title = $title; summary = $title; cwd = $project_root }
    $payload | ConvertTo-Json -Compress | & $HookExecutable --hook --normalized --strict --data-dir $data_directory | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw 'UI test normalized hook failed.'
    }
}

# 위젯 창의 모양과 크기 조절 손잡이의 판정을 격리 데스크톱 안에서 읽는다.
$window_probe = @'
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SessionBoardWindow {
    [DllImport("user32.dll")] public static extern IntPtr GetWindowLongPtrW(IntPtr window, int index);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr window, uint message, IntPtr word, IntPtr data);
    [DllImport("user32.dll")] public static extern bool GetLayeredWindowAttributes(IntPtr window, out uint key, out byte alpha, out uint flags);
}
"@ -ErrorAction SilentlyContinue
$handle = Find-LuilMainWindow -process_id __APP_PROCESS_ID__
$style = [SessionBoardWindow]::GetWindowLongPtrW($handle, -16).ToInt64()
$extended = [SessionBoardWindow]::GetWindowLongPtrW($handle, -20).ToInt64()
$hit = 0
# UpdateLayeredWindow로 내는 창은 색 키·전체 알파 속성이 없어 이 물음이 실패한다.
$key = [uint32]0; $alpha = [byte]0; $flags = [uint32]0
$attributes = if ([SessionBoardWindow]::GetLayeredWindowAttributes($handle, [ref]$key, [ref]$alpha, [ref]$flags)) { 1 } else { 0 }
$grip = Find-LuilElement -id 'widget-resize'
if ($null -ne $grip) {
    $bounds = $grip.Current.BoundingRectangle
    $point = [IntPtr]::new(([int]($bounds.Y + $bounds.Height / 2) -shl 16) -bor ([int]($bounds.X + $bounds.Width / 2) -band 65535))
    $hit = [SessionBoardWindow]::SendMessageW($handle, 0x84, [IntPtr]::Zero, $point).ToInt64()
}
'{0};{1};{2};{3}' -f $style, $extended, $hit, $attributes
'@

# 위젯의 항상 위를 밖에서 풀고(HWND_NOTOPMOST) 위젯이 스스로 되돌리기를 기다린다.
$lower_widget = @'
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SessionBoardOrder {
    [DllImport("user32.dll")] public static extern IntPtr GetWindowLongPtrW(IntPtr window, int index);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
}
"@ -ErrorAction SilentlyContinue
$handle = Find-LuilMainWindow -process_id __APP_PROCESS_ID__
if (-not [SessionBoardOrder]::SetWindowPos($handle, [IntPtr]::new(-2), 0, 0, 0, 0, 0x13)) {
    throw 'The widget could not be lowered out of the topmost band.'
}
$deadline = [DateTime]::UtcNow.AddSeconds(3)
while (([SessionBoardOrder]::GetWindowLongPtrW($handle, -20).ToInt64() -band 8) -eq 0) {
    if ([DateTime]::UtcNow -gt $deadline) {
        throw 'The widget did not restore its topmost state after it was lowered.'
    }
    Start-Sleep -Milliseconds 20
}
'restored'
'@

function Assert-WidgetWindow([bool]$topmost = $true) {
    # 확인 코드는 격리 데스크톱의 작업자가 글로 받아 돌리므로 위젯 프로세스를 글에 넣어 보낸다.
    # Hook도 같은 이름의 프로세스라 이름으로 찾지 않는다.
    $style, $extended, $hit, $attributes = (Step ($window_probe.Replace('__APP_PROCESS_ID__', [string]$script:luil_process.Id))).Split(';') | ForEach-Object { [int64]$_ }
    # 테두리 없음, 작업 표시줄 없음이다. 창 배치와 frame을 한 번에 내는 레이어드 창이되 색 키·전체 알파 속성은 쓰지 않는다.
    if (($style -band 0x00c00000) -ne 0 -or ($extended -band 0x80) -eq 0 -or ($extended -band 0x00080000) -eq 0 -or $attributes -ne 0) {
        throw 'The widget must be a borderless tool window presented with UpdateLayeredWindow, not a color-keyed layered window.'
    }
    if ((($extended -band 8) -ne 0) -ne $topmost) {
        throw "The widget topmost state should be $topmost."
    }
    if ($hit -ne 17) {
        throw 'The resize grip did not expose the native bottom-right resize action.'
    }
}

try {
    Connect-SessionBoardIsolated -Executable $app_path -UiaScript $UiaScript -Arguments ('--data-dir "' + $data_directory + '"')
    # 위젯이 주 창이다. 상세 화면은 위젯에서 여는 독립 창이다.
    $null = Step "Wait-LuilElement -id 'widget-empty' -name '아직 수신한 세션이 없습니다'"
    Assert-WidgetWindow
    $null = Step "Wait-LuilElement -id 'filter-all' -all_surfaces -absent"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-detail')"
    $null = Step "Wait-LuilElement -id 'empty-title' -name '아직 수신한 세션이 없습니다' -all_surfaces"
    # 제3자 고지는 실행 파일 resource에서 읽는다. 배포 폴더에 라이선스 파일이 없어도 이 화면에 실린다.
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'licenses' -all_surfaces)"
    $null = Step "Set-LuilScroll (Wait-LuilElement -id 'license-list' -type 'ScrollBar' -all_surfaces) -end"
    $null = Step "Select-LuilItem (Wait-LuilElement -name 'nlohmann/json' -all_surfaces)"
    $null = Step "Wait-LuilElement -search 'Niels Lohmann' -all_surfaces"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'license-back' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'empty-title' -all_surfaces"

    Send-Codex 'UserPromptSubmit'
    $null = Step "Wait-LuilElement -name 'UI 실시간 갱신' -all_surfaces"
    $codex_owner = (Get-ChildItem -LiteralPath $data_directory -Filter 'codex-*.json').BaseName
    Send-Codex 'PreToolUse'
    $null = Step "Wait-LuilElement -search '도구 실행 중 · exec_command' -all_surfaces"
    Send-Codex 'PermissionRequest'
    $null = Step "Wait-LuilElement -name '승인 대기' -all_surfaces"
    Send-Claude 'turn_started'
    $null = Step "Wait-LuilElement -name 'Claude 공통 규격' -all_surfaces"
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'filter-claude' -all_surfaces)"
    $null = Step "Wait-LuilElement -id '$codex_owner-title' -all_surfaces -absent"
    $null = Step "Set-LuilToggle (Wait-LuilElement -id 'filter-working' -all_surfaces) -on `$true"
    Send-Claude 'turn_finished'
    $null = Step "Wait-LuilElement -id 'empty-title' -name '이 조건에 맞는 세션이 없습니다' -all_surfaces"
    $null = Step "Set-LuilToggle (Wait-LuilElement -id 'filter-working' -all_surfaces) -on `$false"
    $null = Step "Wait-LuilElement -name '응답 완료' -all_surfaces"
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'filter-all' -all_surfaces)"
    Send-Codex 'PostToolUse'
    $null = Step "Wait-LuilElement -name '작업 중' -all_surfaces"
    Send-Codex 'Stop'
    $null = Step "Wait-LuilElement -id '$codex_owner-status' -name '응답 완료' -all_surfaces"

    # Hook이 세션 창을 기록했으면 이동 단추가 켜진다. 누르지는 않는다 — 다른 창을 앞으로 가져온다.
    $snapshot = Get-Content -LiteralPath (Join-Path $data_directory "$codex_owner.json") -Raw | ConvertFrom-Json
    $focus_enabled = Step "(Wait-LuilElement -id 'detail-focus' -all_surfaces).Current.IsEnabled"
    if ($snapshot.host_window -ne 0 -and "$focus_enabled" -notmatch 'True') {
        throw 'The focus button stayed disabled although the hook recorded the session window.'
    }

    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'theme' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'theme' -name '어둡게' -all_surfaces"
    $null = Step "Save-LuilShot -path '$(Join-Path $data_directory 'widget-light.png')'"
    $null = Step "Save-LuilShot -path '$(Join-Path $data_directory 'detail-light.png')' -surface (Get-LuilSurfaces | Where-Object { `$_.Current.Name -like '*상세*' })"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'theme' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'theme' -name '밝게' -all_surfaces"
    $null = Step "Save-LuilShot -path '$(Join-Path $data_directory 'detail-dark.png')' -surface (Get-LuilSurfaces | Where-Object { `$_.Current.Name -like '*상세*' })"

    # 위젯 배경을 투명 칩으로 바꾸고 진하기를 고른 뒤 설정 판을 닫는다. 판은 위젯 밖에 뜨는 팝업이다.
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-backdrop')"
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'backdrop-transparent' -all_surfaces)"
    $blur = Step "(Get-LuilState (Wait-LuilElement -id 'backdrop-blur' -all_surfaces)).selected"
    if ("$blur" -notmatch 'False') {
        throw 'The blur choice stayed selected.'
    }
    # 색 없는 흐림과 Acrylic도 고를 수 있다.
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'backdrop-blur' -all_surfaces)"
    $plain = Step "(Get-LuilState (Wait-LuilElement -id 'backdrop-blur' -all_surfaces)).selected"
    if ("$plain" -notmatch 'True') {
        throw 'The plain blur choice was not selected.'
    }
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'backdrop-acrylic' -all_surfaces)"
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'backdrop-transparent' -all_surfaces)"
    $null = Step "Set-LuilScroll -fraction 0.5 (Wait-LuilElement -id 'widget-opacity' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'widget-opacity-value' -all_surfaces -name '50%'"
    $null = Step "Save-LuilShot -path '$(Join-Path $data_directory 'widget-settings.png')'"
    # 진하기 100%는 DWM 합성을 끈 불투명 창이라 흐림 스위치가 할 일이 없다. 0%까지 내릴 수 있다.
    $null = Step "Set-LuilScroll -fraction 1 (Wait-LuilElement -id 'widget-opacity' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'widget-opacity-value' -all_surfaces -name '100%'"
    $blur_enabled = Step "(Wait-LuilElement -id 'widget-backdrop-mode' -all_surfaces).Current.IsEnabled"
    if ("$blur_enabled" -notmatch 'False') {
        throw 'The backdrop choice stayed enabled at full opacity.'
    }
    $null = Step "Set-LuilScroll -fraction 0 (Wait-LuilElement -id 'widget-opacity' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'widget-opacity-value' -all_surfaces -name '0%'"
    $blur_enabled = Step "(Wait-LuilElement -id 'widget-backdrop-mode' -all_surfaces).Current.IsEnabled"
    if ("$blur_enabled" -notmatch 'True') {
        throw 'The backdrop choice stayed disabled below full opacity.'
    }
    $null = Step "Set-LuilScroll -fraction 0.5 (Wait-LuilElement -id 'widget-opacity' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'widget-opacity-value' -all_surfaces -name '50%'"
    # 전체 화면 숨김 스위치는 기본이 켜짐이고, 끄고 켜면 스위치가 따라 바뀐다.
    $hide = Step "(Get-LuilState (Wait-LuilElement -id 'widget-hide-fullscreen' -all_surfaces)).toggle"
    if ("$hide" -notmatch 'On') {
        throw 'Hiding on fullscreen should be on by default.'
    }
    $null = Step "Set-LuilToggle (Wait-LuilElement -id 'widget-hide-fullscreen' -all_surfaces) -on `$false"
    $hide = Step "(Get-LuilState (Wait-LuilElement -id 'widget-hide-fullscreen' -all_surfaces)).toggle"
    if ("$hide" -notmatch 'Off') {
        throw 'The fullscreen switch did not turn off.'
    }
    # 설정 판은 위젯 밖에 뜨는 팝업이고 표면 목록에 서지 않는다. 스위치에서 그 창까지 거슬러 올라가 찍는다.
    $null = Step "`$panel = Wait-LuilElement -id 'widget-hide-fullscreen' -all_surfaces; while (`$null -ne `$panel -and `$panel.Current.NativeWindowHandle -eq 0) { `$panel = [Windows.Automation.TreeWalker]::RawViewWalker.GetParent(`$panel) }; Save-LuilShot -path '$(Join-Path $data_directory 'widget-settings-panel.png')' -surface `$panel"
    $null = Step "Set-LuilToggle (Wait-LuilElement -id 'widget-hide-fullscreen' -all_surfaces) -on `$true"
    $hide = Step "(Get-LuilState (Wait-LuilElement -id 'widget-hide-fullscreen' -all_surfaces)).toggle"
    if ("$hide" -notmatch 'On') {
        throw 'The fullscreen switch did not turn back on.'
    }
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-backdrop')"
    $null = Step "Wait-LuilElement -id 'widget-backdrop-mode' -all_surfaces -absent"

    # 위젯의 테마 단추는 밝게·시스템·어둡게 카드와 키 컬러를 고르는 설정 판을 띄운다.
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-theme')"
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'widget-accent/violet' -all_surfaces)"
    $accent = Step "(Get-LuilState (Wait-LuilElement -id 'widget-accent/violet' -all_surfaces)).selected"
    if ("$accent" -notmatch 'True') {
        throw 'The accent swatch was not selected.'
    }
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'theme-mode/light' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'theme' -name '어둡게' -all_surfaces"
    $null = Step "Save-LuilShot -path '$(Join-Path $data_directory 'widget-theme.png')'"
    $null = Step "Select-LuilItem (Wait-LuilElement -id 'theme-mode/dark' -all_surfaces)"
    $null = Step "Wait-LuilElement -id 'theme' -name '밝게' -all_surfaces"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-theme')"
    $null = Step "Wait-LuilElement -id 'widget-accent' -all_surfaces -absent"

    $null = Step "Wait-LuilElement -id 'compact-$codex_owner' -search 'Codex.*응답 완료.*UI 실시간 갱신'"
    Send-Codex 'SessionEnd'
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner' -search 'Codex.*세션 종료.*UI 실시간 갱신'"
    Send-Codex 'UserPromptSubmit' '새 요청 내용이 갱신됩니다'
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner' -search '새 요청 내용이 갱신됩니다'"
    Send-Codex 'Stop'
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner-status' -name '응답 완료'"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'compact-$codex_owner')"
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner-identity-0'"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'compact-$codex_owner')"
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner-identity-0' -absent"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-collapse')"
    $null = Step "Wait-LuilElement -id 'widget-collapse' -name '목록 펼치기'"
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner' -absent"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-collapse')"
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner'"
    # 완료 목록 정리는 끝난 세션을 위젯에서 뺀다. 새 소식이 오면 다시 나타난다.
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-clear-completed')"
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner' -absent"
    Send-Codex 'UserPromptSubmit' '정리 뒤 새 요청'
    $null = Step "Wait-LuilElement -id 'compact-$codex_owner'"
    Send-Codex 'Stop'
    $null = Step "Wait-LuilElement -id '$codex_owner-status' -name '응답 완료' -all_surfaces"
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-pin')"
    $null = Step "Wait-LuilElement -id 'widget-pin' -name '항상 위에 표시'"
    Assert-WidgetWindow -topmost $false
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-pin')"
    $null = Step "Wait-LuilElement -id 'widget-pin' -name '항상 위에 표시 해제'"
    Assert-WidgetWindow
    # 소유한 popup이 일반 창 뒤로 내려가면 Windows가 위젯의 항상 위도 함께 푼다. 밖에서 같은 일을 일으켜도 위젯이 되돌린다.
    $null = Step ($lower_widget.Replace('__APP_PROCESS_ID__', [string]$script:luil_process.Id))
    Assert-WidgetWindow
    $null = Step "Save-LuilShot -path '$(Join-Path $data_directory 'widget-dark.png')'"

    # 상세 화면 목록이 넘치면 스크롤이 생긴다.
    for ($index = 1; $index -le 14; $index++) {
        Send-Claude 'turn_started' "extra-$index"
    }
    $null = Step "Wait-LuilElement -name '스크롤 세션 extra-14' -all_surfaces"
    $scrolled = Step @'
$find_bar = {
    Get-LuilSurfaces | Where-Object { $_.Current.Name -like '*상세*' } | ForEach-Object {
        $_.FindFirst([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::ScrollBar))
    } | Where-Object { $null -ne $_ } | Select-Object -First 1
}
$bar = & $find_bar
if ($null -eq $bar) { throw 'The detail list has no scroll bar.' }
$target = Set-LuilScroll $bar -end
$deadline = [DateTime]::UtcNow.AddSeconds(5)
while ($true) {
    $value = (& $find_bar).GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).Current.Value
    if ([Math]::Abs($value - $target) -lt 1) { 'scrolled'; break }
    if ([DateTime]::UtcNow -gt $deadline) { throw 'Scroll position was not applied.' }
    Start-Sleep -Milliseconds 100
}
'@
    if ("$scrolled" -notmatch 'scrolled') {
        throw 'Scroll position was not applied.'
    }

    # 위젯의 상세 화면 단추는 상세 창을 닫기도 한다.
    $null = Step "Invoke-LuilElement (Wait-LuilElement -id 'widget-detail')"
    $null = Step "Wait-LuilElement -id 'filter-all' -all_surfaces -absent"
    Write-Output 'UI smoke passed (isolated desktop): widget-first start, detail window, open source licenses, live updates, filters, themes, accent, opacity range, backdrop, end retention, expand/collapse, completed clear, pin, resize grip, focus button state and scroll.'
    Get-ChildItem -LiteralPath $data_directory -Filter '*.png' | ForEach-Object FullName
}
finally {
    Disconnect-LuilApp
}
