#!/bin/sh

. ./regress-common.inc

# scroll-to-mouse needs a client and a mouse event. Without them, it should do
# nothing and leave the pane in copy mode.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 1' 1 2 3 15

state()
{
	$TMUX display-message -p -t test:0 '#{pane_mode}:#{scroll_position}'
}

check_scroll_to_mouse()
{
	before=$(state)
	$TMUX send-keys -t test:0 -X scroll-to-mouse ||
		fail "scroll-to-mouse failed $1"
	$TMUX send-keys -t test:0 -X scroll-to-mouse -e ||
		fail "scroll-to-mouse -e failed $1"
	[ "$(state)" = "$before" ] ||
		fail "scroll-to-mouse changed copy mode $1"
}

$TMUX new-session -d -s test -x 80 -y 24 'cat' || fail "new-session failed"
$TMUX copy-mode -t test:0 || fail "copy-mode failed"
[ "$(state)" = copy-mode:0 ] || fail "pane is not in copy mode"
check_scroll_to_mouse "with no client"

# With a client attached there is still no mouse event.
$TMUX2 new-session -d -s out -x 80 -y 24 "$TMUX attach -t test" ||
	fail "outer new-session failed"
wait_for_clients 1 $TMUX || fail "client did not attach"
check_scroll_to_mouse "with a client but no mouse event"

exit 0
