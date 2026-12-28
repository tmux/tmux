#!/bin/sh

# Restore hidden panes in reverse order and activate each restored pane.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
$TMUX kill-server 2>/dev/null
trap '$TMUX kill-server 2>/dev/null' 0
trap 'exit 1' 1 2 15

# Report the failure and stop the test.
fail()
{
	echo "$*" >&2
	exit 1
}

# Run a tmux command and require success.
run()
{
	$TMUX "$@" || fail "failed: $*"
}

# Compare the pane format with its expected value.
check()
{
	got=$(run display-message -p -t "$1" "$2") || exit 1
	[ "$got" = "$3" ] || fail "$1 $2: got '$got', expected '$3'"
}

run new-session -d -x 80 -y 24
A=$(run display-message -p '#{pane_id}') || exit 1
B=$(run split-window -hdPF '#{pane_id}') || exit 1
X=$(run new-pane -dPF '#{pane_id}' -x 20 -y 8 '') || exit 1

# Tiled, floating and zoomed panes share one hide history.
run resize-pane -h -t "$B"
run resize-pane -h -t "$X"
run resize-pane -Z -t "$A"
run resize-pane -h -t "$A"
run resize-pane -H
check "$A" '#{pane_hidden_flag}:#{pane_zoomed_flag}:#{pane_active}' 0:1:1
check "$X" '#{pane_hidden_flag}' 1
check "$B" '#{pane_hidden_flag}' 1
run resize-pane -H
check "$X" '#{pane_hidden_flag}:#{pane_active}' 0:1
run resize-pane -H
check "$B" '#{pane_hidden_flag}:#{pane_active}' 0:1
check "$A" '#{pane_hidden_flag}:#{pane_zoomed_flag}' 0:0

# Unzooming the covering pane did not add it to the hide history.
run resize-pane -H
check "$B" '#{pane_active}' 1

run resize-pane -Z -t "$A"
run resize-pane -h -t "$A"
run select-pane -t "$B"

# Marking a hidden pane changes neither focus nor its hidden state.
run select-pane -m -t "$A"
check "$A" '#{pane_marked}:#{pane_hidden_flag}:#{pane_active}' 1:1:0
check "$B" '#{pane_active}' 1
run select-pane -M

# A detached split of a hidden zoomed pane leaves both panes hidden.
C=$(run split-window -dPF '#{pane_id}' -t "$A") || exit 1
check "$A" \
    '#{pane_hidden_flag}:#{pane_zoomed_flag}:#{pane_floating_flag}' 1:0:0
check "$C" '#{pane_hidden_flag}:#{pane_active}' 1:0
check "$B" '#{pane_active}' 1
run resize-pane -H
check "$C" '#{pane_hidden_flag}:#{pane_active}' 0:1
check "$A" '#{pane_hidden_flag}' 1
run resize-pane -H
check "$A" '#{pane_hidden_flag}:#{pane_active}' 0:1

# Deletion drops history; swapping carries it with the hidden position.
run resize-pane -h -t "$C"
run kill-pane -t "$C"
run resize-pane -h -t "$B"
run swap-pane -d -s "$A" -t "$B"
check "$A" '#{pane_hidden_flag}' 1
check "$B" '#{pane_hidden_flag}' 0
run resize-pane -H
check "$A" '#{pane_hidden_flag}:#{pane_active}' 0:1

run select-pane -t "$B"

# Detached restoration leaves focus alone and removes the pane from history.
run resize-pane -h -t "$A"
run resize-pane -dH
check "$A" '#{pane_hidden_flag}:#{pane_active}' 0:0
check "$B" '#{pane_active}' 1
run resize-pane -h -t "$A"
run resize-pane -dH -t "$A"
check "$A" '#{pane_hidden_flag}:#{pane_active}' 0:0
check "$B" '#{pane_active}' 1

# Ordinary selection still shows a hidden pane and runs the selection hook.
run set-hook -g after-select-pane 'set -gF @restored-pane "#{pane_id}"'
run resize-pane -h -t "$A"
got=$(run select-pane -t "$A" ';' display-message -p '#{pane_id}') || exit 1
[ "$got" = "$A" ] || fail "restored command target is '$got', expected '$A'"
check "$A" '#{@restored-pane}' "$A"

# An explicit target in another window leaves the current history alone.
run resize-pane -h -t "$B"
Y=$(run new-window -dPF '#{pane_id}' -n other) || exit 1
run resize-pane -h -t "$Y"
run resize-pane -H -t "$Y"
check "$Y" '#{pane_hidden_flag}:#{pane_active}' 0:1
check "$B" '#{pane_hidden_flag}' 1
run resize-pane -H
check "$B" '#{pane_hidden_flag}:#{pane_active}' 0:1

# -d retains its existing input-disabling meaning on select-pane.
run resize-pane -h -t "$A"
run select-pane -d -t "$A"
check "$A" '#{pane_hidden_flag}:#{pane_input_off}' 1:1
check "$B" '#{pane_active}' 1
run select-pane -e -t "$A"
run resize-pane -H
check "$A" '#{pane_hidden_flag}:#{pane_input_off}:#{pane_active}' 0:0:1

# Splitting a zoomed pane replaces the layout but keeps the hide order.
run resize-pane -Z -t "$A"
run resize-pane -h -t "$B"
run resize-pane -h -t "$X"
run split-window -d -t "$A"
run resize-pane -H
check "$X" '#{pane_hidden_flag}:#{pane_active}' 0:1
check "$B" '#{pane_hidden_flag}' 1
run resize-pane -H
check "$B" '#{pane_hidden_flag}:#{pane_active}' 0:1

# Invalid sizes must not reveal a pane or change which one is next.
run resize-pane -h -t "$A"
run resize-pane -h -t "$B"
for flag in -x -y -L; do
	if $TMUX resize-pane -t "$B" "$flag" bad 2>/dev/null; then
		fail "accepted invalid $flag"
	fi
	check "$B" '#{pane_hidden_flag}' 1
done
run resize-pane -H
check "$B" '#{pane_active}:#{pane_hidden_flag}' 1:0
check "$A" '#{pane_hidden_flag}' 1

# An occupied destination leaves the sole pane hidden in its window.
P=$(run new-window -dPF '#{pane_id}') || exit 1
run resize-pane -h -t "$P"
if $TMUX break-pane -ds "$P" -t :0 2>/dev/null; then
	fail "moved pane to occupied index"
fi
check "$P" '#{pane_hidden_flag}' 1
run select-window -t "$P"
run resize-pane -H
check "$P" '#{pane_hidden_flag}' 0

exit 0
