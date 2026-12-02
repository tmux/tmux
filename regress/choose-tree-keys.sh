#!/bin/sh

. ./regress-common.inc

# Create and move items from tree mode without leaving the chooser.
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
	$TMUX send-keys -t "$host" "$@" || fail "send-keys $* failed"
}

row_format='ROW #{?pane_format,P#{pane_id},'
row_format=$row_format'#{?window_format,W#{window_id},S#{session_id}}} END'

# Open a tree with stable item IDs in its visible rows.
open_tree()
{
	$TMUX choose-tree -t "$host" -N -O index -K '' \
	    -F "$row_format" \
	    "$@" || fail "choose-tree failed"
	wait_for_text 'ROW ' capture || fail "tree did not open"
}

# Navigate to a visible row, using the IDs rendered by open_tree.
select_row()
{
	wait_for_text "ROW $1 END" capture || fail "missing row $1"
	row=$(capture | awk -v text="ROW $1 END" \
	    'BEGIN {n = 0} /ROW / {if (index($0, text)) {print n; exit} n++}')
	keys Home
	[ "$row" -eq 0 ] || keys -N "$row" Down
}

# With no tags, ':' exposes the highlighted item's command target.
check_current()
{
	$TMUX set -g @tree-current '' || exit 1
	keys :
	wait_for_text '(current)' capture || fail "tags were not cleared"
	keys -l "set -g @tree-current '%%'"
	keys Enter
	wait_for_output "$1" $TMUX show -gqv @tree-current || \
	    fail "wrong highlighted item, expected $1"
	wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "tree mode closed"
}

# Verify a rejected move keeps the complete tagged group.
check_tags()
{
	keys :
	wait_for_text "($1 tagged)" capture || fail "tags were lost"
	keys Escape
}

$TMUX new -d -s host -x 100 -y 60 'cat' || exit 1
host=$($TMUX display -p -t host:0 '#{pane_id}')
hsid=$($TMUX display -p -t "$host" '#{session_id}')
hwid=$($TMUX display -p -t "$host" '#{window_id}')
$TMUX set -g default-command cat || exit 1
$TMUX set -g automatic-rename off || exit 1
$TMUX2 new -d -s out -x 100 -y 60 "$TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"

# Session creation is immediate, uses the default numeric name and selects it.
open_tree
keys s
wait_for_output 2 $TMUX display -p '#{server_sessions}' ||
    fail "session was not created immediately"
sid=$($TMUX list-sessions -F '#{session_id}' |
    awk -v existing="$hsid" '$0 != existing')
wait_for_output 1 $TMUX display -p -t "$sid:" '#{session_name}' ||
    fail "new session did not get its default numeric name"
check_current "$sid:"

# R can name the newly selected session without leaving the chooser.
keys R
wait_for_text '(session name) 1' capture || fail "rename prompt did not open"
keys C-u
keys -l "new 'session'; set -g @injected yes"
keys Enter
wait_for_output "new 'session'; set -g @injected yes" $TMUX display -p \
    -t "$sid:" '#{session_name}' || fail "new session could not be renamed"
check_current "$sid:"
[ -z "$($TMUX show -gqv @injected)" ] || fail "session name ran a command"

# Window creation uses the highlighted session and expands its branch.
select_row "S$sid"
keys h w
wait_for_text 'ROW W@2 END' capture || fail "window was not created"
wid=$($TMUX list-windows -t "$sid" -F '#{window_id}' | tail -1)
widx=$($TMUX display -p -t "$wid" '#{window_index}')
check_current "$sid:$widx."
wait_for_output "$hsid" $TMUX list-clients -F '#{session_id}' ||
    fail "creation switched the client"

# Split a window's active pane, then split the newly highlighted pane.
select_row "W$wid"
keys h %
wait_for_output 2 $TMUX display -p -t "$wid" '#{window_panes}' ||
    fail "horizontal split failed"
pane=$($TMUX list-panes -t "$wid" -F '#{pane_id}' | tail -1)
check_current "$sid:$widx.$pane"
[ "$($TMUX display -p -t "$pane" '#{pane_left}')" -gt 0 ] ||
    fail "percent key did not split left/right"
keys '"'
wait_for_output 3 $TMUX display -p -t "$wid" '#{window_panes}' ||
    fail "vertical split failed"
pane=$($TMUX list-panes -t "$wid" -F '#{pane_id}' | tail -1)
check_current "$sid:$widx.$pane"
[ "$($TMUX display -p -t "$pane" '#{pane_top}')" -gt 0 ] ||
    fail "quote key did not split top/bottom"

# A session row uses its active pane for splitting.
select_row "S$sid"
keys '"'
active=$($TMUX display -p -t "$sid:" '#{window_id}')
wait_for_output 2 $TMUX display -p -t "$active" '#{window_panes}' ||
    fail "session split failed"

# Floating panes are created in the chooser's window, independent of selection.
select_row "S$sid"
keys '*'
wait_for_output 2 $TMUX display -p -t "$hwid" '#{window_panes}' ||
    fail "floating pane was not created in host window"
floating=$($TMUX list-panes -t "$hwid" -F '#{pane_id}' | tail -1)
wait_for_output 1 $TMUX display -p -t "$floating" '#{pane_floating_flag}' ||
    fail "new pane is not floating"
