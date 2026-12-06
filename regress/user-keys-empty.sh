#!/bin/sh

. ./regress-common.inc

# An empty user-keys entry is skipped when the key tree is built, like empty
# terminfo keys, and does not stop later entries from working.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

$TMUX new-session -d -s inner -x80 -y24 || exit 1
$TMUX set -s 'user-keys[0]' '' || exit 1
$TMUX set -s 'user-keys[1]' 'xyz' || exit 1
$TMUX bind -n User0 set -ga @hit empty || exit 1
$TMUX bind -n C-Space set -ga @hit nul || exit 1
$TMUX bind -n User1 set -ga @hit xyz || exit 1

# The key tree is built when a client with a terminal attaches.
$TMUX2 new-session -d -s outer -x80 -y24 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "inner client did not attach"

# A NUL byte must still be C-Space. The later user key must also match.
$TMUX2 send-keys -t outer C-Space xyz || exit 1
wait_for_output nulxyz $TMUX show -gv @hit || fail "unexpected key bindings fired"

exit 0
