#!/bin/sh

. ./regress-common.inc

# The choose-client preview should fit in a short pane when the status line of
# the client is taller than the space left for it.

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

capture()
{
	$TMUX2 capture-pane -p -t out:0 2>/dev/null
}

$TMUX new-session -d -s test -x 80 -y 24 'cat' || fail "new-session failed"
$TMUX2 new-session -d -s out -x 80 -y 24 "$TMUX attach -t test" ||
	fail "outer new-session failed"
wait_for_clients 1 $TMUX || fail "client did not attach"

for position in top bottom; do
	$TMUX set -g status-position $position || fail "status-position failed"
	for status in on 2 3 4 5; do
		$TMUX set -g status $status || fail "status $status failed"
		for size in 5 6 7 8 9 10 11 12; do
			$TMUX resize-window -t test:0 -x 80 -y $size ||
				fail "resize-window $size failed"
			$TMUX choose-client -NN -t test:0 ||
				fail "$position, status $status, size $size"
			$TMUX send-keys -t test:0 q ||
				fail "$position, status $status, size $size"
		done
	done
done

exit 0
