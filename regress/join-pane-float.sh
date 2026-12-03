#!/bin/sh

# join-pane -W and move-pane -W move a pane into a window as a floating pane
# without splitting or resizing existing tiled panes.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
DIR=$(mktemp -d) || exit 1

cleanup()
{
	$TMUX kill-server 2>/dev/null
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

run()
{
	$TMUX "$@" || fail "command failed: $*"
}

check()
{
	got=$(run display-message -p -t "$1" "$2") || exit 1
	[ "$got" = "$3" ] || fail "$1 $2: got '$got', expected '$3'"
}

check_fail()
{
	expected=$1
	shift
	out=$($TMUX "$@" 2>&1) && fail "unexpected success: $*"
	case "$out" in
	*"$expected"*) ;;
	*) fail "wrong error for '$*': got '$out', expected '$expected'" ;;
	esac
}

run new-session -d -s main -x 80 -y 24 'sleep 100'
run set -g window-size manual
left=$(run display-message -p -t main:0 '#{pane_id}') || exit 1
right=$(run split-window -h -dPF '#{pane_id}' -t "$left" 'sleep 100') || exit 1

# Watch SIGWINCH in a tiled pane to confirm floating joins do not resize it.
winch_pane=$(run split-window -v -dPF '#{pane_id}' -t "$right" \
    "sh -c 'trap \"echo winch >>$DIR/winch\" WINCH; echo ready >$DIR/ready; sleep 100'") ||
	exit 1
i=0
while [ ! -f "$DIR/ready" ] && [ "$i" -lt 50 ]; do
	sleep 0.1
	i=$((i + 1))
done
[ -f "$DIR/ready" ] || fail "tiled pane did not start"

left_geom=$(run display-message -p -t "$left" \
    '#{pane_left}:#{pane_top}:#{pane_width}:#{pane_height}') || exit 1
right_geom=$(run display-message -p -t "$right" \
    '#{pane_left}:#{pane_top}:#{pane_width}:#{pane_height}') || exit 1
winch_geom=$(run display-message -p -t "$winch_pane" \
    '#{pane_left}:#{pane_top}:#{pane_width}:#{pane_height}') || exit 1

# Pull panes from a stash session with join-pane -W and move-pane -W.
for cmd in join-pane move-pane; do
	run new-session -d -s stash -x 80 -y 24 'sleep 100'
	stash_p=$(run display-message -p -t stash:0 '#{pane_id}') || exit 1

	run "$cmd" -W -s "$stash_p" -t "$left" -x 30 -y 10 -X 8 -Y 3

	check "$stash_p" '#{session_name}:#{window_index}' 'main:0'
	check "$stash_p" '#{pane_floating_flag}:#{pane_active}' '1:1'
	check "$stash_p" '#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
	    '28:8:9:4'
	check "$left" '#{pane_left}:#{pane_top}:#{pane_width}:#{pane_height}' \
	    "$left_geom"
	check "$right" '#{pane_left}:#{pane_top}:#{pane_width}:#{pane_height}' \
	    "$right_geom"
	check "$winch_pane" '#{pane_left}:#{pane_top}:#{pane_width}:#{pane_height}' \
	    "$winch_geom"

	# The emptied stash window and session must have been destroyed.
	$TMUX has-session -t stash 2>/dev/null &&
	    fail "stash session still exists after $cmd -W"

	# Round-trip the floating pane out to a stash session and back.
	run new-session -d -s stash -x 80 -y 24 'sleep 100'
	run break-pane -d -s "$stash_p" -t stash:
	check "$stash_p" '#{session_name}:#{pane_floating_flag}' 'stash:0'
	run "$cmd" -W -s "$stash_p" -t "$left" -x 50% -y 50% -X 10% -Y 10%
	check "$stash_p" '#{session_name}:#{pane_floating_flag}' 'main:1'
	check "$stash_p" '#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
	    '38:10:9:3'

	run kill-pane -t "$stash_p"
	run kill-session -t stash
