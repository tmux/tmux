#!/bin/sh

. ./regress-common.inc

# set-hook -R should only run hooks. The value of any other option is not a
# command list, so it should be an error.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $TMUX || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 1' 1 2 3 15

$TMUX new-session -d -s test 'cat' || fail "new-session failed"

for name in update-environment command-alias status-left status no-such-hook; do
	$TMUX set-hook -R $name 2>"$TMP/err" &&
		fail "set-hook -R $name succeeded"
	[ "$(cat "$TMP/err")" = "invalid hook: $name" ] ||
		fail "set-hook -R $name: $(cat "$TMP/err")"
done

# Hooks and user options still run, and it is not an error if they are not set.
$TMUX set-hook -g after-new-window 'set -g @ran hook' ||
	fail "set-hook after-new-window failed"
$TMUX set-hook -R after-new-window || fail "set-hook -R hook failed"
wait_for_output hook $TMUX show -gqv @ran || fail "hook did not run"
$TMUX set-hook -g @manual 'set -g @ran user' || fail "set-hook @manual failed"
$TMUX set-hook -R @manual || fail "set-hook -R @manual failed"
wait_for_output user $TMUX show -gqv @ran || fail "@manual did not run"
$TMUX set-hook -R pane-died || fail "set-hook -R pane-died failed"
$TMUX set-hook -R @unset || fail "set-hook -R @unset failed"

exit 0
