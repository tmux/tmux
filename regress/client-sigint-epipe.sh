#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX="$TEST_TMUX -S$OUT/socket -f/dev/null"
pids=

cleanup()
{
	for pid in $pids; do
		kill "$pid" 2>/dev/null || true
	done
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

fail() { echo "$*" >&2; exit 1; }
file_has() { grep -Fx -- "$2" "$1" >/dev/null 2>&1; }
wait_ev()
{
	wait_for_output "$1" $TMUX wait-for -E -l window-renamed || fail "$2"
}

$TMUX new-session -d -s test 'exec sleep 100' || fail "new-session failed"
$TMUX set -wg automatic-rename off || fail "set automatic-rename failed"

# Unattached non-control clients exit non-zero on SIGINT and SIGTERM.
$TMUX wait-for sigint-test &
pid=$!; pids="$pid"
wait_for_output "client-$pid" $TMUX wait-for -l sigint-test || fail "waiter"
kill -INT "$pid" || fail "kill -INT failed"
wait_for_exit "$pid" || fail "client did not exit on SIGINT"
if wait "$pid"; then
	fail "client exited 0 on SIGINT"
fi
pids=
wait_for_output "" $TMUX wait-for -l sigint-test || fail "waiter left"

$TMUX wait-for sigterm-test &
tpid=$!; pids="$tpid"
wait_for_output "client-$tpid" $TMUX wait-for -l sigterm-test ||
	fail "term waiter"
kill -TERM "$tpid" || fail "kill -TERM failed"
wait_for_exit "$tpid" || fail "client did not exit on SIGTERM"
if wait "$tpid"; then
	fail "client exited 0 on SIGTERM"
fi
pids=
wait_for_output "" $TMUX wait-for -l sigterm-test || fail "term waiter left"

# Control clients ignore SIGINT.
mkfifo "$OUT/ctrl.in" || fail "mkfifo ctrl.in failed"
$TMUX -C <"$OUT/ctrl.in" >"$OUT/ctrl.out" 2>&1 &
cpid=$!; pids="$cpid"
exec 3>"$OUT/ctrl.in"
printf 'display-message -p ready\n' >&3
wait_until file_has "$OUT/ctrl.out" ready || fail "control not ready"
kill -INT "$cpid" || fail "kill -INT control failed"
printf 'display-message -p after-int\n' >&3
wait_until file_has "$OUT/ctrl.out" after-int || fail "control exited"
exec 3>&-
wait_for_exit "$cpid" || fail "control did not exit"
wait "$cpid" || fail "control failed"
pids=

# Unattached clients exit quietly on stdout EPIPE.
mkfifo "$OUT/fifo" || fail "mkfifo fifo failed"
$TMUX wait-for -E -v -F 0 window-renamed >"$OUT/fifo" &
ppid=$!; pids="$ppid"
head -n 1 <"$OUT/fifo" >"$OUT/pipe.out" &
hpid=$!; pids="$ppid $hpid"
wait_ev "client-$ppid" "epipe waiter"
$TMUX rename-window -t test:0 pipe1 || fail "rename pipe1 failed"
wait "$hpid" || fail "head failed"
pids="$ppid"
[ -s "$OUT/pipe.out" ] || fail "missing pipe output"
$TMUX rename-window -t test:0 pipe2 || fail "rename pipe2 failed"
wait_for_exit "$ppid" || fail "client did not exit on EPIPE"
wait "$ppid" || fail "non-zero exit on EPIPE"
pids=
wait_ev "" "epipe waiter left"

# Non-EPIPE stdout write errors exit non-zero.
if [ -w /dev/full ]; then
	$TMUX wait-for -E -v -F 0 window-renamed >/dev/full &
	npid=$!; pids="$npid"
	wait_ev "client-$npid" "full waiter"
	$TMUX rename-window -t test:0 full1 || fail "rename full1 failed"
	wait_for_exit "$npid" || fail "client hung on ENOSPC"
	if wait "$npid"; then
		fail "client exited 0 on ENOSPC"
	fi
	pids=
	wait_ev "" "full waiter left"
fi

exit 0
