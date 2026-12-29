#!/bin/sh

. ./regress-common.inc

# A split that fails for lack of space leaves the chooser zoomed.
PATH=/bin:/usr/bin
TERM=screen
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

capture()
{
	$TMUX2 capture-pane -p -t out:0
}

# Two panes in a window three columns wide leave no room to split either.
$TMUX new -d -s main -x 80 -y 24 'cat' || exit 1
$TMUX set -g window-size manual || exit 1
$TMUX resize-window -t main:0 -x 3 -y 10 || exit 1
$TMUX split-window -dh -t main:0 'cat' || exit 1
host=$($TMUX display -p -t main:0 '#{pane_id}')
$TMUX2 new -d -s out -x 80 -y 24 "$TMUX attach -t main" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"

$TMUX choose-tree -Z -t "$host" -K '' || exit 1
wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
    fail "tree did not open"
wait_for_output 1 $TMUX display -p -t main:0 '#{window_zoomed_flag}' ||
    fail "chooser did not start zoomed"

$TMUX send-keys -t "$host" % || exit 1
wait_for_text 'No space for a new pane' capture || fail "split did not fail"
wait_for_output 1 $TMUX display -p -t main:0 '#{window_zoomed_flag}' ||
    fail "failed split left the chooser unzoomed"
wait_for_output 2 $TMUX display -p -t main:0 '#{window_panes}' ||
    fail "failed split changed the window"

exit 0
