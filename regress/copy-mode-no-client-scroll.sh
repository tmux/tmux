#!/bin/sh

. ./regress-common.inc

# copy-mode -S can be called from a hook without an attached client.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$OUT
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
	rm -rf "$OUT"
}
trap cleanup EXIT
trap 'exit 1' 1 2 3 15

$TMUX new-session -d -s test 'sleep 300' || fail "new-session failed"
$TMUX set -g remain-on-exit on || fail "setting remain-on-exit failed"
$TMUX set-hook -g pane-died 'copy-mode -S' ||
	fail "setting pane-died hook failed"
$TMUX respawn-pane -k -t test:0 'exit 0' || fail "respawn-pane failed"

wait_for_output 1:copy-mode $TMUX display-message -p -t test:0 \
    '#{pane_dead}:#{pane_mode}' || fail "pane-died did not enter copy mode"

exit 0
