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

# The hook runs for the chooser on the sender's queue.
for lost in sender chooser; do
	$TMUX choose-tree -t "$pane" -N || exit 1
	$TMUX send-keys -t "$pane" w &
	sender=$!
	wait_for_output "$client" $TMUX wait-for -l gate || exit 1
	if [ "$lost" = sender ]; then
		kill -KILL "$sender" || exit 1
	else
		$TMUX detach-client -t "$client" || exit 1
	fi
	wait_for_output '' $TMUX wait-for -l gate || exit 1
	wait_for_exit "$sender" || exit 1
	wait "$sender" 2>/dev/null || :
	output_is '' $TMUX show -gqv @resumed || exit 1
	if [ "$lost" = sender ]; then
		$TMUX send-keys -t "$pane" q || exit 1
	fi
done
