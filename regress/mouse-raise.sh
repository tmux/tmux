#!/bin/sh

# Hovering focuses a floating pane. Clicking it brings it to the front.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

trap 'stop_servers' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

# check PANE FORMAT EXPECTED
check()
{
	wait_for_output "$3" $TMUX display-message -p -t "$1" "$2" ||
	    fail "$1 $2: expected '$3'"
}

# mouse SEQUENCE: send the escape sequence to the inner client.
mouse()
{
	$TMUX2 send-keys -t "$OUTER" -l "$(printf "$1")" ||
	    fail "send-keys failed"
}

$TMUX new-session -d -s inner -x 80 -y 24 'sleep 100' || exit 1
$TMUX set -g status off || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -g focus-follows-mouse on || exit 1
A=$($TMUX display-message -p '#{pane_id}') || exit 1
X=$($TMUX new-pane -dPF '#{pane_id}' -x 20 -y 6 -X 5 -Y 8 \
    'printf "%13s%s" "" LEFT; exec sleep 100') || exit 1
Y=$($TMUX new-pane -dPF '#{pane_id}' -x 20 -y 6 -X 18 -Y 8 \
    'printf RIGHT; exec sleep 100') || exit 1

OUTER=$($TMUX2 new-session -dP -F '#{pane_id}' -x 80 -y 24 \
    "$TMUX attach -t inner") || exit 1
wait_for_clients 1 $TMUX || exit 1

# Hovering focuses the lower float and preserves the stacking order.
check "$A" '#{pane_active}' 1
check "$Y" '#{pane_z}' 0
mouse '\033[<35;12;12M\033[<35;14;13M'
check "$X" '#{pane_active}' 1
check "$Y" '#{pane_z}' 0
wait_for_text RIGHT $TMUX2 capture-pane -p -t "$OUTER" ||
    fail 'hover covered the front pane'

# Clicking the same pane after hover still raises it.
mouse '\033[<0;14;12M\033[<0;14;12m'
check "$X" '#{pane_active}:#{pane_z}' '1:0'
wait_for_text LEFT $TMUX2 capture-pane -p -t "$OUTER" ||
    fail 'click did not redraw the overlapping panes'

# Clicking inside a pane still raises a floating pane, as before.
mouse '\033[<0;32;12M\033[<0;32;12m'
check "$Y" '#{pane_active}:#{pane_z}' '1:0'
mouse '\033[<0;14;12M\033[<0;14;12m'
check "$X" '#{pane_active}:#{pane_z}' '1:0'

# A zoomed pane that is active under a floating pane is not raised by clicking
# inside it, but is raised by clicking on its border.
$TMUX set -g pane-border-status top || exit 1
$TMUX resize-pane -Z -t "$A" || fail "zoom failed"
$TMUX select-pane -t "$Y" || fail "select failed"
$TMUX select-pane -t "$A" || fail "select failed"
check "$A" '#{pane_zoomed_flag}:#{pane_active}' '1:1'
check "$Y" '#{pane_z}' 0
mouse '\033[<0;3;1M\033[<0;3;1m'
check "$A" '#{pane_z}' 0

exit 0
