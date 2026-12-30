#!/bin/sh

# The zoom button on a pane's border must zoom the pane that was clicked, not
# the active pane.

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

$TMUX new-session -d -s inner -x 80 -y 24 'sleep 100' || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -g pane-border-status top || exit 1
# Long hostnames in the default titles can hide the border controls.
$TMUX select-pane -T left || exit 1
active=$($TMUX display-message -p '#{pane_id}') || exit 1
other=$($TMUX split-window -dhPF '#{pane_id}' -T right 'sleep 100') || exit 1

OUTER=$($TMUX2 new-session -dP -F '#{pane_id}' -x 80 -y 24 \
    "$TMUX attach -t inner") || exit 1
wait_for_text '[f][z][x]' $TMUX2 capture-pane -p -t "$OUTER" || exit 1

# The right hand pane's border ends with the buttons [f][z][x]; the zoom one is
# the middle button, at column 76 (1-based) on the first row.
seq=$(printf '\033[<0;76;1M\033[<0;76;1m')
$TMUX2 send-keys -t "$OUTER" -l "$seq" || fail "send-keys failed."
wait_for_output 1 $TMUX display-message -p -t "$other" '#{pane_zoomed_flag}' ||
    fail "clicked pane did not zoom"
got=$($TMUX display-message -p -t "$active" '#{pane_zoomed_flag}')
[ "$got" = "0" ] || fail "active pane zoomed flag '$got', expected '0'"

# A zoomed pane uses the window's tiled pane status position and borders.
height=$($TMUX display-message -p -t "$other" '#{window_height}') || exit 1
status_row()
{
	$TMUX2 capture-pane -p -t "$OUTER" | awk '/\[u\]/ {print NR}'
}
for type in joined separate separate-active; do
	$TMUX set -w pane-border-type "$type" || exit 1
	for status in top bottom off top-floating bottom-floating; do
		$TMUX set -w pane-border-status "$status" || exit 1
		case $status in
		top) row=1 ;;
		bottom) row=$height ;;
		*) row='' ;;
		esac
		wait_for_output "$row" status_row ||
		    fail "wrong zoomed status position with $type and $status"
	done
done
$TMUX set -w pane-border-type joined || exit 1
$TMUX set -w pane-border-status top || exit 1

# Only the zoomed pane shows the unzoom button. A floating pane above it is not
# zoomed so it shows the zoom button, whatever else is zoomed.
$TMUX new-pane -d -T float -x 40 -y 5 -X 20 -Y 3 'sleep 100' ||
    fail "new-pane failed."
buttons()
{
	$TMUX2 capture-pane -p -t "$OUTER" |
	    awk '{ u += gsub(/\[u\]/, ""); z += gsub(/\[z\]/, "") }
	    END { print u, z }'
}
wait_for_output '1 1' buttons || fail "expected one zoom and one unzoom button"

exit 0
