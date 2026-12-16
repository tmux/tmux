#!/bin/sh

. ./regress-common.inc

# A synchronized update which an application finishes while copy mode is shown
# must not draw the base screen over copy mode, even once the safety timer ends
# the update. Leaving copy mode must then show the update.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)

DIR=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$DIR
export TMUX_TMPDIR

INNER="$TEST_TMUX -Li$$ -f/dev/null"
OUTER="$TEST_TMUX -Lo$$ -f/dev/null"

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $INNER || exit 1
	rm -rf "$DIR"
}
trap cleanup 0 1 15

fail()
{
	echo "$*" >&2
	exit 1
}

sync_ended()
{
	output_is 0 $INNER display-message -p -t inner:0.0 \
	    '#{synchronized_output_flag}'
}

$INNER new-session -d -s inner -x 40 -y 8 \
    "stty raw -echo; printf '\033]2;ready\007'; exec cat" || exit 1
$INNER set-option -g status off || exit 1
$INNER set-option -g window-size manual || exit 1
wait_for_output ready $INNER display-message -p '#{pane_title}' || exit 1
$OUTER new-session -d -s outer -x 40 -y 8 'sleep 100' || exit 1
$OUTER set-option -g status off || exit 1
$OUTER set-option -g window-size manual || exit 1
$OUTER respawn-pane -k -t outer:0.0 \
    "env TERM=screen $TEST_TMUX -Li$$ -f/dev/null attach -t inner" || exit 1
wait_for_clients 1 $INNER || exit 1
client=$($INNER list-clients -F '#{client_name}') || exit 1

$INNER copy-mode -t inner:0.0 || exit 1
wait_for_text '[0/0]' $OUTER capture-pane -p -t outer:0.0 ||
    fail "copy mode was not drawn"

# Finish one synchronized update, as programs like Claude Code wrap each frame.
printf '\033[?2026h\r\nupdate\033[?2026l' | $INNER load-buffer - || exit 1
$INNER paste-buffer -d -r -S -t inner:0.0 || exit 1
wait_for_text update $INNER capture-pane -p -t inner:0.0 ||
    fail "update did not reach the base screen"
wait_until sync_ended || fail "synchronized update did not end"

# A message sent after the update ended, on a line the update does not touch,
# shows that the client has received everything sent before it.
$INNER display-message -c "$client" -d 0 barrier || exit 1
wait_for_text barrier $OUTER capture-pane -p -t outer:0.0 ||
    fail "message was not drawn"
! output_has update $OUTER capture-pane -p -t outer:0.0 ||
    fail "base screen was drawn over copy mode"

# Leaving copy mode redraws the pane with the update.
$INNER send-keys -t inner:0.0 -X cancel || exit 1
wait_for_text update $OUTER capture-pane -p -t outer:0.0 ||
    fail "update did not appear after leaving copy mode"

exit 0
