#!/bin/sh

# Horizontal motion at the edge must not stop an active selection scroll.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	$TMUX2 kill-server >/dev/null 2>&1
	$TMUX kill-server >/dev/null 2>&1
}
trap cleanup 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

# Wait for a mouse update to reach the copy cursor before sampling scrolling.
wait_cursor()
{
	i=0
	while [ "$i" -lt 100 ]; do
		got=$($TMUX display-message -p \
		    '#{copy_cursor_x},#{copy_cursor_y},#{selection_active}')
		[ "$got" = "$1" ] && return 0
		sleep 0.05
		i=$((i + 1))
	done
	fail "copy cursor: got '$got', expected '$1'"
}

wait_scroll()
{
	start=$($TMUX display-message -p '#{scroll_position}')
	i=0
	while [ "$i" -lt 100 ]; do
		got=$($TMUX display-message -p '#{scroll_position}')
		[ "$got" -lt "$start" ] && return 0
		sleep 0.05
		i=$((i + 1))
	done
	fail "$1: scroll_position stayed at $start"
}

$TMUX new-session -d -s inner -x80 -y24 \
    'i=0; while [ "$i" -lt 1200 ]; do printf "%04d xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\n" "$i"; i=$((i + 1)); done; printf "ready\n"; exec sleep 60' || exit 1
$TMUX set -g status off || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -w mode-keys vi || exit 1
$TMUX set -s set-clipboard off || exit 1
$TMUX set -s copy-command '' || exit 1

$TMUX2 new-session -d -s outer -x80 -y24 'sleep 60' || exit 1
$TMUX2 set -g status off || exit 1
$TMUX2 respawn-pane -k "$TMUX attach -t inner" || exit 1

i=0
while [ -z "$($TMUX list-clients -F '#{client_name}')" ] ||
    ! $TMUX capture-pane -p | grep -q '^ready$'; do
	[ "$i" -lt 100 ] || fail 'client or history did not become ready'
	sleep 0.05
	i=$((i + 1))
done

$TMUX copy-mode || exit 1
$TMUX send-keys -X history-bottom || exit 1
$TMUX send-keys -X -N500 scroll-up || exit 1
seq=$(printf '\033[<0;10;12M\033[<32;10;13M')
$TMUX2 send-keys -l "$seq" || exit 1
wait_cursor '9,12,1'

# Enter the last text row vertically, keeping button 1 held. Establish that
# the timer is scrolling after the initial mouse update has been processed.
$TMUX2 send-keys -l "$(printf '\033[<32;10;24M')" || exit 1
wait_cursor '9,23,1'
wait_scroll 'vertical edge entry'

# Change column without changing row or releasing. No further mouse reports
# should be needed for the selection to keep scrolling.
$TMUX2 send-keys -l "$(printf '\033[<32;20;24M')" || exit 1
wait_cursor '19,23,1'
wait_scroll 'horizontal edge movement'

exit 0
