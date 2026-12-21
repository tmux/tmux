#!/bin/sh

. ./regress-common.inc

# Tests of the -k flag on the mode-entering commands (cmd-copy-mode.c and
# cmd-choose-tree.c). With -k the pane is killed when the mode is exited: this
# is stored on the mode entry in window_pane_set_mode() and acted on in
# window_pane_reset_mode() (window.c). It is exercised here for:
#
# - copy-mode -k (window-copy.c);
# - choose-tree -k (window-tree.c);
# - choose-buffer -k (window-buffer.c).
# - display-panes -k (window-panes.c).
#
# choose-tree and choose-buffer share cmd_choose_tree_exec(), which also backs
# choose-client, customize-mode, and display-panes, so choose-client and
# customize-mode are not repeated.
#
# Each mode is entered in the active pane of a two-pane window: exiting with
# -k must remove that pane and leave the other. copy-mode is left with the
# server-side "-X cancel" and needs no client, so those tests run first. The
# tree modes only act on a key once the client has drawn the mode, so - as in
# choose-tree.sh - a second server then provides a client (an inner "tmux
# attach") and its pane is captured to wait until the mode has rendered before
# the exit key is sent.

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

# capture the screen rendered by the inner client.
capture()
{
	$TMUX2 capture-pane -p -t out:0 2>/dev/null
}

# wait_mode $target $state: wait until a pane enters (1) or leaves (0) mode.
wait_mode()
{
	wait_for_output "$2" $TMUX display-message -p -t "$1" \
	    '#{pane_in_mode}' ||
		fail "expected pane $1 mode state to be $2"
}

# wait_for $marker: wait until the rendered screen contains $marker.
wait_for()
{
	wait_for_text "$1" capture || fail "timed out waiting for '$1'"
}

# pane_gone $pane-id: true if the pane no longer exists. (display-message -t
# on a missing pane id falls back to a default target and succeeds, so the
# pane list is searched instead.)
pane_gone()
{
	! $TMUX list-panes -s -t m -F '#{pane_id}' 2>/dev/null | \
	    grep -q -x "$1"
}

# open_window: make a fresh two-pane window and leave the new (active) pane
# as $active and the other as $other.
open_window()
{
	$TMUX new-window -t m: -n w 'cat' || fail "new-window failed"
	$TMUX split-window -t m:w 'cat' || fail "split-window failed"
	other=$($TMUX display-message -p -t m:w.0 '#{pane_id}')
	active=$($TMUX display-message -p -t m:w '#{pane_id}')
}

# Start display-panes without a timeout in a fresh window.
start_display_panes()
{
	open_window
	$TMUX display-panes -k -d 0 -t m:w || fail "display-panes -k failed"
}

# check_killed $label: wait for the active pane to be killed, leaving only the
# other pane, then drop the window.
check_killed()
{
	wait_until pane_gone "$active" || fail "$1: pane not killed on exit"
	panes=$($TMUX list-panes -t m:w -F '#{pane_id}' | tr '\n' ' ')
	[ "$panes" = "$other " ] || \
	    fail "$1: expected only $other left, have $panes"
	$TMUX kill-window -t m:w 2>/dev/null
}

# Session m; window 0 keeps a live pane so the session (and later the client)
# survives each test killing a pane.
$TMUX new-session -d -s m -x 80 -y 24 'cat' || exit 1

# --- copy-mode -k kills the pane, plain copy-mode does not -------------------
#
# copy-mode is exited with the server-side "-X cancel", so no client is needed
# and none is attached yet.
open_window
$TMUX copy-mode -k -t m:w || fail "copy-mode -k failed"
wait_mode "$active" 1
$TMUX send-keys -t m:w -X cancel || fail "copy cancel failed"
check_killed 'copy-mode -k'

open_window
$TMUX copy-mode -t m:w || fail "copy-mode failed"
wait_mode "$active" 1
$TMUX send-keys -t m:w -X cancel || fail "copy cancel failed"
wait_mode "$active" 0
pane_gone "$active" && fail 'copy-mode: pane killed without -k'
$TMUX kill-window -t m:w 2>/dev/null

# Replace display-panes -k before attaching a client so the client's redraw
# scene cannot keep a reference to the killed pane.
start_display_panes
$TMUX find-window -t "$active" no-match || fail "find-window replacement failed"
check_killed 'find-window replacement with -k'

start_display_panes
$TMUX copy-mode -t "$active" || fail "copy-mode replacement failed"
check_killed 'copy-mode replacement with -k'

start_display_panes
$TMUX run-shell -t "$active" 'echo test' || fail "run-shell replacement failed"
check_killed 'view-mode replacement with -k'

# --- choose-tree -k, choose-buffer -k, and display-panes -k kill the pane ---
#
# These need the client to draw the mode before a key acts, so attach one now.
# A paste buffer is needed for choose-buffer to have something to show, and a
# distinct -F marker per call is waited for in the capture so the exit key is
# only sent once the mode is drawn.
$TMUX set-buffer 'mode-kill buffer' || exit 1
$TMUX2 new-session -d -s out -x 80 -y 24 "$TMUX attach -t m" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
open_window
$TMUX choose-tree -k -F 'TREEMARK' -t m:w || fail "choose-tree -k failed"
wait_for 'TREEMARK'
$TMUX send-keys -t m:w q || fail "choose-tree exit failed"
check_killed 'choose-tree -k'

open_window
$TMUX choose-buffer -k -F 'BUFMARK' -t m:w || fail "choose-buffer -k failed"
wait_for 'BUFMARK'
$TMUX send-keys -t m:w q || fail "choose-buffer exit failed"
check_killed 'choose-buffer -k'

$TMUX set -g display-panes-format 'DPMARK' || fail "set display-panes-format"
start_display_panes
wait_for 'DPMARK'
$TMUX send-keys -t m:w q || fail "display-panes exit failed"
check_killed 'display-panes -k'

exit 0
