#!/bin/sh

. ./regress-common.inc

# kill-window -a in a grouped session keeps the target window. Killing a
# window synchronizes the group, which replaces the winlinks of the sessions
# after the first, so the target must not be found from its old winlink.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
stop_server $TMUX || exit 1
trap 'stop_server $TMUX' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

for target in 0 1 4 7; do
	$TMUX new-session -d -s main 'sleep 60' || exit 1
	for i in 1 2 3 4 5 6 7; do
		$TMUX new-window -d -t main:$i 'sleep 60' || exit 1
	done
	$TMUX new-session -d -s second -t main || exit 1

	id=$($TMUX display -p -t second:$target '#{window_id}')
	$TMUX kill-window -a -t second:$target ||
		fail "kill-window -a -t second:$target failed"

	for s in main second; do
		left=$($TMUX list-windows -t $s -F '#{window_id}' | tr '\n' ' ')
		[ "$left" = "$id " ] ||
			fail "target $target ($id): $s has $left"
	done
	stop_server $TMUX || exit 1
done

exit 0
