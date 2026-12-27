#!/bin/sh

# back-to-indentation can move the cursor down to a row below the visible
# part of the history; the cursor must stay inside the pane.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestCMBTI$$ -f/dev/null"
$TMUX kill-server 2>/dev/null
trap "$TMUX kill-server 2>/dev/null" 0 1 15

# 26 empty lines, then one line of 160 spaces and X, which wraps over 3 rows.
$TMUX new -d -x80 -y24 \
	"printf '%26s' '' | tr ' ' '\n'; printf '%160sX' ''; sleep 100" || exit 1
sleep 1
$TMUX set -gw mode-keys emacs || exit 1

$TMUX copy-mode || exit 1
$TMUX send -X cursor-up \; send -X scroll-up || exit 1
$TMUX send -X back-to-indentation || exit 1
[ "$($TMUX display -p '#{copy_cursor_line}')" = "X" ] || exit 1
[ "$($TMUX display -p '#{copy_cursor_x}')" = "0" ] || exit 1
cy=$($TMUX display -p '#{copy_cursor_y}')
[ "$cy" -lt 24 ] || exit 1
$TMUX send -X scroll-down || exit 1
$TMUX has-session || exit 1

exit 0
