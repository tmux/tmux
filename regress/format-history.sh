#!/bin/sh

. ./input-common.inc

# Only the two lines scrolled after the clear can come back. Growing the
# alternate screen leaves them in history until the main screen returns.
start_cmd hist 10 4 '
	printf "old\033[H\033[2J1\n2\n3\n4\n5\n6\033[?1049h"
	read x
	printf "\033[?1049l"
	exec cat
'
saved='#{alternate_saved_width}x#{alternate_saved_height}'
history='#{history_size} #{history_scrolled}'
wait_for_output 1 $TMUX display -p -t hist: '#{alternate_on}' || exit 1
$TMUX resize-window -t hist: -x 12 -y 5 || exit 1
output_is '10x4 3 2' $TMUX display -p -t hist: "$saved $history" || exit 1

$TMUX send-keys -t hist: Enter || exit 1
wait_for_output 'x 2 1' $TMUX display -p -t hist: "$saved $history" || exit 1
