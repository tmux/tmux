#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S$OUT/socket -f/dev/null"
pid=

cleanup()
{
	if [ -n "$pid" ]; then
		kill -KILL "$pid" 2>/dev/null
		wait "$pid" 2>/dev/null
	fi
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

check_exit()
{
	wait_for_exit "$pid" || fail "$1 did not exit"
	status=0
	wait "$pid" || status=$?
	pid=
	[ "$status" -eq "$2" ] || fail "$1 exited $status, expected $2"
}

$TMUX new-session -d -s test || fail "new-session failed"

for sig in INT TERM HUP; do
	$TMUX wait-for blocked &
	pid=$!
	wait_for_output "client-$pid" $TMUX wait-for -l blocked ||
		fail "client did not register for SIG$sig"
	kill -"$sig" "$pid" || fail "could not send SIG$sig"
	check_exit "command client on SIG$sig" 1
	wait_for_output "" $TMUX wait-for -l blocked || fail "waiter left"
done

# Control clients ignore SIGINT and exit successfully on SIGTERM and SIGHUP.
mkfifo "$OUT/control" || exit 1
for sig in TERM HUP; do
	: >"$OUT/output"
	$TMUX -C attach -t test <"$OUT/control" >"$OUT/output" &
	pid=$!
	exec 3>"$OUT/control"
	echo 'display-message -p ready' >&3
	wait_until grep -qx ready "$OUT/output" || fail "control client not ready"
	kill -INT "$pid" || fail "could not send SIGINT"
	echo 'display-message -p after-int' >&3
	wait_until grep -qx after-int "$OUT/output" || fail "control client lost"
	kill -"$sig" "$pid" || fail "could not send SIG$sig"
	check_exit "control client on SIG$sig" 0
	exec 3>&-
done

# Close the only reader before letting the client write to the pipe.
mkfifo "$OUT/pipe" || exit 1
$TMUX wait-for write \; display-message -p output \; wait-for blocked \
    >"$OUT/pipe" &
pid=$!
: <"$OUT/pipe"
$TMUX wait-for -S write || fail "could not release writer"
check_exit "command client on EPIPE" 0

if [ -w /dev/full ]; then
	$TMUX display-message -p output \; wait-for blocked >/dev/full &
	pid=$!
	check_exit "command client on ENOSPC" 1
fi

exit 0
