#!/bin/sh

. ./regress-common.inc

# wait-for -w on a client waiting for a lock wakes it without the lock, so
# its wait-for -L must fail and the channel must stay locked. wait-for -w on
# a plain waiter still succeeds.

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

# Wait until channel $1 has a waiter and print its name.
waiter()
{
	i=0
	while :; do
		name=$($TMUX wait-for -l $1)
		[ -n "$name" ] && break
		[ $i -lt 50 ] || fail "nothing waiting on $1"
		sleep 0.1
		i=$((i + 1))
	done
	echo "$name"
}

$TMUX new-session -d || exit 1

# A plain waiter woken with -w succeeds.
$TMUX wait-for w &
pid=$!
$TMUX wait-for -w "$(waiter w)" w || fail "wait-for -w on waiter failed"
wait $pid || fail "woken waiter failed"

# A locker woken with -w fails and does not get the lock.
$TMUX wait-for -L l || fail "first lock failed"
$TMUX wait-for -L l 2>/dev/null &
pid=$!
$TMUX wait-for -w "$(waiter l)" l || fail "wait-for -w on locker failed"
wait $pid && fail "woken locker succeeded"

# The channel is still locked, so another locker must wait for the unlock.
$TMUX wait-for -L l &
pid=$!
waiter l >/dev/null
kill -0 $pid 2>/dev/null || fail "second locker did not wait"
$TMUX wait-for -U l || fail "first unlock failed"
wait $pid || fail "second locker failed"
$TMUX wait-for -U l || fail "second unlock failed"
$TMUX wait-for -U l 2>/dev/null && fail "channel still locked"

exit 0
