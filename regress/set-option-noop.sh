#!/bin/sh

. ./regress-common.inc

# Setting a user option (@*) or monitor-silence to its existing effective value
# should not redraw attached clients or reset silence timers.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export PATH TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
OUTER="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX="$TEST_TMUX -LtestB$$ -f/dev/null"
TTYLOG="$OUT/tty.out"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

$TMUX new-session -d -s main -n w0 -x 80 -y 24 'exec cat' ||
	fail "new-session failed"
$TMUX set-option -g status-interval 0 || fail "set status-interval failed"
$TMUX set-option -g status-right '' || fail "set status-right failed"

# Attach an inner client inside an outer tmux pane so client redraws show up
# as bytes written to the outer pane's pipe.
$OUTER new-session -d -s outer -x 80 -y 24 "exec $TMUX attach -t main" ||
	fail "outer new-session failed"
wait_for_clients 1 $TMUX || fail "inner client did not attach"
$OUTER pipe-pane -O "cat >>$TTYLOG" || fail "pipe-pane failed"

tty_bytes()
{
	if [ -f "$TTYLOG" ]; then
		wc -c < "$TTYLOG" | tr -d ' '
	else
		echo 0
	fi
}

tty_quiet()
{
	cur=$(tty_bytes)
	[ "$cur" = "$prev" ] && return 0
	prev=$cur
	return 1
}

settle_tty()
{
	prev=-1
	wait_until tty_quiet || fail "terminal output did not settle"
}

tty_grew()
{
	[ "$(tty_bytes)" -gt "$1" ]
}

# Wait for the initial attach redraw to finish before recording baselines.
$TMUX refresh-client || fail "initial refresh failed"
wait_until test -s "$TTYLOG" || fail "initial redraw produced no output"
settle_tty

assert_redraw()
{
	desc=$1
	shift
	before=$(tty_bytes)
	$TMUX "$@" || fail "$desc failed"
	wait_until tty_grew "$before" ||
		fail "$desc did not trigger a client redraw"
	settle_tty
}

assert_no_redraw()
{
	desc=$1
	shift
	before=$(tty_bytes)
	$TMUX "$@" || fail "$desc failed"
	$TMUX display-message -p ok >/dev/null || fail "sync failed"
	sleep 0.2
	after=$(tty_bytes)
	[ "$after" -eq "$before" ] ||
		fail "$desc unexpectedly redrew ($before -> $after bytes)"
}

# User option: first set redraws, duplicate set does not, new value redraws.
assert_redraw "set -wg @foo 1" set-option -wg @foo 1
assert_no_redraw "repeat set -wg @foo 1" set-option -wg @foo 1
assert_no_redraw "empty append @foo" set-option -awg @foo ''
assert_redraw "append @foo" set-option -awg @foo 0
assert_redraw "set -wg @foo 2" set-option -wg @foo 2

# Setting a pane option to its inherited value and unsetting it does not redraw.
assert_no_redraw "set -p @foo 2" set-option -p -t main:w0.0 @foo 2
val=$($TMUX show-options -pqv -t main:w0.0 @foo)
[ "$val" = 2 ] || fail "expected local pane @foo=2, got '$val'"
assert_no_redraw "unset -pu @foo" set-option -pu -t main:w0.0 @foo

# A different pane value redraws, and -wU redraws when only a pane had it set.
assert_redraw "set -p @foo 3" set-option -p -t main:w0.0 @foo 3
assert_redraw "unset -wU @foo" set-option -wU -t main:w0 @foo

# -wU clearing a pane override matching the inherited value does not redraw.
assert_no_redraw "set -p @foo 2 again" set-option -p -t main:w0.0 @foo 2
assert_no_redraw "unset -wU matching @foo" set-option -wU -t main:w0 @foo

# With -gwU the pane still inherits from its window.
assert_redraw "set window @local" set-option -w -t main:w0 @local window
assert_no_redraw "set matching pane @local" \
	set-option -p -t main:w0.0 @local window
assert_no_redraw "unset -gwU matching @local" set-option -gwU -t main:w0 @local
assert_redraw "set different pane @local" set-option -p -t main:w0.0 @local pane
assert_redraw "unset -gwU different @local" set-option -gwU -t main:w0 @local

# Session option matching the global value.
assert_redraw "set -g @sfoo" set-option -g @sfoo hello
assert_no_redraw "set -t main @sfoo" set-option -t main @sfoo hello
assert_no_redraw "unset -t main @sfoo" set-option -u -t main @sfoo

# after-set-option still fires when the user option value is unchanged.
assert_redraw "init @after_count" set-option -g @after_count ''
assert_redraw "set-hook after-set-option" set-hook -g after-set-option \
	'set-option -gF @after_count "#{@after_count}x"'
$TMUX set-option -wg @foo 2 || fail "noop set -wg @foo 2 with hook failed"
wait_for_output x $TMUX show-options -gqv @after_count ||
	fail "after-set-option did not fire on no-op set-option"
$TMUX set-hook -gu after-set-option || fail "unset after-set-option failed"
settle_tty

# Repeatedly setting monitor-silence to the same value does not reset the timer.
$TMUX new-window -d -t main -n w1 'exec cat' || fail "new-window w1 failed"
settle_tty
assert_redraw "set silence-action" set-option -g silence-action any
assert_redraw "set w1 monitor-silence 2" \
	set-option -w -t main:w1 monitor-silence 2
assert_no_redraw "repeat w1 monitor-silence 2" \
	set-option -w -t main:w1 monitor-silence 2

check_silence()
{
	$TMUX set-option -w -t main:w1 monitor-silence 2 ||
		fail "repeat w1 monitor-silence 2 failed"
	output_is 1 $TMUX display-message -pt main:w1 '#{window_silence_flag}'
}
wait_until check_silence || fail "no-op monitor-silence set reset the timer"

exit 0
