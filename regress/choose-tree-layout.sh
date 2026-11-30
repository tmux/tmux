#!/bin/sh

. ./regress-common.inc

# Pane creation changes the layout behind the chooser, keeping its list and
# preview visible until the chooser exits.
PATH=/bin:/usr/bin
TERM=screen
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

capture()
{
	$TMUX2 capture-pane -p -t out:0
}

keys()
{
	$TMUX send-keys -t "$host" "$@" || fail "send-keys failed"
}

# Check the chooser still occupies its original rectangle.
check_view()
{
	wait_for_output "$geometry" $TMUX display -p -t "$host" \
	    '#{pane_left},#{pane_top},#{pane_width},#{pane_height}' ||
	    fail "pane creation resized or moved the chooser"
	wait_for_text "ROW $1 END" capture ||
	    fail "new pane is missing from tree"
	wait_for_text "PREVIEW $1" capture ||
	    fail "new pane has no thumbnail below the list"
	wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "pane creation closed the chooser"
}

# The selected new pane must be visible in the preview, below the list.
check_preview()
{
	$TMUX send-keys -t "$1" -l "$2" || exit 1
	$TMUX send-keys -t "$1" Enter || exit 1
	wait_for_text "$2" $TMUX capture-pane -p -t "$1" ||
	    fail "new pane did not receive input"
	wait_for_text "$2" capture || fail "new pane is missing from preview"
}

$TMUX new -d -s main -x 100 -y 40 'cat' || exit 1
host=$($TMUX display -p -t main:0 '#{pane_id}')
$TMUX set -g default-command cat || exit 1
$TMUX set -g status-interval 0 || exit 1
$TMUX set -g automatic-rename off || exit 1
$TMUX set -g tree-mode-preview-format 'PREVIEW #{pane_id}' || exit 1
$TMUX2 new -d -s out -x 100 -y 40 "$TMUX attach -t main" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
geometry=$($TMUX display -p -t "$host" \
    '#{pane_left},#{pane_top},#{pane_width},#{pane_height}')

# Exercise both the normal zoomed chooser and an explicit unzoomed chooser
# starting in a single-pane window.
for zoom in '-Z' ''; do
	$TMUX choose-tree -t "$host" $zoom -K '' \
	    -F 'ROW #{pane_id} END' || exit 1
	wait_for_text 'ROW ' capture || fail "tree did not open"

	# Split the active pane from the initial session selection.
	keys %
	wait_for_output 2 $TMUX display -p -t "$host" \
	    '#{window_panes}' || exit 1
	right=$($TMUX list-panes -t main:0 -F '#{pane_id}' | tail -1)
	check_view "$right"
	check_preview "$right" RIGHT_PREVIEW

	# Splitting the selected new pane must keep the chooser zoomed as well.
	keys '"'
	wait_for_output 3 $TMUX display -p -t "$host" \
	    '#{window_panes}' || exit 1
	bottom=$($TMUX list-panes -t main:0 -F '#{pane_id}' | tail -1)
	check_view "$bottom"
	check_preview "$bottom" BOTTOM_PREVIEW
	wait_for_text RIGHT_PREVIEW capture ||
	    fail "new split replaced the existing preview"

	keys '*'
	wait_for_output 4 $TMUX display -p -t "$host" \
	    '#{window_panes}' || exit 1
	floating=$($TMUX list-panes -t main:0 -F '#{pane_id}' | tail -1)
	check_view "$floating"
	check_preview "$floating" FLOAT_PREVIEW
	wait_for_text RIGHT_PREVIEW capture || fail "right preview disappeared"
	wait_for_text BOTTOM_PREVIEW capture ||
	    fail "bottom preview disappeared"

	# Returning to the window row shows all three new panes in the preview.
	keys Left
	wait_for_text RIGHT_PREVIEW capture || fail "right preview is missing"
	wait_for_text BOTTOM_PREVIEW capture || fail "bottom preview is missing"
	wait_for_text FLOAT_PREVIEW capture ||
	    fail "floating preview is missing"

	keys q
	wait_for_output 0 $TMUX display -p -t "$host" '#{window_zoomed_flag}' ||
	    fail "chooser left the edited layout zoomed"
	[ "$($TMUX display -p -t "$right" '#{pane_left}')" -gt 0 ] ||
	    fail "horizontal split is missing after exit"
	[ "$($TMUX display -p -t "$bottom" '#{pane_top}')" -gt 0 ] ||
	    fail "vertical split is missing after exit"
	wait_for_output 1 $TMUX display -p -t "$floating" \
	    '#{pane_floating_flag}' ||
	    fail "floating pane is missing after exit"
	wait_for_text FLOAT_PREVIEW capture || fail "floating pane is not shown"

	$TMUX kill-pane -t "$floating" || exit 1
	$TMUX kill-pane -t "$bottom" || exit 1
	$TMUX kill-pane -t "$right" || exit 1
done

exit 0
