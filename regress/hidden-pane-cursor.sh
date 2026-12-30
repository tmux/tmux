#!/bin/sh

# Hide the cursor when all panes are hidden.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

# Stop the test servers.
cleanup()
{
	$TMUX kill-server >/dev/null 2>&1
	$TMUX2 kill-server >/dev/null 2>&1
}

# Report the failure and stop the test.
fail()
{
	echo "$*" >&2
	exit 1
}

# cursor EXPECTED
#
# Check whether the outer pane showing the inner client has a visible cursor.
cursor()
{
	wait_for_output "$1" $TMUX2 display-message -p -t "$OUTER" \
	    '#{cursor_flag}' || fail "expected cursor_flag $1"
}

trap cleanup 0
trap 'exit 1' 1 2 15
cleanup

$TMUX new-session -d -s inner -x 60 -y 12 'cat' || exit 1
a=$($TMUX display-message -p '#{pane_id}') || exit 1
b=$($TMUX split-window -dPF '#{pane_id}' 'cat') || exit 1
f=$($TMUX new-pane -dPF '#{pane_id}' -x 20 -y 4 -X 20 -Y 2 'cat') || exit 1

$TMUX2 new-session -d -x 60 -y 12 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "attach failed"
OUTER=$($TMUX2 list-panes -F '#{pane_id}' | head -1)
[ -n "$OUTER" ] || fail "No outer pane."

# A zoomed pane with a floating pane over it and another tiled pane: hide
# everything above the layout, then the remaining tiled pane.
$TMUX resize-pane -Z -t "$a" || fail "zoom failed"
$TMUX select-pane -t "$f" || fail "select failed"
cursor 1
$TMUX resize-pane -h -t "$f" || fail "hide failed"
$TMUX resize-pane -h -t "$a" || fail "hide failed"
$TMUX resize-pane -h -t "$b" || fail "hide failed"
for p in "$a" "$b" "$f"; do
	[ "$($TMUX display-message -p -t "$p" '#{pane_hidden_flag}')" = 1 ] ||
	    fail "$p is not hidden"
done
cursor 0

# Client input stops at tmux. Both root and prefix bindings still work.
$TMUX bind-key -n F2 set-option -g @root yes || fail "root binding"
$TMUX bind-key q set-option -g @prefix yes || fail "prefix binding"
$TMUX2 send-keys hidden Enter || fail "typing"
$TMUX2 send-keys -l "$(printf '\033[200~pasted\033[201~')" || fail "paste"
$TMUX set-buffer buffered || fail "set buffer"
$TMUX2 send-keys C-b ']' C-b C-b || fail "prefix input"
$TMUX send-keys implicit || fail "untargeted input"
$TMUX2 send-keys F2 C-b q || fail "bindings"
wait_for_output yes $TMUX show-options -gv @prefix || fail "prefix"
wait_for_output yes $TMUX show-options -gv @root || fail "root"
$TMUX send-keys -t "$b" direct Enter || fail "targeted input"
wait_for_text direct $TMUX capture-pane -pt "$b" || fail "direct input"
for p in "$a" "$b" "$f"; do
	if $TMUX capture-pane -pt "$p" |
	    grep -Eq 'hidden|pasted|buffered|implicit|\^B'; then
		fail "input reached hidden pane $p"
	fi
done

$TMUX paste-buffer -t "$b" || fail "targeted paste"
wait_for_text buffered $TMUX capture-pane -pt "$b" || fail "direct paste"
$TMUX send-prefix -t "$b" || fail "targeted prefix"
wait_for_text '^B' $TMUX capture-pane -pt "$b" || fail "direct prefix"

# Showing a pane brings the cursor back.
$TMUX select-pane -t "$b" || fail "select failed"
cursor 1

exit 0