done

sleep 0.3
[ ! -s "$DIR/winch" ] || fail "tiled pane received SIGWINCH during floating join"

# Joining as floating must succeed even when the target window is too small
# for a tiled split.
small_w=$(run new-window -dPF '#{window_id}' -t main: 'sleep 100') || exit 1
run resize-window -t "$small_w" -x 2 -y 2
small_p=$(run display-message -p -t "$small_w" '#{pane_id}') || exit 1
run new-session -d -s stash -x 40 -y 12 'sleep 100'
stash_p=$(run display-message -p -t stash:0 '#{pane_id}') || exit 1
check_fail "no space for a new pane" \
    join-pane -s "$stash_p" -t "$small_p"
run join-pane -W -s "$stash_p" -t "$small_p" -x 3 -y 3 -X 0 -Y 0
check "$stash_p" '#{window_id}:#{pane_floating_flag}' "$small_w:1"
check "$small_p" '#{pane_width}:#{pane_height}' '2:2'
run kill-window -t "$small_w"

# -A floats above a zoomed target window without unzooming it; without -A
# the target window is unzoomed and PANE_FLOATOVERZOOM is cleared.
run select-pane -t "$left"
run resize-pane -Z -t "$left"
check "$left" '#{window_zoomed_flag}:#{pane_zoomed_flag}' '1:1'

run new-session -d -s stash -x 80 -y 24 'sleep 100'
stash_p=$(run display-message -p -t stash:0 '#{pane_id}') || exit 1
run join-pane -W -A -s "$stash_p" -t "$left" -x 20 -y 6 -X 5 -Y 2
check "$left" '#{window_zoomed_flag}:#{pane_zoomed_flag}' '1:1'
check "$stash_p" '#{pane_floating_flag}:#{pane_active}' '1:1'
check "$stash_p" '#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
    '18:4:6:3'
case "$(run display-message -p -t "$stash_p" '#{pane_flags}')" in
*A*) ;;
*) fail "missing A flag after join-pane -W -A" ;;
esac

# Unzooming must keep the joined float at its geometry.
run resize-pane -Z -t "$left"
check "$left" '#{window_zoomed_flag}' 0
check "$stash_p" '#{pane_floating_flag}:#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
    '1:18:4:6:3'

# Move the -A float to a stash window, re-zoom main:0, and pull it back with
# -A -d (staying detached on the zoomed pane) then without -A (unzooming).
run new-session -d -s stash -x 80 -y 24 'sleep 100'
run break-pane -d -s "$stash_p" -t stash:
run select-pane -t "$left"
run resize-pane -Z -t "$left"
run move-pane -W -A -d -s "$stash_p" -t "$left" -x 24 -y 8 -X 4 -Y 2
check "$left" '#{window_zoomed_flag}:#{pane_zoomed_flag}:#{pane_active}' '1:1:1'
check "$stash_p" '#{pane_floating_flag}:#{pane_active}' '1:0'
check "$stash_p" '#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
    '22:6:5:3'

run break-pane -d -s "$stash_p" -t stash:
run select-pane -t "$left"
run resize-pane -Z -t "$left"
run join-pane -W -s "$stash_p" -t "$left" -x 20 -y 6 -X 5 -Y 2
check "$left" '#{window_zoomed_flag}' 0
check "$stash_p" '#{pane_floating_flag}:#{pane_active}' '1:1'
case "$(run display-message -p -t "$stash_p" '#{pane_flags}')" in
*A*) fail "stale A flag remained after join-pane -W without -A" ;;
esac
run kill-pane -t "$stash_p"
run kill-session -t stash

