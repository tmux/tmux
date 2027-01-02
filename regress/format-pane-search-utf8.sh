#!/bin/sh

. ./regress-common.inc

# window_pane_search() must only trim trailing ASCII whitespace bytes so UTF-8
# sequences ending in 0xA0 (such as U+00A0, U+00E0, or U+2020) are not cut in
# half under macOS UTF-8 locales where isspace(0xA0) is non-zero.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL
unset TMUX

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX >/dev/null 2>&1 || true
}
trap cleanup 0
trap 'exit 1' 1 2 15

$TMUX new-session -d -x 80 -y 10 \
    "printf 'hello\\302\\240\\ncafe\\303\\240   \\ndag\\342\\200\\240\\ntrail   \\nREADY\\n'; exec sleep 60" ||
    exit 1

wait_for_text "READY" $TMUX capture-pane -p || exit 1

check()
{
	fmt="$1"
	exp="$2"
	got=$($TMUX display-message -p "$fmt") || exit 1
	if [ "$got" != "$exp" ]; then
		echo "format $fmt: expected '$exp', got '$got'" >&2
		exit 1
	fi
}

aacute=$(printf '\303\240')

check '#{C/r:hello}' '1'
check '#{C:hello}' '1'
check "#{C/r:^cafe${aacute}\$}" '2'
check "#{C:cafe${aacute}}" '2'
check '#{C/r:dag}' '3'
check '#{C/r:^trail$}' '4'
check '#{C/r:absent_marker_999}' '0'

exit 0
