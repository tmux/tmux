#!/bin/sh

. ./regress-common.inc

# Test global named and cancellable run-shell -d -n timers.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export PATH TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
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

p0=$($TMUX new-session -d -s main -PF '#{pane_id}' 'exec sleep 100') ||
	fail "new-session main failed"
p1=$($TMUX split-window -d -t "$p0" -PF '#{pane_id}' 'exec sleep 100') ||
	fail "split-window failed"

# Named timer fires.
$TMUX set-option -g @out '' || fail "reset @out failed"
$TMUX run-shell -b -C -d 0.1 -n basic \
	'set-option -g @out fired' || fail "schedule basic failed"
wait_for_output fired $TMUX show-options -gqv @out ||
	fail "basic timer did not fire"

# Scheduling another timer with the same name replaces the first globally.
$TMUX set-option -g @out '' || fail "reset @out failed"
$TMUX run-shell -b -C -t "$p0" -d 0.3 -n debounce \
	'set-option -gF @out "#{@out}old"' || fail "schedule old failed"
$TMUX run-shell -b -C -t "$p1" -d 0.1 -n debounce \
	'set-option -gF @out "#{@out}new"' || fail "schedule new failed"
wait_for_output new $TMUX show-options -gqv @out ||
	fail "replacement timer did not fire"
sleep 0.5
val=$($TMUX show-options -gqv @out)
[ "$val" = new ] || fail "replaced timer still fired: '$val'"

# Omitting -d and command cancels a timer; a missing name is a no-op.
$TMUX set-option -g @out '' || fail "reset @out failed"
$TMUX run-shell -b -C -t "$p0" -d 0.2 -n cancelme \
	'set-option -g @out bad' || fail "schedule cancelme failed"
$TMUX run-shell -n cancelme || fail "cancel cancelme failed"
$TMUX run-shell -n nonexistent ||
	fail "cancel nonexistent should succeed"
sleep 0.4
val=$($TMUX show-options -gqv @out)
[ -z "$val" ] || fail "cancelled timer fired: '$val'"

# Format expansion with #{pane_id} keeps pane timers independent.
$TMUX set-option -g @p0 '' || fail "reset @p0 failed"
$TMUX set-option -g @p1 '' || fail "reset @p1 failed"
$TMUX run-shell -b -C -t "$p0" -d 0.2 -n 'mytimer_#{pane_id}' \
	'set-option -g @p0 ran' || fail "schedule p0 timer failed"
$TMUX run-shell -b -C -t "$p1" -d 0.2 -n 'mytimer_#{pane_id}' \
	'set-option -g @p1 ran' || fail "schedule p1 timer failed"
$TMUX run-shell -t "$p0" -n 'mytimer_#{pane_id}' ||
	fail "cancel p0 timer failed"
wait_for_output ran $TMUX show-options -gqv @p1 ||
	fail "p1 timer did not fire after cancelling p0"
sleep 0.3
val=$($TMUX show-options -gqv @p0)
[ -z "$val" ] || fail "p0 timer fired despite cancel: '$val'"

# Format expansion with #{session_id} keeps session timers independent.
$TMUX new-session -d -s other 'exec sleep 100' ||
	fail "new-session other failed"
$TMUX set-option -g @s0 '' || fail "reset @s0 failed"
$TMUX set-option -g @s1 '' || fail "reset @s1 failed"
$TMUX run-shell -b -C -t main -d 0.2 -n 'mytimer_#{session_id}' \
	'set-option -g @s0 ran' || fail "schedule main session timer failed"
$TMUX run-shell -b -C -t other -d 0.2 -n 'mytimer_#{session_id}' \
	'set-option -g @s1 ran' || fail "schedule other session timer failed"
$TMUX run-shell -t main -n 'mytimer_#{session_id}' ||
	fail "cancel main session timer failed"
wait_for_output ran $TMUX show-options -gqv @s1 ||
	fail "other session timer did not fire after cancelling main"
sleep 0.3
val=$($TMUX show-options -gqv @s0)
[ -z "$val" ] || fail "main session timer fired despite cancel: '$val'"
$TMUX kill-session -t other || fail "kill-session other failed"

# Cancelling a foreground timer wakes the waiting client.
$TMUX set-option -g @out '' || fail "reset @out failed"
$TMUX set-option -g @armed '' || fail "reset @armed failed"
$TMUX set-option -g @armed 1 \; run-shell -C -d 10 -n syncwait \
	'set-option -g @out bad' &
sync_pid=$!
wait_for_output 1 $TMUX show-options -gqv @armed ||
	fail "syncwait timer did not arm"
$TMUX run-shell -n syncwait || fail "cancel syncwait failed"
wait_for_exit "$sync_pid" || fail "synchronous run-shell waiter hung on cancel"
wait "$sync_pid" || fail "synchronous run-shell exited non-zero on cancel"
val=$($TMUX show-options -gqv @out)
[ -z "$val" ] || fail "cancelled synchronous timer ran command: '$val'"

# Killing a waiting client before cancelling the timer does not crash.
$TMUX set-option -g @out '' || fail "reset @out failed"
$TMUX set-option -g @armed '' || fail "reset @armed failed"
$TMUX set-option -g @armed 1 \; run-shell -C -d 10 -n killwait \
	'set-option -g @out bad' &
kill_pid=$!
wait_for_output 1 $TMUX show-options -gqv @armed ||
	fail "killwait timer did not arm"
kill -9 "$kill_pid" 2>/dev/null || true
wait "$kill_pid" 2>/dev/null || true
$TMUX run-shell -n killwait || fail "cancel killwait failed"

# Empty -n and invalid -d fail without clobbering existing timers.
$TMUX set-option -g @out '' || fail "reset @out failed"
$TMUX run-shell -b -C -t "$p0" -d 0.2 -n 'fmt_#{pane_id}' \
	'set-option -g @out kept' || fail "schedule fmt timer failed"
if $TMUX run-shell -n '' 2>/dev/null; then
	fail "empty -n name should fail"
fi
if $TMUX run-shell -n '#{?0,a,}' 2>/dev/null; then
	fail "empty format-expanded -n name should fail"
fi
for bad in -1 '' nan inf; do
	if $TMUX run-shell -b -C -t "$p0" -d "$bad" -n 'fmt_#{pane_id}' \
		'set-option -g @out bad' 2>/dev/null; then
		fail "invalid -d '$bad' should fail"
	fi
done
wait_for_output kept $TMUX show-options -gqv @out ||
	fail "invalid -d clobbered existing timer"

# A timer can reschedule itself with the same name.
$TMUX set-option -g @steps '' || fail "reset @steps failed"
$TMUX run-shell -b -C -d 0.05 -n self \
	"set-option -ga @steps 1 ; run-shell -b -C -d 0.05 -n self 'set-option -ga @steps 2'" ||
	fail "schedule self failed"
wait_for_output 12 $TMUX show-options -gqv @steps ||
	fail "self-rescheduling timer failed: $($TMUX show-options -gqv @steps)"

# Leave a pending timer for kill-server cleanup on exit.
$TMUX run-shell -b -C -d 60 -n pending 'set-option -g @out bad' ||
	fail "schedule pending failed"

$TMUX has-session -t main || fail "server died"
exit 0
