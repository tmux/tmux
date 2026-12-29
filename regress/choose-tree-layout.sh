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

# Feed input through the attached client's terminal.
keys()
{
	$TMUX2 send-keys -t out:0 "$@" || fail "send-keys failed"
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
	wait_for_text "STARTED $1" capture ||
	    fail "new pane is missing from preview"
}

$TMUX new -d -s main -x 100 -y 40 'cat' || exit 1
host=$($TMUX display -p -t main:0 '#{pane_id}')
$TMUX set -g default-command 'echo STARTED $TMUX_PANE; exec cat' || exit 1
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
	check_preview "$right"

	# Splitting the selected new pane must keep the chooser zoomed as well.
	keys '"'
	wait_for_output 3 $TMUX display -p -t "$host" \
	    '#{window_panes}' || exit 1
	bottom=$($TMUX list-panes -t main:0 -F '#{pane_id}' | tail -1)
	check_view "$bottom"
	check_preview "$bottom"
	wait_for_text "STARTED $right" capture ||
	    fail "new split replaced the existing preview"

	keys '*'
	wait_for_output 4 $TMUX display -p -t "$host" \
	    '#{window_panes}' || exit 1
	floating=$($TMUX list-panes -t main:0 -F '#{pane_id}' | tail -1)
	check_view "$floating"
	check_preview "$floating"
	wait_for_text "STARTED $right" capture ||
	    fail "right preview disappeared"
	wait_for_text "STARTED $bottom" capture ||
	    fail "bottom preview disappeared"

	# Returning to the window row shows all three new panes in the preview.
	keys Left
	wait_for_text "STARTED $right" capture ||
	    fail "right preview is missing"
	wait_for_text "STARTED $bottom" capture ||
	    fail "bottom preview is missing"
	wait_for_text "STARTED $floating" capture ||
	    fail "floating preview is missing"

	keys q
	wait_for_output 0 $TMUX display -p -t "$host" '#{pane_in_mode}' || exit 1
	wait_for_output 0 $TMUX display -p -t "$host" '#{window_zoomed_flag}' ||
	    fail "chooser left the edited layout zoomed"
	[ "$($TMUX display -p -t "$right" '#{pane_left}')" -gt 0 ] ||
	    fail "horizontal split is missing after exit"
	[ "$($TMUX display -p -t "$bottom" '#{pane_top}')" -gt 0 ] ||
	    fail "vertical split is missing after exit"
	wait_for_output 1 $TMUX display -p -t "$floating" \
	    '#{pane_floating_flag}' ||
	    fail "floating pane is missing after exit"
	wait_for_text "STARTED $floating" capture ||
	    fail "floating pane is not shown"

	$TMUX kill-pane -t "$floating" || exit 1
	$TMUX kill-pane -t "$bottom" || exit 1
	$TMUX kill-pane -t "$right" || exit 1
done

# Splits and floating panes follow the selected session.
$TMUX new -d -s remote cat || exit 1
$TMUX choose-tree -s -O name -t "$host" -K '' || exit 1
keys Home Down %
wait_for_output 2 $TMUX display -p -t remote: '#{window_panes}' ||
    fail "split did not follow the selected session"
wait_for_output 1 $TMUX display -p -t main: '#{window_panes}' ||
    fail "split changed the chooser's window"
keys '*'
wait_for_output 3 $TMUX display -p -t remote: '#{window_panes}' ||
    fail "floating pane did not open in the selected window"
floating=$($TMUX list-panes -t remote: -F '#{pane_id}' | tail -1)
wait_for_output 1 $TMUX display -p -t "$floating" '#{pane_floating_flag}' ||
    fail "new pane in the selected window is not floating"
output_is 1 $TMUX display -p -t main: '#{window_panes}' ||
    fail "floating pane changed the chooser's window"
output_is main $TMUX list-clients -F '#{session_name}' ||
    fail "floating pane switched the client to the selected session"
keys q
wait_for_output 0 $TMUX display -p -t "$host" '#{pane_in_mode}' || exit 1

# An explicitly prezoomed pane remains zoomed when the chooser exits.
$TMUX resize-pane -Z -t "$host" || exit 1
$TMUX choose-tree -t "$host" -K '' || exit 1
keys %
wait_for_output 2 $TMUX display -p -t main: '#{window_panes}' ||
    fail "split failed in a prezoomed pane"
keys q
wait_for_output 0 $TMUX display -p -t "$host" '#{pane_in_mode}' || exit 1
wait_for_output 1 $TMUX display -p -t "$host" '#{pane_zoomed_flag}' ||
    fail "chooser unzoomed a previously zoomed pane"

# Output arriving after the initial prompt must update the preview.
$TMUX resize-pane -Z -t "$host" || exit 1
$TMUX set -g mouse on || exit 1
$TMUX choose-tree -Z -t "$host" -K '' || exit 1
keys %
wait_for_output 3 $TMUX display -p -t main:0 '#{window_panes}' || exit 1
new=$($TMUX list-panes -t main:0 -F '#{pane_id}' | sed -n '2p')
check_preview "$new"
$TMUX send-keys -t "$new" LATEOUTPUT Enter || exit 1
wait_for_text LATEOUTPUT capture || fail "preview missed later output"

# Click the last thumbnail, which is not the selected new pane.
last=$($TMUX list-panes -t main:0 -F '#{pane_id}' | tail -1)
$TMUX2 send-keys -t out:0 -l "$(printf '\033[<0;85;32M\033[<0;85;32m')" ||
    fail "mouse click failed"
wait_for_output "$last" $TMUX display -p -t main:0 '#{pane_id}' ||
    fail "thumbnail click did not select the last pane"

# With both copies expanded, Enter must choose the new pane in the
# selected session, even though the client is attached to the first.
$TMUX link-window -ds main:0 -t remote:1 || exit 1
$TMUX choose-tree -Z -O name -t "$last" -K '' || exit 1
keys End '*' Enter
wait_for_output 4 $TMUX display -p -t remote:1 '#{window_panes}' || exit 1
wait_for_output remote $TMUX list-clients -F '#{session_name}' ||
    fail "creation selected the wrong session for a linked window"
floating=$($TMUX list-panes -t remote:1 -F '#{pane_id}' | tail -1)
wait_for_output "$floating" $TMUX list-clients -F '#{pane_id}' ||
    fail "Enter did not select the new floating pane"

# A split followed immediately by Enter selects the new pane.
for key in '%' '"'; do
	$TMUX choose-tree -Z -t "$floating" -K '' || exit 1
	keys "$key" Enter
	wait_for_output 0 $TMUX display -p -t "$floating" '#{pane_in_mode}' ||
	    fail "Enter did not exit the chooser"
	created=$($TMUX list-panes -t remote:1 -F '#{pane_id}' | tail -1)
	[ "$created" != "$floating" ] || fail "split did not create a pane"
	wait_for_output "$created" $TMUX list-clients -F '#{pane_id}' ||
	    fail "Enter did not select the new split"
	$TMUX kill-pane -t "$created" || exit 1
done

exit 0
