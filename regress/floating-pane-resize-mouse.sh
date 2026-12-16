#!/bin/sh

# A floating pane keeps the resize edges chosen at the start of a drag.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -Lresize-inner-$$ -f/dev/null"
OUTER="$TEST_TMUX -Lresize-outer-$$ -f/dev/null"

# Stop both servers after each test run.
cleanup()
{
	$OUTER kill-server >/dev/null 2>&1
	$INNER kill-server >/dev/null 2>&1
}
trap cleanup 0 1 15

# Report the failing drag and its geometry.
fail()
{
	echo "$*" >&2
	exit 1
}

# Send a mouse event, then wait until the client has processed it.
mouse()
{
	$INNER set -g @mouse-ready '' || exit 1
	sequence=$(printf '\033[<%s;%s;%s%s\033[24~' \
	    "$1" "$(($2 + 1))" "$(($3 + 1))" "$4")
	$OUTER send-keys -t outer:0.0 -l "$sequence" || exit 1
	wait_for_output done $INNER show -gv @mouse-ready || exit 1
}

# Reset the pane and find its border coordinates in window cells.
reset_pane()
{
	$INNER resize-pane -t "$FLOAT" -x 22 -y 10 || exit 1
	$INNER move-pane -t "$FLOAT" -X "${1:-30}" -Y "${2:-10}" || exit 1
	set -- $($INNER display -p -t "$FLOAT" \
	    '#{pane_left} #{pane_top} #{pane_width} #{pane_height}')
	start_left=$1
	start_top=$2
	start_width=$3
	start_height=$4
	left=$(($1 - 1))
	top=$(($2 - 1))
	right=$(($1 + $3))
	bottom=$(($2 + $4))
	case "$scrollbar" in
	left) left=$((left - 4)) ;;
	right) right=$((right + 4)) ;;
	esac
}

# Check both the size and position after a completed drag.
check_geometry()
{
	actual=$($INNER display -p -t "$FLOAT" \
	    '#{pane_left} #{pane_top} #{pane_width} #{pane_height}')
	expected="$((start_left + $2)) $((start_top + $3))"
	expected="$expected $((start_width + $4)) $((start_height + $5))"
	[ "$actual" = "$expected" ] ||
	    fail "$scrollbar $1: got $actual, expected $expected"
}

$INNER new-session -d -s inner -x 100 -y 40 'sleep 1000' || exit 1
$INNER set -g status off || exit 1
$INNER set -g window-size manual || exit 1
$INNER set -g mouse on || exit 1
$INNER set -g pane-border-status off || exit 1
$INNER set -g pane-scrollbars-style 'width=3,pad=1' || exit 1
$INNER bind -n F12 set -g @mouse-ready done || exit 1
# Leave room for the close button even on hosts with a long name.
FLOAT=$($INNER new-pane -d -PF '#{pane_id}' -T test -x 20 -y 8 -X 30 -Y 10 \
    'sleep 1000') || exit 1
$OUTER new-session -d -s outer -x 100 -y 40 'sleep 1000' || exit 1
$OUTER set -g status off || exit 1
$OUTER respawn-pane -k -t outer:0.0 "$INNER attach -t inner" || exit 1
wait_for_clients 1 $INNER || exit 1

for scrollbar in off left right; do
	if [ "$scrollbar" = off ]; then
		$INNER set -g pane-scrollbars off || exit 1
	else
		$INNER set -g pane-scrollbars on || exit 1
		$INNER set -g pane-scrollbars-position "$scrollbar" || exit 1
	fi

	# Cross a bottom corner while dragging a straight edge diagonally.
	reset_pane
	mouse 0 "$((left + 8))" "$bottom" M
	mouse 32 "$right" "$((bottom + 1))" M
	mouse 32 "$((right + 3))" "$((bottom + 2))" M
	mouse 0 "$((right + 3))" "$((bottom + 2))" m
	check_geometry 'bottom edge' 0 0 0 2

	reset_pane
	mouse 0 "$left" "$((top + 3))" M
	mouse 32 "$((left - 1))" "$bottom" M
	mouse 32 "$((left - 2))" "$((bottom + 2))" M
	mouse 0 "$((left - 2))" "$((bottom + 2))" m
	check_geometry 'left edge' -2 0 2 0

	reset_pane
	mouse 0 "$right" "$((top + 3))" M
	mouse 32 "$((right + 1))" "$bottom" M
	mouse 32 "$((right + 2))" "$((bottom + 2))" M
	mouse 0 "$((right + 2))" "$((bottom + 2))" m
	check_geometry 'right edge' 0 0 2 0

	# Only bottom corners include the inward horizontal neighbour.
	for corner in top-left top-right bottom-left bottom-right; do
		for neighbour in 0 1; do
			reset_pane
			case "$corner" in
			*-left) x=$((left + neighbour)) ;;
			*-right) x=$((right - neighbour)) ;;
			esac
			case "$corner" in
			top-*) y=$top ;;
			bottom-*) y=$bottom ;;
			esac

			# Expected changes to x, y, width and height.
			case "$corner:$neighbour" in
			top-left:0) set -- 2 2 -2 -2 ;;
			top-right:0) set -- 0 2 2 -2 ;;
			top-*:1) set -- 2 2 0 0 ;;
			bottom-left:*) set -- 2 0 -2 2 ;;
			bottom-right:*) set -- 0 0 2 2 ;;
			esac
			mouse 0 "$x" "$y" M
			mouse 32 "$((x + 1))" "$((y + 1))" M
			mouse 32 "$((x + 2))" "$((y + 2))" M
			mouse 0 "$((x + 2))" "$((y + 2))" m
			check_geometry "$corner neighbour=$neighbour" "$@"
		done
	done

	# The middle of the top border continues to move the whole pane.
	reset_pane
	mouse 0 "$((left + 8))" "$top" M
	mouse 32 "$((left + 9))" "$((top + 1))" M
	mouse 32 "$((left + 10))" "$((top + 2))" M
	mouse 0 "$((left + 10))" "$((top + 2))" m
	check_geometry 'top edge' 2 2 0 0
