#!/bin/sh

. ./regress-common.inc

# The prompt history can shrink under an open prompt when another client
# clears it. Moving up or down the history afterwards must not index past the
# end of the history.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$DIR
export TMUX_TMPDIR
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $INNER || exit 1
	rm -rf "$DIR"
}
trap cleanup 0 1 15

# Enter a line at a command prompt on client B, adding it to the history.
add_history()
{
	$INNER command-prompt -b -t "$B" 'set-option -g @b "%%"' || exit 1
	$INNER send-keys -K -c "$B" -l "$1" || exit 1
	$INNER send-keys -K -c "$B" Enter || exit 1
	wait_for_output "$1" $INNER show-option -gqv @b || \
		fail "history line $1 not entered"
}

# Open a prompt on client A and move three lines up the history, then clear
# the history and add a single new line from client B.
shrink_under_prompt()
{
	$INNER clear-prompt-history -T command || exit 1
	add_history one
	add_history two
	add_history three
	$INNER command-prompt -b -t "$A" 'set-option -g @a "%%"' || exit 1
	$INNER send-keys -K -c "$A" Up Up Up || exit 1
	$INNER clear-prompt-history -T command || exit 1
	add_history new
}

# Accept the prompt on client A and check what it ran with.
check_accepted()
{
	$INNER send-keys -K -c "$A" Enter || exit 1
	wait_for_output "$1" $INNER show-option -gqv @a || \
		fail "prompt accepted '$($INNER show-option -gqv @a)', not '$1'"
	$INNER has-session -t test || fail "server died"
}

$INNER new-session -d -s test -x80 -y24 'exec sleep 100' || exit 1
$INNER set-option -g status on || exit 1
$OUTER new-session -d -s outer -x80 -y24 "$INNER attach -t test" || exit 1
$OUTER split-window -t outer:0 "$INNER attach -t test" || exit 1
$OUTER set-option -g status off || exit 1
wait_for_clients 2 $INNER || fail "inner clients did not attach"
A=$($INNER list-clients -F '#{client_name}' | sed -n 1p)
B=$($INNER list-clients -F '#{client_name}' | sed -n 2p)

# Up past the end of the shrunken history stays on the oldest line.
shrink_under_prompt
$INNER send-keys -K -c "$A" Up || exit 1
$INNER has-session -t test || fail "server died moving up"
$INNER send-keys -K -c "$A" C-u Down Up || exit 1
check_accepted new

# Down from past the end of the shrunken history moves towards the input.
shrink_under_prompt
$INNER send-keys -K -c "$A" Down || exit 1
$INNER has-session -t test || fail "server died moving down"
$INNER send-keys -K -c "$A" Up || exit 1
check_accepted new

exit 0
