#!/bin/sh

# Check floating pane splits at and around the minimum window size.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -Lfloating-split-$$ -f/dev/null"
trap '$TMUX kill-server 2>/dev/null' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

# Start each case with a fresh pane at the left and top margins.
setup()
{
	$TMUX new-window '' || exit 1
	pane=$($TMUX new-pane -dPF '#{pane_id}' -x 7 -y 7 -X 3 -Y 1 '') ||
	    exit 1
	$TMUX resize-window -x "$1" -y "$2" || exit 1
}

no_space()
{
	setup "$1" "$2"
	size=${1}x$2
	shift 2
	before=$($TMUX list-panes -F "#{pane_id} $geometry") || exit 1
	for flags in "$@"; do
		out=$($TMUX split-window -d "$flags" -t "$pane" '' 2>&1) &&
		    fail "split-window $flags succeeded in $size"
		[ "$out" = "no space for a new pane" ] ||
		    fail "split-window $flags in $size: $out"
		after=$($TMUX list-panes -F "#{pane_id} $geometry") || exit 1
		[ "$before" = "$after" ] ||
		    fail "split-window $flags in $size changed panes"
	done
	$TMUX kill-window || exit 1
}

# Check the target and new pane, in that order.
check_split()
{
	setup "$1" "$2"
	new=$($TMUX split-window -dPF "$geometry" "$3" -t "$pane" '') || exit 1
	old=$($TMUX display-message -p -t "$pane" "$geometry") || exit 1
	if [ "$old" != "$4" ] || [ "$new" != "$5" ]; then
		fail "split-window $3 in ${1}x$2: got '$old' '$new'," \
		    "expected '$4' '$5'"
	fi
	$TMUX kill-window || exit 1
}

geometry='#{pane_left},#{pane_top} #{pane_width}x#{pane_height}'
$TMUX new-session -d -x 80 -y 24 'cat' || exit 1

# The target itself cannot fit inside the margins.
no_space 6 24 -hb -h -hbf
no_space 80 3 -vb -v -vbf

# Two bordered panes need at least 12 columns or 8 rows.
no_space 11 24 -h -hb
no_space 80 7 -v -vb
check_split 12 24 -h   '4,2 1x5' '7,2 1x5'
check_split 12 24 -hbf '7,2 1x5' '4,2 1x20'
check_split 80 8 -v    '4,2 5x1' '4,5 5x1'
check_split 80 8 -vbf  '4,5 5x1' '4,2 72x1'

# The left or top pane gets the odd column or row.
check_split 13 24 -hb '8,2 1x5' '4,2 2x5'
check_split 80 9 -v   '4,2 5x2' '4,6 5x1'

# If both panes fit, only -f uses the spare column.
check_split 21 24 -h  '4,2 5x5' '11,2 5x5'
check_split 21 24 -hf '4,2 5x5' '11,2 6x20'

# Without borders the panes can be adjacent.
$TMUX set -gw pane-border-lines none || exit 1
no_space 7 24 -h
check_split 8 24 -h '3,1 1x7' '4,1 1x7'

exit 0