done

# The top-right neighbour remains part of the close button's mouse range.
$INNER set -g pane-scrollbars off || exit 1
scrollbar=off
$INNER set -g pane-border-status top || exit 1
$INNER bind -n MouseDown1Control9 set -g @close-button done || exit 1
reset_pane
wait_for_text '[x]' $OUTER capture-pane -p -t outer:0.0 -S "$top" -E "$top" ||
    fail 'close button missing from floating pane border'
mouse 0 "$((right - 1))" "$top" M
wait_for_output done $INNER show -gv @close-button || exit 1
mouse 32 "$((right + 1))" "$((top + 2))" M
mouse 0 "$((right + 1))" "$((top + 2))" m
check_geometry 'close button' 0 0 0 0

# Resize a pane far below the client, with a bottom status line visible.
$INNER set -g pane-border-status off || exit 1
$INNER set -g status on || exit 1
$INNER set -g status-position bottom || exit 1
$INNER resize-window -x 100 -y 500 || exit 1
CLIENT=$($INNER list-clients -F '#{client_name}') || exit 1
$INNER refresh-client -t "$CLIENT" -U 500 || exit 1
$INNER refresh-client -t "$CLIENT" -D 390 || exit 1
wait_for_output 390 $INNER display -p -c "$CLIENT" \
    '#{window_offset_y}' || exit 1
for part in bottom top-left top; do
	reset_pane 8 400
	case "$part" in
	bottom) x=$((left + 8)); y=$bottom; set -- 0 0 0 2 ;;
	top-left) x=$left; y=$top; set -- 2 2 -2 -2 ;;
	top) x=$((left + 8)); y=$top; set -- 2 2 0 0 ;;
	esac
	y=$((y - 390))
	mouse 0 "$x" "$y" M
	mouse 32 "$((x + 1))" "$((y + 1))" M
	mouse 32 "$((x + 2))" "$((y + 2))" M
	mouse 0 "$((x + 2))" "$((y + 2))" m
	check_geometry "panned $part" "$@"
done

# A right status column must not clamp a horizontally panned position.
$INNER set -g side-status right || exit 1
$INNER set -g side-status-width 3 || exit 1
$INNER resize-window -x 500 || exit 1
$INNER refresh-client -t "$CLIENT" -R 390 || exit 1
wait_for_output 390 $INNER display -p -c "$CLIENT" \
    '#{window_offset_x}' || exit 1
reset_pane 400 400
x=$((right - 390))
y=$((top + 3 - 390))
mouse 0 "$x" "$y" M
mouse 32 "$((x + 1))" "$((y + 1))" M
mouse 32 "$((x + 2))" "$((y + 2))" M
mouse 0 "$((x + 2))" "$((y + 2))" m
check_geometry 'panned right edge' 0 0 2 0

# Drag the left border into the status column and back into the pane area.
$INNER set -g side-status left || exit 1
$INNER set -g side-status-width 8 || exit 1
reset_pane 390 400
y=$((top + 3 - 390))
mouse 0 8 "$y" M
mouse 32 7 "$y" M
mouse 32 6 "$y" M
check_geometry 'inside left status' 0 0 0 0
mouse 32 10 "$y" M
mouse 0 10 "$y" m
check_geometry 'back from left status' 2 0 -2 0

# Dragging the top border into the status line leaves the pane in place.
$INNER set -g status-position top || exit 1
reset_pane 400 390
x=$((left + 8 - 390 + 8))
mouse 0 "$x" 1 M
mouse 32 "$x" 0 M
mouse 0 "$x" 0 m
check_geometry 'inside top status' 0 0 0 0

exit 0
