#!/bin/sh

. ./regress-common.inc

# Clicking a window on the side status line, including the current window,
# dispatches the SideStatus binding with that window.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	$TMUX2 kill-server >/dev/null 2>&1
	$TMUX kill-server >/dev/null 2>&1
}
trap cleanup 0 1 15

fail()
{
	echo "$*" >&2
	exit 1
}

# Click row $1 of the side status line and check the binding got $2.
click()
{
	# Wait for the previous click to expire and the new ranges to be drawn.
	sleep 0.4
	$TMUX set -g @click none || exit 1
	seq=$(printf '\033[<0;3;%sM\033[<0;3;%sm' "$1" "$1")
	$TMUX2 send-keys -t outer:0.0 -l "$seq" || fail "send mouse failed"
	wait_for_output "$2" $TMUX show -gv @click ||
		fail "row $1: expected '$2'"
}

$TMUX new-session -d -s inner -n zero -x 60 -y 20 'sleep 100' || exit 1
$TMUX new-window -d -n one 'sleep 100' || exit 1
$TMUX new-window -d -n two 'sleep 100' || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -g status off || exit 1
$TMUX set -g side-status left || exit 1
$TMUX bind -n MouseDown1SideStatus \
    set -gF @click '#{mouse_status_range} #{window_name}' || exit 1
$TMUX bind -n MouseDown1SideStatusDefault set -g @click default || exit 1
for suffix in Status StatusDefault StatusLeft StatusRight Control0 Control9; do
	$TMUX bind -n "MouseDown1$suffix" set -g @click horizontal || exit 1
done
for suffix in Left Right Control0 Control9; do
	$TMUX bind -n "MouseDown1SideStatus$suffix" \
	    set -g @click "$suffix" || exit 1
done
$TMUX2 new-session -d -s outer -x 60 -y 20 'sleep 100' || exit 1
$TMUX2 set -g status off || exit 1
$TMUX2 respawn-pane -k -t outer:0.0 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "inner client did not attach"

# The current window is first, then in the middle of the list.
click 1 'window zero'
click 2 'window one'
click 4 default
$TMUX select-window -t inner:1 || exit 1
click 1 'window zero'
click 2 'window one'
click 3 'window two'

# A range closed in the same style as the line break ends on its own row.
$TMUX set -g side-status-format '#[range=user|foo]one#[norange,nl]two' ||
    exit 1
click 1 'foo one'
click 2 default

# A range still open at a line break carries on to the next row.
$TMUX set -g side-status-format '#[range=user|foo]one#[nl]two#[norange]' ||
    exit 1
click 1 'foo one'
click 2 'foo one'

# Format ranges use side status events, including left, right and controls.
for range in left right control\|0 control\|9; do
	$TMUX set -g side-status-format "#[range=$range]one#[norange]" ||
	    exit 1
	case "$range" in
	left) click 1 Left ;;
	right) click 1 Right ;;
	control\|0) click 1 Control0 ;;
	control\|9) click 1 Control9 ;;
	esac
done
$TMUX bind -n MouseDown1SideStatus \
    set -gF @click '#{mouse_status_range}' || exit 1
$TMUX set -g side-status-format '#[range=pane|#{pane_id}]one#[norange]' ||
    exit 1
click 1 pane

exit 0
