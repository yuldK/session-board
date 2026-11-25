#!/bin/sh
# macOS 앱 번들의 실행 파일을 Hook으로 불러 이벤트 하나가 저장되는지 본다. 창은 띄우지 않는다.
#  - 인자: <실행 파일> <작업 폴더>. 작업 폴더는 지우고 새로 만든다.
#  - 출력은 늘 `{}` 한 줄이어야 하고(Claude·Codex가 유효한 JSON만 받는다), 깨진 입력도 0으로 끝나야 한다 (AI 작업을 막지 않는다).
set -eu
executable="$1"
work="$2"
rm -rf "$work"
mkdir -p "$work"
data="$work/sessions"

output=$(printf '%s' '{"hook_event_name":"UserPromptSubmit","session_id":"smoke-session","cwd":"/tmp/smoke","prompt":"hello"}' \
    | "$executable" --hook --provider claude --strict --data-dir "$data")
[ "$output" = "{}" ] || { echo "Unexpected hook output: $output"; exit 1; }
count=$(find "$data" -name 'claude-*.json' | wc -l | tr -d ' ')
[ "$count" = "1" ] || { echo "Expected one Claude snapshot, found $count"; exit 1; }
grep -q '"smoke-session"' "$data"/claude-*.json || { echo "Snapshot does not name the session"; exit 1; }

output=$(printf '%s' 'not json' | "$executable" --hook --provider claude --data-dir "$data")
[ "$output" = "{}" ] || { echo "Broken input changed the output: $output"; exit 1; }
echo "Hook smoke test passed."
