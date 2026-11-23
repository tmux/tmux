#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

pane_fg_differs()
{
	fg_pid=$($TMUX display-message -p -t "$1" '#{pane_current_pid}') ||
		return 1
	[ -n "$fg_pid" ] && [ "$fg_pid" != "$2" ]
}

$TMUX new-session -d -s fg 'ENV=/dev/null PS1="$ " exec /bin/sh -i' ||
	fail "new-session fg failed"
shell_pid=$($TMUX display-message -p -t fg:0.0 '#{pane_pid}') ||
	fail "get shell_pid failed"
wait_for_output "$shell_pid" \
	$TMUX display-message -p -t fg:0.0 '#{pane_current_pid}' ||
	fail "interactive shell did not become foreground process"

$TMUX send-keys -t fg:0.0 'sleep 60' Enter ||
	fail "send-keys foreground child failed"
wait_until pane_fg_differs fg:0.0 "$shell_pid" ||
	fail "pane_current_pid did not switch to foreground child"

child_pid=$($TMUX display-message -p -t fg:0.0 '#{pane_current_pid}') ||
	fail "get child_pid failed"
[ "$child_pid" != "$shell_pid" ] ||
	fail "expected child_pid != shell_pid ($shell_pid)"

$TMUX send-keys -t fg:0.0 C-c || fail "send-keys C-c failed"
wait_for_output "$shell_pid" \
	$TMUX display-message -p -t fg:0.0 '#{pane_current_pid}' ||
	fail "pane_current_pid did not return to shell_pid after C-c"

$TMUX set-option -g remain-on-exit on || fail "set remain-on-exit failed"
pane2=$($TMUX new-window -d -t fg: -P -F '#{pane_id}' 'true') ||
	fail "new-window remain-on-exit failed"
wait_for_output 1 $TMUX display-message -p -t "$pane2" '#{pane_dead}' ||
	fail "pane did not become dead"
dead_pid=$($TMUX display-message -p -t "$pane2" '#{pane_current_pid}') ||
	fail "display dead pane_current_pid failed"
[ -z "$dead_pid" ] ||
	fail "expected empty dead pane_current_pid, got '$dead_pid'"

exit 0
