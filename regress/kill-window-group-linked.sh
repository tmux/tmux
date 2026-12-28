#!/bin/sh

. ./regress-common.inc

# Killing a window whose last winlink in a grouped session goes away destroys
# every session in the group. If the window is also linked into another
# session, that session must still lose the window, whatever order the
# sessions are in. The same must happen when the pane exits.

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

for mode in kill exit; do
	for names in "a b c" "a c b" "b a c" "b c a" "c a b" "c b a"; do
		set -- $names
		if [ $mode = kill ]; then
			cmd='sleep 60'
		else
			cmd='cat'
		fi
		$TMUX new-session -d -s $1 -n W "$cmd" || exit 1
		$TMUX new-session -d -s $2 -t $1 || exit 1
		$TMUX new-session -d -s $3 -n own 'sleep 60' || exit 1
		$TMUX link-window -s $1:W -t $3:5 || exit 1

		if [ $mode = kill ]; then
			$TMUX kill-window -t $1:W || fail "$mode $names: kill"
		else
			$TMUX send-keys -t $3:5 C-d || exit 1
			i=0
			while $TMUX has-session -t =$1 2>/dev/null; do
				[ $i -lt 50 ] || fail "$mode $names: pane did not exit"
				sleep 0.1
				i=$((i + 1))
			done
		fi

		left=$($TMUX list-windows -t $3 -F '#{window_name}' 2>&1 |
		    tr '\n' ' ')
		[ "$left" = "own " ] || fail "$mode $names: $3 has $left"
		stop_server $TMUX || exit 1
	done
done

exit 0
