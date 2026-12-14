#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export TERM
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S$TMP/inner -f/dev/null"
OUTER="$TEST_TMUX -S$TMP/outer -f/dev/null"

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

$TMUX new -d -s host cat || exit 1
$OUTER new -d "$TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || exit 1
client=$($TMUX list-clients -F '#{client_name}')
pane=$($TMUX display -p -t host: '#{pane_id}')
$TMUX set-hook -g after-new-window 'wait-for gate; set -g @resumed 1' ||
    exit 1

# The sender can finish while the chooser's creation hook is blocked.
$TMUX choose-tree -t "$pane" -N || exit 1
$TMUX send-keys -t "$pane" w Enter \; set -g @sent 1 &
sender=$!
wait_for_output "$client" $TMUX wait-for -l gate || exit 1
wait_for_exit "$sender" || exit 1
wait "$sender" || exit 1
output_is 1 $TMUX show -gqv @sent || exit 1
output_is tree-mode $TMUX display -pt "$pane" '#{pane_mode}' || exit 1

# Disconnecting the chooser cancels the hook and its pending Enter.
$TMUX detach-client -t "$client" || exit 1
wait_for_output '' $TMUX wait-for -l gate || exit 1
output_is '' $TMUX show -gqv @resumed || exit 1
output_is tree-mode $TMUX display -pt "$pane" '#{pane_mode}' || exit 1
