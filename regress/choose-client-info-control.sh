#!/bin/sh

. ./regress-common.inc

# choose-client -i should be able to show a control mode client, which has no
# terminal.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	exec 3>&-
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 1' 1 2 3 15

capture()
{
	$TMUX2 capture-pane -p -t out:0 2>/dev/null
}

$TMUX new-session -d -s test -x 100 -y 40 'cat' || fail "new-session failed"
$TMUX2 new-session -d -s out -x 100 -y 40 "$TMUX attach -t test" ||
	fail "outer new-session failed"
wait_for_clients 1 $TMUX || fail "client did not attach"

mkfifo "$TMP/in" || fail "mkfifo failed"
$TMUX -C attach -t test <"$TMP/in" >"$TMP/out" 2>&1 &
exec 3>"$TMP/in"
wait_for_clients 2 $TMUX || fail "control client did not attach"

$TMUX choose-client -i -t test:0 -F 'control=#{client_control_mode}' \
    -f '#{client_control_mode}' || fail "choose-client -i failed"
wait_for_text 'control=1' capture || fail "control client is not listed"
$TMUX has-session -t test || fail "server exited"

exit 0
