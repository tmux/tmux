#!/bin/sh

. ./regress-common.inc

# An empty user-keys entry is skipped when the key tree is built, like empty
# terminfo keys, and does not stop later entries from working.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

cd "$TMP" || exit 1
$TMUX -v new-session -d -s inner -x80 -y24 || exit 1
$TMUX set -s 'user-keys[0]' '' || exit 1
$TMUX set -s 'user-keys[1]' 'xyz' || exit 1
$TMUX bind -n User1 set -g @hit 1 || exit 1

# The key tree is built when a client with a terminal attaches.
$TMUX2 new-session -d -s outer -x80 -y24 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "inner client did not attach"

$TMUX2 send-keys -t outer xyz || exit 1
wait_for_output 1 $TMUX show -gv @hit || fail "User1 did not fire"

log=$(echo "$TMP"/tmux-server-*.log)
grep -q '(User1)$' "$log" || fail "User1 was not added"
grep -q '(User0)$' "$log" && fail "empty User0 was added"

exit 0
