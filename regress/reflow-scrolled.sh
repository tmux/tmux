#!/bin/sh

# A reflow must keep track of which lines can be scrolled back onto the screen:
# lines pushed off the screen, but not lines from before it was cleared.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

cleanup()
{
	$TMUX kill-server >/dev/null 2>&1
}
trap cleanup 0 1 15

fail()
{
	echo "$*" >&2
	exit 1
}

# Each line is 110 wide, so two rows at 80, three at 40 and one at 160.
LINES_SH='lines() {
	i=1
	while [ $i -le $2 ]; do
		printf "%s %-105s|\n" $1 $i
		i=$((i + 1))
	done
}'
CLEAR="printf '\033[H\033[2J'"

# Start a program in a new 80x24 window and wait for it.
start()
{
	name=$1
	$TMUX new-window -k -t :5 'exec sleep 1000' || exit 1
	$TMUX resize-window -t :5 -x 80 -y 24 || exit 1
	$TMUX respawn-window -k -t :5 "$LINES_SH
	    $2; printf ready; exec sleep 1000" || exit 1
	wait_for_text ready $TMUX capture-pane -t :5.0 -p || exit 1
}

resize()
{
	for size; do
		$TMUX resize-window -t :5 -x "${size%x*}" -y "${size#*x}" ||
		    exit 1
	done
}

# Check how many new and old lines are on the screen, how many rows of the
# history can come back and that the cursor is still after the text.
check()
{
	screen=$($TMUX capture-pane -t :5.0 -p) || exit 1
	new=$(printf '%s\n' "$screen" | grep -c '^new')
	old=$(printf '%s\n' "$screen" | grep -c '^old')
	rows=$($TMUX display -t :5.0 -p '#{history_scrolled}') || exit 1
	x=$($TMUX display -t :5.0 -p '#{cursor_x}') || exit 1
	[ "$new $old $rows $x" = "$2 $3 $4 5" ] ||
	    fail "$name, $1: got $new new, $old old, $rows rows, x $x"
}

$TMUX new-session -d -x 80 -y 24 || exit 1
$TMUX set -g window-size manual || exit 1

# A short output after a clear always fits on the screen.
for sizes in '80x24' '80x50' '80x24 80x14 80x24' '40x24' '40x50' \
    '40x24 40x50' '40x24 80x24' '40x50 80x24' '160x24' '160x50' \
    '160x24 80x24' '160x24 80x24 80x50' \
    '160x24 80x24 160x24 80x24' '160x50 80x24' \
    '160x50 80x24 160x50 80x24 80x50' '160x24 40x24 40x50' \
    '50x15 80x24'; do
	start cleared "lines old 60; $CLEAR; lines new 6"
	resize $sizes
	check "$sizes" 6 0 0
done

# A longer one does not, but comes back when there is room.
start 'long output' "lines old 60; $CLEAR; lines new 40"
check 80x24 11 0 57
resize 40x24
check 40x24 7 0 97
resize 160x24
check 160x24 23 0 17
resize 80x24
check '80x24 again' 11 0 57
resize 80x10
check 80x10 4 0 71
resize 80x100
check 80x100 40 0 0

# Without a clear everything comes back.
start 'no clear' 'lines new 40'
check 80x24 11 0 57
resize 40x24 40x130
check '40x24 40x130' 40 0 0

# Zoom and split a pane.
start zoom "lines old 60; $CLEAR; lines new 6"
$TMUX split-window -dh -t :5.0 'exec sleep 1000' || exit 1
$TMUX resize-pane -Z -t :5.0 || exit 1
$TMUX resize-pane -Z -t :5.0 || exit 1
$TMUX resize-pane -Z -t :5.0 || exit 1
check 'split and zoomed' 6 0 0
$TMUX kill-pane -a -t :5.0 || exit 1
check closed 6 0 0
$TMUX split-window -dv -t :5.0 'exec sleep 1000' || exit 1
$TMUX kill-pane -a -t :5.0 || exit 1
check 'split and closed again' 6 0 0
$TMUX split-window -dh -t :5.0 'exec sleep 1000' || exit 1
$TMUX split-window -dv -t :5.0 'exec sleep 1000' || exit 1
$TMUX kill-pane -t :5.1 || exit 1
$TMUX kill-pane -t :5.1 || exit 1
check 'split twice and both closed' 6 0 0
$TMUX split-window -dh -t :5.0 'exec sleep 1000' || exit 1
$TMUX split-window -dv -t :5.0 'exec sleep 1000' || exit 1
$TMUX resize-pane -Z -t :5.0 || exit 1
check 'split twice and zoomed' 6 0 0

# Print some text in a new 8x3 window, resize it and check what is shown.
text()
{
	name=$1
	$TMUX new-window -k -t :5 'exec sleep 1000' || exit 1
	$TMUX resize-window -t :5 -x 8 -y 3 || exit 1
	$TMUX respawn-window -k -t :5 "printf '$2'; exec sleep 1000" || exit 1
	wait_for_text NEW $TMUX capture-pane -t :5.0 -p || exit 1
	want=$(printf '%b' "$3")
	shift 3
	resize "$@"
	got=$($TMUX capture-pane -t :5.0 -pF) || exit 1
	[ "$got" = "$want" ] || fail "$name, $*: got $got"
}

# The last line of the screen may be marked as wrapped although the next line
# is only written after a clear.
WRAPPED='\033[1;2r\033[3HOLD-TEXTO\033[r\033[2JNEW'
text 'wrapped before clear' "$WRAPPED" '- NEW\n- \n- ' 9x3
text 'wrapped before clear' "$WRAPPED" '- NEW\n- \n- ' 7x3
text 'wrapped before clear' "$WRAPPED" '- NEW\n- \n- \n- ' 9x3 7x3 20x4

# If the cursor is after the last column, the first line since the clear is
# empty but wrapped.
text 'wrapped after clear' 'OLD-TEXT\033[2JNEW-LINE-ONE' \
    'W NEW-LINE-\n- ONE\n- ' 9x3

# An empty line with a prompt marker must not be used up.
PROMPT='OLD\033[2J\033[3H\033]133;A\033\\\033[HNEW-TEXT'
text 'prompt on empty line' "$PROMPT" 'W NEW-\n- TEXT\n- \nP ' 4x3 4x4

# Keep the empty line under the copy cursor when the text wraps.
text 'copy mode' 'OLD\033[H\033[2JNEW-TEXT' '- NEW-TEXT\n- ' 8x2
$TMUX copy-mode -t :5.0 || exit 1
$TMUX send-keys -t :5.0 -X cursor-down || exit 1
resize 4x2 8x2
output_is 0,1 $TMUX display -pt :5.0 '#{copy_cursor_x},#{copy_cursor_y}' ||
    fail 'copy cursor moved after reflow'

# Lines from before a clear on the screen must not count for a new program.
start 'before respawn' "lines old 60; $CLEAR; lines new 6"
resize 160x24
$TMUX respawn-window -k -t :5 "$LINES_SH
    lines new 40; printf ready; exec sleep 1000" || exit 1
wait_for_text ready $TMUX capture-pane -t :5.0 -p || exit 1
name=respawn
check 160x24 23 0 17
resize 160x50
check 160x50 40 0 0

exit 0
