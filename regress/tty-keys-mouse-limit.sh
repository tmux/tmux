#!/bin/sh

. ./regress-common.inc

# SGR mouse positions outside the terminal must be limited to the last column
# and line. Without this, a drag from a very large position on the status line
# creates a floating pane with a size that has wrapped.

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
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 1' 1 2 3 15

mouse()
{
	seq=$(printf '\033[<%s;%s;%s%s' "$1" "$2" "$3" "$4")
	$TMUX2 send-keys -t out:0 -l "$seq" || fail "send mouse failed"
	sleep 0.2
}

$TMUX new-session -d -s test -x 80 -y 24 'cat' || fail "new-session failed"
$TMUX set -g mouse on || fail "set mouse failed"
$TMUX set -g status-position top || fail "set status-position failed"
$TMUX2 new-session -d -s out -x 80 -y 24 "$TMUX attach -t test" ||
	fail "outer new-session failed"
wait_for_clients 1 $TMUX || fail "client did not attach"

# Positions inside the terminal are not changed and others are limited.
$TMUX bind -n MouseDown1Pane set -gF @at '#{mouse_x},#{mouse_y}' ||
	fail "bind MouseDown1Pane failed"
for test in 5,6=4,4 80,24=79,22 81,25=79,22 1000,1000=79,22 \
    2147483649,2147483649=79,22; do
	at=${test%=*}
	$TMUX set -g @at '' || fail "set @at failed"
	mouse 0 "${at%,*}" "${at#*,}" M
	mouse 0 "${at%,*}" "${at#*,}" m
	wait_for_output "${test#*=}" $TMUX show -gv @at ||
		fail "wrong position for $at"
done

# Drag from a very large position on the status line.
$TMUX bind -n MouseDrag1StatusDefault new-pane -M 'cat' ||
	fail "bind MouseDrag1StatusDefault failed"
mouse 0 2147483649 1 M
mouse 32 2147483647 1 M
mouse 32 2147483646 1 M
mouse 0 2147483646 1 m
widths=$($TMUX list-panes -t test:0 -F '#{pane_width}') ||
	fail "server exited"
for width in $widths; do
	[ "$width" -le 80 ] || fail "pane is $width wide"
done

exit 0
