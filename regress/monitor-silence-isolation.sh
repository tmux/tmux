#!/bin/sh

. ./regress-common.inc

# Changing monitor-silence on one window only resets that window's silence
# timer. Changing the global option only resets windows inheriting it.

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

$TMUX new-session -d -s main -n w0 'exec cat' || fail "new-session failed"
$TMUX new-window -d -t main -n w1 'exec cat' || fail "new-window w1 failed"
$TMUX new-window -d -t main -n w2 'exec cat' || fail "new-window w2 failed"
$TMUX new-window -d -t main -n w3 'exec cat' || fail "new-window w3 failed"
$TMUX set-option -g silence-action any || fail "set silence-action failed"

# Changing monitor-silence on w1 does not reset w0's silence timer.
$TMUX set-option -w -t main:w0 monitor-silence 2 ||
	fail "set w0 monitor-silence failed"

i=0
fired=0
while [ "$i" -lt 15 ]; do
	sleep 0.4
	val=$((10 + (i % 3)))
	$TMUX set-option -w -t main:w1 monitor-silence "$val" ||
		fail "set w1 monitor-silence failed"
	if [ "$($TMUX display-message -pt main:w0 '#{window_silence_flag}')" = 1 ]; then
		fired=1
		break
	fi
	i=$((i + 1))
done
[ "$fired" -eq 1 ] ||
	fail "w0 silence timer was starved by w1 monitor-silence updates"

# Unsetting monitor-silence on w1 also leaves w0 alone.
$TMUX set-option -w -t main:w0 monitor-silence 0 || fail "clear w0 failed"
$TMUX select-window -t main:w1 || fail "select w1 failed"
$TMUX select-window -t main:w0 || fail "select w0 failed"
output_is 0 $TMUX display-message -pt main:w0 '#{window_silence_flag}' ||
	fail "w0 silence flag was not cleared"
$TMUX set-option -w -t main:w0 monitor-silence 2 || fail "arm w0 failed"

i=0
while [ "$i" -lt 15 ]; do
	sleep 0.4
	$TMUX set-option -w -t main:w1 monitor-silence 20 || fail "set w1 failed"
	$TMUX set-option -wu -t main:w1 monitor-silence || fail "unset w1 failed"
	if output_is 1 $TMUX display-message -pt main:w0 '#{window_silence_flag}'; then
		break
	fi
	i=$((i + 1))
done
[ "$i" -lt 15 ] ||
	fail "w0 silence timer was starved by unsetting w1 monitor-silence"
$TMUX set-option -w -t main:w0 monitor-silence 0 || fail "disable w0 failed"

# Changing global monitor-silence does not reset w3, which has a local value.
$TMUX set-option -w -t main:w3 monitor-silence 2 ||
	fail "set w3 local monitor-silence failed"

i=0
fired=0
while [ "$i" -lt 15 ]; do
	sleep 0.4
	val=$((20 + (i % 3)))
	$TMUX set-option -wg monitor-silence "$val" ||
		fail "set global monitor-silence failed"
	if [ "$($TMUX display-message -pt main:w3 '#{window_silence_flag}')" = 1 ]; then
		fired=1
		break
	fi
	i=$((i + 1))
done
[ "$fired" -eq 1 ] ||
	fail "w3 local silence timer was reset by global monitor-silence updates"

# Setting global monitor-silence starts the timer on w2, which inherits it.
$TMUX set-option -wg monitor-silence 1 ||
	fail "set global monitor-silence 1 failed"
wait_for_output 1 $TMUX display-message -pt main:w2 '#{window_silence_flag}' ||
	fail "w2 did not inherit global monitor-silence"

# Unsetting w3's local override makes it inherit global monitor-silence.
$TMUX set-option -w -t main:w3 monitor-silence 0 || fail "clear w3 failed"
$TMUX select-window -t main:w3 || fail "select w3 failed"
$TMUX select-window -t main:w0 || fail "select w0 failed"
$TMUX set-option -wu -t main:w3 monitor-silence || fail "unset w3 failed"
wait_for_output 1 $TMUX display-message -pt main:w3 '#{window_silence_flag}' ||
	fail "w3 did not inherit global monitor-silence after unset"

exit 0
