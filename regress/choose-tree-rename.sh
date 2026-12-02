#!/bin/sh

. ./regress-common.inc

# R renames the highlighted item without applying the name to tagged items.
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

# Find a row by ID so renaming and name sorting do not affect navigation.
select_row()
{
	wait_for_text "ROW $1 END" capture || fail "missing row $1"
	row=$(capture | awk -v text="ROW $1 END" \
	    'BEGIN {n = 0} /ROW / {if (index($0, text)) {print n; exit} n++}')
	keys Home
	[ "$row" -eq 0 ] || keys -N "$row" Down
}

# R should still address the renamed item after name sorting moves its row.
check_selected()
{
	keys R
	wait_for_text "$1" capture ||
	    fail "wrong item or missing prefilled name"
	keys Escape
	wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "rename closed the chooser"
}

$TMUX new -d -s host -n host-window -x 100 -y 60 cat || exit 1
$TMUX new -d -s target -n target-window cat || exit 1
host=$($TMUX display -p -t host:0 '#{pane_id}')
hsid=$($TMUX display -p -t "$host" '#{session_id}')
sid=$($TMUX display -p -t target:0 '#{session_id}')
wid=$($TMUX display -p -t target:0 '#{window_id}')
pane=$($TMUX display -p -t target:0 '#{pane_id}')
$TMUX select-pane -t "$pane" -T 'old pane title' || exit 1
$TMUX2 new -d -s out -x 100 -y 60 "$TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
format='ROW #{?pane_format,P#{pane_id},'
format=$format'#{?window_format,W#{window_id},S#{session_id}}} END'
$TMUX choose-tree -t "$host" -N -O name -K '' -F "$format" || exit 1
wait_for_text 'ROW ' capture || fail "tree did not open"

# Cancel leaves the session name unchanged; Enter uses literal punctuation.
select_row "S$sid"
check_selected '(session name) target'
keys R C-u
session_name="zeta 'session'; %1 #{session_name} #S ##"
keys -l "$session_name"
keys Enter
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "session rename failed"
check_selected "(session name) $session_name"
keys R Enter
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "accepting the session name expanded formats"
wait_for_output host $TMUX display -p -t "$host" '#{session_name}' ||
    fail "renamed the attached session instead"

# A duplicate name leaves both sessions and the chooser intact.
keys R C-u
keys -l host
keys Enter
wait_for_text 'Duplicate session' capture || fail "missing rename error"
$TMUX2 send-keys -t out:0 C-l || exit 1
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "failed rename changed the session"
check_selected "(session name) $session_name"

# Tags stay independent of R, including a tag on a different session.
select_row "S$hsid"
keys t
select_row "W$wid"
keys R
wait_for_text '(window name) target-window' capture ||
    fail "window name was not prefilled"
keys C-u
window_name="-window 'name'; %% #{window_name} #W ##"
keys -l -- "$window_name"
keys Enter
wait_for_output "$window_name" $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "window rename failed"
check_selected "(window name) $window_name"
keys R Enter
wait_for_output "$window_name" $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "accepting the window name expanded formats"
wait_for_output off $TMUX show -wqv -t "$wid" automatic-rename ||
    fail "window rename did not disable automatic renaming"
keys :
wait_for_text '(1 tagged)' capture || fail "rename lost the tag"
keys Escape T

# Pane renaming edits the title and preserves its window's name.
select_row "P$pane"
keys R
wait_for_text '(pane title) old pane title' capture ||
    fail "pane title was not prefilled"
keys C-u
pane_title="pane 'title'; %1 #{pane_title} #T ##"
keys -l "$pane_title"
keys Enter
wait_for_output "$pane_title" $TMUX display -p -t "$pane" \
    '#{pane_title}' || fail "pane title rename failed"
check_selected "(pane title) $pane_title"
keys R Enter
wait_for_output "$pane_title" $TMUX display -p -t "$pane" \
    '#{pane_title}' || fail "accepting the pane title expanded formats"
wait_for_output "$window_name" $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "pane rename changed the window name"

# A pane title can be cleared, and an empty session name cancels.
keys R C-u Enter
wait_for_output '' $TMUX display -p -t "$pane" '#{pane_title}' ||
    fail "pane title was not cleared"
select_row "S$sid"
keys R C-u Enter
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "empty rename changed the session"

# The choose-window alias exposes the same rename prompt.
keys q
$TMUX choose-window -t "$host" -N -O name -K '' -F "$format" || exit 1
wait_for_text 'ROW ' capture || fail "window chooser did not open"
select_row "W$wid"
check_selected "(window name) $window_name"
keys R C-u
keys -l window-from-alias
keys Enter
wait_for_output window-from-alias $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "choose-window rename failed"

# Moving the window and reusing its index must not change the prompt's target.
keys R C-u
$TMUX move-window -d -s "$wid" -t "$sid:7" || exit 1
other=$($TMUX new-window -d -P -F '#{window_id}' -t "$sid:0" \
    -n replacement cat) || exit 1
keys -l window-after-move
keys Enter
wait_for_output window-after-move $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "rename lost the moved window"
wait_for_output replacement $TMUX display -p -t "$other" \
    '#{window_name}' || fail "rename affected the replacement window"

# Removing the target while the prompt is open leaves other windows unchanged.
select_row "W$wid"
keys R C-u
$TMUX kill-window -t "$wid" || exit 1
keys -l missing-window
keys Enter
wait_for_text "Can't find window" capture || fail "missing target error"
$TMUX2 send-keys -t out:0 C-l || exit 1
wait_for_output replacement $TMUX display -p -t "$other" \
    '#{window_name}' || fail "failed rename affected another window"

# Closing the mode while a rename prompt is open releases its target safely.
select_row "W$other"
keys R
$TMUX kill-pane -t "$host" || exit 1
wait_for_clients 0 $TMUX || fail "chooser client did not detach"
$TMUX has -t "$sid" || fail "server exited after closing the prompt"

exit 0
