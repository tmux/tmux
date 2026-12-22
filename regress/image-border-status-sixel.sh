#!/bin/sh

# A SIXEL emitted immediately after creating a floating pane must not erase
# pane-border-status text. Exercise the same queued new; newp; send-keys path
# used by the reported reproduction, then repeat it with two tiled panes.

. ./regress-common.inc
. ./image-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -Libss$$ -f/dev/null"
TMUX2="$TEST_TMUX -Libss-outer$$ -f/dev/null"
FIXTURE=$(pwd)/monkey-2.sixel.txt

DIR=$(test_tmpdir) || exit 1
trap 'stop_servers; rm -rf "$DIR"' 0

# The fixture is taller than the floating pane. Check that it scrolled
# this pane and reached the client before inspecting the border titles.
image_drawn()
{
	lines=$($TMUX display -p '#{history_size}') || return 1
	[ "$lines" -gt 0 ] || return 1
	esc=$(printf '\033')
	grep -aEq "${esc}P[0-9;]*q[^${esc}]*${esc}" "$DIR/output"
}

check_titles()
{
	wait_until image_drawn || exit 1
	$TMUX2 capture-pane -p >"$DIR/screen" || exit 1
	for title in "$@"; do
		if ! grep -Fq "$title" "$DIR/screen"; then
			cat "$DIR/screen" >&2
			echo "missing border title $title" >&2
			exit 1
		fi
	done
}

$TMUX new-session -d -s inner -x 100 -y 30 sh || exit 1
image_check_support $TMUX
$TMUX set -g status off || exit 1
$TMUX set -g pane-border-status top || exit 1
$TMUX set -g pane-border-format '#{pane_title}' || exit 1
$TMUX set -as terminal-features ',*:sixel' || exit 1
BASE=$($TMUX display -p '#{pane_id}') || exit 1
$TMUX select-pane -t "$BASE" -T TILED0 || exit 1

$TMUX2 new-session -d -x 100 -y 30 "$TMUX attach -t inner" || exit 1
wait_for_text TILED0 $TMUX2 capture-pane -p || exit 1
$TMUX2 pipe-pane -O "cat >>'$DIR/output'" || exit 1

# Queue the image command with creation so it targets the new active pane.
$TMUX new-pane -T FLOAT0 sh \; send-keys "cat '$FIXTURE'" Enter || exit 1
check_titles TILED0 FLOAT0

$TMUX select-pane -t "$BASE" || exit 1
TILED1=$($TMUX split-window -h -d -PF '#{pane_id}' sh) || exit 1
$TMUX select-pane -t "$TILED1" -T TILED1 || exit 1
wait_for_text TILED1 $TMUX2 capture-pane -p || exit 1
: >"$DIR/output"
$TMUX new-pane -T FLOAT1 sh \; send-keys "cat '$FIXTURE'" Enter || exit 1
check_titles TILED0 TILED1 FLOAT1

exit 0
