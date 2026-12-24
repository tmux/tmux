#!/bin/sh

. ./regress-common.inc

# wait-for -w on a client waiting for a lock wakes it without the lock, so
# its wait-for -L must fail and the channel must stay locked. wait-for -w on
# a plain waiter still succeeds.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S$OUT/socket -f/dev/null"
trap 'stop_server $TMUX || exit 1; rm -rf "$OUT"' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

$TMUX new-session -d || exit 1

# A plain waiter woken with -w succeeds.
$TMUX wait-for w &
pid=$!
wait_for_output "client-$pid" $TMUX wait-for -l w || fail "no waiter on w"
$TMUX wait-for -w "client-$pid" w || fail "wait-for -w on waiter failed"
wait $pid || fail "woken waiter failed"

# A locker woken with -w fails and does not get the lock.
$TMUX wait-for -L l || fail "first lock failed"
$TMUX wait-for -L l 2>/dev/null &
pid=$!
wait_for_output "client-$pid" $TMUX wait-for -l l || fail "no waiter on l"
$TMUX wait-for -w "client-$pid" l || fail "wait-for -w on locker failed"
wait $pid && fail "woken locker succeeded"

# A control client gets the lock error inside a reply ending with %error.
$TMUX -C wait-for -L l </dev/null >"$OUT/control" &
pid=$!
wait_for_output "client-$pid" $TMUX wait-for -l l || fail "no control locker"
$TMUX wait-for -w "client-$pid" l || fail "wake control locker failed"
wait_for_exit "$pid" || fail "control locker did not exit"
wait "$pid" && fail "woken control locker succeeded"
control_reply_has "$OUT/control" "channel l still locked" %error ||
	fail "unexpected control reply: $(cat "$OUT/control")"

# The channel is still locked, so another locker must wait for the unlock.
$TMUX wait-for -L l &
pid=$!
wait_for_output "client-$pid" $TMUX wait-for -l l || fail "no second locker"
kill -0 $pid 2>/dev/null || fail "second locker did not wait"
$TMUX wait-for -U l || fail "first unlock failed"
wait $pid || fail "second locker failed"
$TMUX wait-for -U l || fail "second unlock failed"
$TMUX wait-for -U l 2>/dev/null && fail "channel still locked"

exit 0