# -d keeps focus on the original pane and window.
other_w=$(run new-window -dPF '#{window_id}' -t main: 'sleep 100') || exit 1
other_p=$(run display-message -p -t "$other_w" '#{pane_id}') || exit 1
other_p2=$(run split-window -dPF '#{pane_id}' -t "$other_p" 'sleep 100') || exit 1
run select-window -t "$other_w"
run select-pane -t "$other_p"
run select-pane -t "$left"
run join-pane -W -d -s "$other_p2" -t "$left" -x 20 -y 6 -X 5 -Y 2
check main '#{window_id}:#{pane_id}' "$other_w:$other_p"
check main:0 '#{pane_id}' "$left"
check "$other_p2" '#{window_index}:#{pane_floating_flag}:#{pane_active}' '0:1:0'

# Moving an already-floating pane from one window to another with move-pane -W.
run move-pane -W -s "$other_p2" -t "$other_p" -x 26 -y 8 -X 10 -Y 4
check "$other_p2" '#{window_id}:#{pane_floating_flag}:#{pane_active}' \
    "$other_w:1:1"
check "$other_p2" '#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
    '24:6:11:5'

# Existing move-pane -X/-Y without -W still repositions a float in place.
run move-pane -t "$other_p2" -X 15 -Y 6
check "$other_p2" '#{window_id}:#{pane_floating_flag}' "$other_w:1"
check "$other_p2" '#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
    '24:6:16:7'

# Pane-local pane-border-lines none is honoured on move-pane -W.
noborder=$(run new-pane -dPF '#{pane_id}' -t "$other_p" -B none \
    -x 20 -y 6 -X 4 -Y 2 'sleep 100') || exit 1
run move-pane -W -d -s "$noborder" -t "$left" -x 20 -y 6 -X 8 -Y 3
check "$noborder" '#{window_index}:#{pane_width}:#{pane_height}:#{pane_left}:#{pane_top}' \
    '0:20:6:8:3'
run kill-pane -t "$noborder"

# Moving a pane into a window updates its cached scrollbar_style.
run set-option -w -t "$other_w" pane-scrollbars on
run set-option -w -t "$other_w" pane-scrollbars-style 'width=3,pad=0'
sb_pane=$(run new-pane -dPF '#{pane_id}' -t "$left" -x 20 -y 6 -X 4 -Y 2 \
    'sleep 100') || exit 1
check "$sb_pane" '#{pane_width}' '18'
run move-pane -W -d -s "$sb_pane" -t "$other_p" -x 20 -y 6 -X 4 -Y 2
check "$sb_pane" '#{pane_width}' '15'
run kill-pane -t "$sb_pane"
run set-option -wu -t "$other_w" pane-scrollbars-style
run set-option -wu -t "$other_w" pane-scrollbars

# Error cases: same pane, invalid geometry, modal source/target.
check_fail "source and target panes must be different" \
    join-pane -W -s "$left" -t "$left"
check_fail "pane is already floating" \
    join-pane -W -s "$other_p2" -t "$other_p2"
check_fail "source and target panes must be different" \
    move-pane -W -s "$left" -t "$left"
check_fail "pane is already floating" \
    move-pane -W -s "$other_p2" -t "$other_p2"

run select-pane -t "$left"
run resize-pane -Z -t "$left"
check_fail "invalid width" \
    join-pane -W -A -s "$other_p2" -t "$left" -x 0 -y 6
check "$left" '#{window_zoomed_flag}:#{pane_zoomed_flag}' '1:1'
check "$other_p2" '#{window_id}' "$other_w"
run resize-pane -Z -t "$left"

modal=$(run new-pane -OPF '#{pane_id}' -t "$left" -x 20 -y 6 'sleep 100') ||
	exit 1
check_fail "pane is modal" join-pane -W -s "$modal" -t "$other_p"
check_fail "pane is modal" join-pane -W -s "$other_p2" -t "$modal"
check_fail "pane is modal" move-pane -W -s "$modal" -t "$other_p"
check_fail "pane is modal" move-pane -W -s "$other_p2" -t "$modal"
run kill-pane -t "$modal"

run kill-window -t "$other_w"
exit 0
