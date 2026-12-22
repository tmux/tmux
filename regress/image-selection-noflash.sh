#!/bin/sh

# Moving a copy-mode selection cursor must not retransmit unchanged images.

. ./image-noflash-common.inc

# The image, at the top of the pane, followed by enough plain lines that the
# cursor can move down through it and past it without the view needing to
# scroll.
$TMUX new-session -d -s inner -x 40 -y 20 \
    "printf '$SIXEL_HEADER'; for i in \$(seq 1 15); do echo line\$i; done; exec sh" ||
	exit 1
image_check_support $TMUX
wait_for_text line15 $TMUX capture-pane -p || fail "pane output missing"
$TMUX set -as terminal-features ',*:sixel' || exit 1

start_capture 40 20
assert_image_reached

# Enter copy-mode, scroll to the top (where the image is) and select down
# through it one cursor step at a time - the view does not need to scroll
# for any of this, since the image is already at the top of what is
# visible.
$TMUX copy-mode -t inner || fail "copy-mode failed"
$TMUX send-keys -X history-top || fail "history-top failed"
output_is 0:0 $TMUX display -p '#{copy_cursor_y}:#{scroll_position}' ||
	fail "selection did not start at the top"
sleep 0.2
: >"$TMP"
$TMUX send-keys -X begin-selection || fail "begin-selection failed"
i=0
while [ $i -lt 6 ]; do
	$TMUX send-keys -X cursor-down || fail "cursor-down failed"
	sleep 0.15
	i=$((i + 1))
done
output_is 1:6:0 $TMUX display -p \
    '#{selection_present}:#{copy_cursor_y}:#{scroll_position}' ||
	fail "selection did not move six rows without scrolling"

# Allow the last redraw to reach the capture.
sleep 0.5
assert_no_retransmit "while just moving the selection cursor"

exit 0
