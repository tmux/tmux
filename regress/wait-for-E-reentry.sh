#!/bin/sh

. ./regress-common.inc

# Printing verbose output for wait-for -E on an attached client opens view
# mode, which synchronously fires pane-mode-entered and pane-mode-changed.
# That re-entry must not corrupt or double-free the waiter.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export PATH TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX="$TEST_TMUX -S$OUT/inner -f/dev/null"
TMUX2="$TEST_TMUX -S$OUT/outer -f/dev/null"

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

waiter_present()
{
	[ -n "$($TMUX wait-for -E -l "$1" 2>/dev/null)" ]
}

$TMUX new-session -d -s inner -x80 -y24 'exec sleep 100' ||
	fail "new-session inner failed"
$TMUX new-window -d -t inner -n bg 'exec sleep 100' ||
	fail "new-window bg failed"
$TMUX set -g @done 0 || fail "set @done failed"
$TMUX bind -n F6 'wait-for -E -v pane-mode-entered ; set -g @done 1' ||
	fail "bind F6 failed"
$TMUX bind -n F7 \
	"wait-for -E -v -F '#{==:#{current_mode},copy-mode}' \
	pane-mode-entered ; set -g @done 2" || fail "bind F7 failed"

$TMUX2 new-session -d -s outer -x80 -y24 "$TMUX attach -t inner" ||
	fail "new-session outer failed"
wait_for_clients 1 $TMUX || fail "inner client did not attach"

# One-shot wait-for -E -v on pane-mode-entered.
$TMUX2 send-keys -t outer F6 || fail "send-keys F6 failed"
wait_until waiter_present pane-mode-entered ||
	fail "F6 waiter did not register"
$TMUX copy-mode -t inner:bg || fail "copy-mode failed"
wait_for_output 1 $TMUX show -gqv @done ||
	fail "server crashed or F6 waiter did not finish"
wait_for_output "" $TMUX wait-for -E -l pane-mode-entered ||
	fail "F6 waiter was not removed"
wait_for_output view-mode \
	$TMUX display-message -p -t inner:0.0 '#{pane_mode}' ||
	fail "view-mode was not entered"
wait_for_text "event=pane-mode-entered" $TMUX2 capture-pane -p -t outer ||
	fail "verbose payload was not printed"

# Exit view-mode and copy-mode, then test filtered wait-for -E -v where the
# first event opens view-mode (firing pane-mode-entered again) without matching.
$TMUX copy-mode -q -t inner:0.0 || fail "cancel view-mode failed"
wait_for_output "" $TMUX display-message -p -t inner:0.0 '#{pane_mode}' ||
	fail "view-mode did not exit"
$TMUX copy-mode -q -t inner:bg || fail "cancel copy-mode failed"

$TMUX2 send-keys -t outer F7 || fail "send-keys F7 failed"
wait_until waiter_present pane-mode-entered ||
	fail "F7 waiter did not register"
$TMUX clock-mode -t inner:bg || fail "clock-mode failed"
wait_for_output view-mode \
	$TMUX display-message -p -t inner:0.0 '#{pane_mode}' ||
	fail "view-mode was not entered on non-matching event"
[ "$($TMUX show -gqv @done)" = 1 ] ||
	fail "filtered waiter woke on non-matching event"
waiter_present pane-mode-entered ||
	fail "filtered waiter disappeared on non-matching event"

$TMUX copy-mode -q -t inner:bg || fail "cancel clock-mode failed"
$TMUX copy-mode -t inner:bg || fail "second copy-mode failed"
wait_for_output 2 $TMUX show -gqv @done ||
	fail "filtered waiter did not wake on copy-mode"
wait_for_output "" $TMUX wait-for -E -l pane-mode-entered ||
	fail "F7 waiter was not removed"

$TMUX has-session -t inner || fail "server died"
exit 0
