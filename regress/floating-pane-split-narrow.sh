#!/bin/sh

# Splitting a floating pane in a window without enough space must fail instead
# of creating a pane with a negative size.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -Ltest -f/dev/null"
$TMUX kill-server 2>/dev/null

fail()
{
	echo "$1" >&2
	$TMUX kill-server 2>/dev/null
	exit 1
}

# split columns rows flags...
split()
{
	sx=$1; sy=$2; shift 2
	$TMUX new-session -d -x 80 -y 24 "sleep 100" || fail "new-session failed"
	PANE=$($TMUX new-pane -d -x 5 -y 5 -P -F '#{pane_id}' "sleep 100") ||
		fail "new-pane failed"
	$TMUX resize-window -x $sx -y $sy || fail "resize-window failed"
	OUT=$($TMUX split-window -d "$@" -t "$PANE" "sleep 100" 2>&1)
	[ "$OUT" = "no space for a new pane" ] ||
		fail "split-window $* for ${sx}x$sy: '$OUT'"
	$TMUX kill-server || fail "server exited after split-window $*"
	sleep 0.2
}

split 6 24 -hb
split 6 24 -h
split 6 24 -hbf
split 80 3 -vb
split 80 3 -v
split 80 3 -vbf

exit 0
