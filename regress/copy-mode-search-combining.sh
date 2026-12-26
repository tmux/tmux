#!/bin/sh

# Regex search must find matches after combining and wide characters.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -u -LtestA$$ -f/dev/null"
stop_server $TMUX || exit 1
trap 'stop_server $TMUX' 0
trap 'exit 1' 1 2 3 15

$TMUX new -d -x40 -y10 "printf 'e\314\201t beta 界e\n'; exec cat" || exit 1
wait_for_text 'beta 界e' $TMUX capturep -p || exit 1

$TMUX copy-mode || exit 1
$TMUX send-keys -X search-backward 'e+' || exit 1
[ "$($TMUX display-message -p '#{search_count}')" = 3 ] || exit 1
for x in 10 4 0; do
	[ "$($TMUX display-message -p '#{copy_cursor_x}')" = "$x" ] || exit 1
	$TMUX send-keys -X search-again || exit 1
done
[ "$($TMUX display-message -p '#{copy_cursor_x}')" = 10 ] || exit 1

# Check that the match includes the character after the wide cell.
$TMUX send-keys -X start-of-line || exit 1
$TMUX send-keys -X search-forward '界e+' || exit 1
[ "$($TMUX display-message -p '#{copy_cursor_x}')" = 8 ] || exit 1
[ "$($TMUX display-message -p '#{search_match}')" = '界e' ] || exit 1

# Overwrite a tab with a multibyte character, then RGB spaces with a tab.
$TMUX new-window "printf '\t\réX\n\033[38;2;1;2;3m        \r\tX\n'; exec cat" ||
	exit 1
wait_for_text "$(printf '\tX')" $TMUX capturep -p || exit 1
$TMUX copy-mode || exit 1
$TMUX send-keys -X search-backward 'X+' || exit 1
[ "$($TMUX display-message -p '#{copy_cursor_x}')" = 8 ] || exit 1
$TMUX send-keys -X search-again || exit 1
[ "$($TMUX display-message -p '#{copy_cursor_x}')" = 1 ] || exit 1

exit 0
