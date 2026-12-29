#!/bin/sh

. ./regress-common.inc

# Floating panes created from a zoomed chooser are offset from each other.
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

$TMUX new -d -s main -x 80 -y 24 'cat' || exit 1
host=$($TMUX display -p -t main:0 '#{pane_id}')
$TMUX2 new -d -s out -x 80 -y 24 "$TMUX attach -t main" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"

$TMUX choose-tree -Z -t "$host" -K '' || exit 1
wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
    fail "tree did not open"

for n in 1 2 3; do
	$TMUX send-keys -t "$host" '*' || exit 1
	wait_for_output $((n + 1)) $TMUX display -p -t main:0 \
	    '#{window_panes}' || fail "floating pane $n was not created"
done

# The floating panes are hidden while the window is zoomed.
$TMUX send-keys -t "$host" q || exit 1
wait_for_output 0 $TMUX display -p -t main:0 '#{window_zoomed_flag}' ||
    fail "chooser left the window zoomed"

positions=$($TMUX list-panes -t main:0 -f '#{pane_floating_flag}' \
    -F '#{pane_left},#{pane_top}')
[ "$(echo "$positions" | sort -u | wc -l)" -eq 3 ] ||
    fail "floating panes overlap: $positions"

exit 0