check_current "$hsid:0.$floating"
wait_for_output 1 $TMUX display -p -t "$host" '#{window_zoomed_flag}' ||
    fail "floating creation did not keep the tiled chooser visible"
keys q
wait_for_output 0 $TMUX display -p -t "$host" '#{window_zoomed_flag}' ||
    fail "chooser did not restore zoom"
# Keep the new floating pane away from the tree rows used below.
$TMUX resize-pane -t "$floating" -x 2 -y 2 || exit 1
$TMUX move-pane -t "$floating" -P bottom-right || exit 1

# Two windows move together even when the first move renumbers the sources.
$TMUX new -d -s source 'cat' || exit 1
$TMUX set -t source renumber-windows on || exit 1
swid=$($TMUX display -p -t source:0 '#{window_id}')
$TMUX neww -d -t source: -n second 'cat' || exit 1
swid2=$($TMUX display -p -t source:1 '#{window_id}')
open_tree
select_row "W$swid"
keys t
select_row "W$swid2"
keys t
select_row "S$sid"
keys p
wait_for_output "$sid" $TMUX display -p -t "$swid" '#{session_id}' ||
    fail "first window did not move"
wait_for_output "$sid" $TMUX display -p -t "$swid2" '#{session_id}' ||
    fail "second window did not move after renumbering"
check_current "$sid:"

# With no tags, p reports a short message and leaves the tree open.
keys p
wait_for_text 'No tagged windows or panes' capture ||
    fail "missing no-tag message"
$TMUX2 send-keys -t out:0 C-l || exit 1

# Reject sessions, mixed windows/panes and invalid destinations as a whole.
select_row "S$sid"
keys t p
wait_for_text 'Tag only windows or only panes' capture || exit 1
$TMUX2 send-keys -t out:0 C-l || exit 1
check_tags 1
keys T
select_row "W$active"
keys t
select_row "P$pane"
keys t
select_row "S$hsid"
keys p
wait_for_text 'Tag only windows or only panes' capture || exit 1
$TMUX2 send-keys -t out:0 C-l || exit 1
check_tags 2
keys T
select_row "P$pane"
keys t
select_row "S$hsid"
keys p
wait_for_text 'Move panes to a window or pane' capture || exit 1
$TMUX2 send-keys -t out:0 C-l || exit 1
check_tags 1

# Correcting the destination reuses the preserved tag and clears it on success.
select_row "W$hwid"
keys p
wait_for_output "$hwid" $TMUX display -p -t "$pane" '#{window_id}' ||
    fail "pane did not move to the highlighted window"
check_current "$hsid:0."

# Pane destinations keep their highlight after a move within the same window.
select_row "P$pane"
keys t
select_row "P$host"
keys p
check_current "$hsid:0.$host"

# Moving every pane destroys the source window but keeps the group together.
$TMUX neww -d -t "$sid:" -n bulk 'cat' || exit 1
bulk=$($TMUX display -p -t "$sid:bulk" '#{window_id}')
$TMUX splitw -d -t "$bulk" 'cat' || exit 1
bulk_panes=$($TMUX list-panes -t "$bulk" -F '#{pane_id}')
keys q
open_tree -Z
for source_pane in $bulk_panes; do
	select_row "P$source_pane"
	keys t
done
select_row "W$hwid"
keys p
for source_pane in $bulk_panes; do
	wait_for_output "$hwid" $TMUX display -p -t "$source_pane" \
	    '#{window_id}' || fail "bulk pane move failed"
done
check_current "$hsid:0."
wait_for_output '' $TMUX display -p -t "$bulk" '#{window_id}' ||
    fail "empty source window survived"

# A full destination must preserve the source tag when move-pane fails.
$TMUX neww -d -t host: -n tiny 'cat' || exit 1
tiny=$($TMUX display -p -t host:tiny '#{window_id}')
$TMUX resize-window -t "$tiny" -x 1 -y 1 || exit 1
keys q
open_tree -Z
select_row "P$pane"
keys t
select_row "W$tiny"
keys p
wait_for_text 'no space' capture || fail "missing move error"
$TMUX2 send-keys -t out:0 C-l || exit 1
check_tags 1
keys T q

# A floating chooser stays above a newly created floating pane.
saved_host=$host
$TMUX new-pane -t "$host" -x 80 -y 45 'cat' || exit 1
host=$($TMUX display -p -t host:0 '#{pane_id}')
open_tree -h
keys '*'
new_float=$($TMUX list-panes -t "$hwid" -F '#{pane_id}' | tail -1)
check_current "$hsid:0.$new_float"
keys q
$TMUX kill-pane -t "$host" || exit 1
$TMUX kill-pane -t "$new_float" || exit 1
host=$saved_host
$TMUX select-pane -t "$host" || exit 1

# Hooks may destroy the chooser before the completion callback runs.
$TMUX set-hook -g after-new-window 'send-keys -t host:0 q' || exit 1
open_tree
keys w
wait_for_output 0 $TMUX display -p -t "$host" '#{pane_in_mode}' ||
    fail "creation hook did not close the chooser safely"
$TMUX has -t host || fail "server exited after hook"

exit 0
