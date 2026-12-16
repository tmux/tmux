#!/bin/sh

. ./regress-common.inc

# run-shell -d without a command waits and does nothing, with or without -C.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
stop_server $TMUX || exit 1
trap 'stop_server $TMUX' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

$TMUX new-session -d 'sleep 60' || exit 1

$TMUX run-shell -d 0.1 || fail "run-shell -d failed"
$TMUX run-shell -C -d 0.1 || fail "run-shell -C -d failed"
$TMUX run-shell -b -C -d 0.1 || fail "run-shell -b -C -d failed"
sleep 0.3
$TMUX has-session || fail "server exited"

# A command given to -C still runs.
$TMUX run-shell -C -d 0.1 'set -g @ran 1' || fail "run-shell -C with a command failed"
[ "$($TMUX show -gqv @ran)" = 1 ] || fail "command did not run"

exit 0
