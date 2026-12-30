#!/bin/sh

# Sizing a new floating pane must not retransmit images in other panes.
# Wait for the initial creation redraw before checking subsequent drag steps.

. ./image-noflash-common.inc

$TMUX new-session -d -s inner -x 60 -y 20 "printf '$SIXEL_HEADER'; exec sh" ||
	exit 1
$TMUX set -g mouse on || fail "set mouse failed"

image_check_support $TMUX
$TMUX set -as terminal-features ',*:sixel' || exit 1

start_capture 60 20
assert_image_reached

mouse()
{
	seq=$(printf '\033[<%s' "$1")
	$TMUX2 send-keys -t "$OUTER" -l "$seq" || fail "send-keys failed"
}

check_size()
{
	wait_for_output "1:$1" $TMUX display -p -t inner:.1 \
	    '#{pane_floating_flag}:#{pane_width}x#{pane_height}' ||
	    fail "floating pane did not resize to $1"
}

# The initial motion creates the floating pane and can redraw the image.
mouse '16;30;10M'
mouse '48;35;12M'
check_size 4x1
sleep 0.3
: >"$TMP"

# Only subsequent changes in size must avoid retransmission.
mouse '48;38;13M'
check_size 7x2
mouse '48;40;15M'
check_size 9x4
mouse '16;40;15m'

# Allow the last redraw to reach the capture.
sleep 1
assert_no_retransmit "while sizing a new floating pane"

exit 0
