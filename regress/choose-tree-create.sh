#!/bin/sh

. ./regress-common.inc

# Creation keeps the chooser open and selects the new session or window.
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

# Navigate by object ID, independently of names and sort order.
select_row()
{
	wait_for_text "ROW $1 END" capture || fail "missing row $1"
	row=$(capture | awk -v text="ROW $1 END" \
	    'BEGIN {n = 0} /ROW / {if (index($0, text)) {print n; exit} n++}')
	keys Home
	[ "$row" -eq 0 ] || keys -N "$row" Down
}

# Record the highlighted target through the chooser's command prompt.
check_selected()
{
	wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "creation closed the chooser"
	$TMUX set -g @selected unset || exit 1
	keys :
	wait_for_text '(current)' capture || fail "command prompt did not open"
	keys -l "set -g @selected '%%'"
	keys Enter
	wait_for_output "$1" $TMUX show -gqv @selected ||
	    fail "wrong item selected after creation"
}

# Check that the parent row is visible and the child row is hidden.
check_collapsed()
{
	wait_for_text "ROW $1 END" capture || fail "missing row $1"
	tree=$(capture) || fail "could not capture tree mode"
	if printf '%s\n' "$tree" | grep -Fq "ROW $2 END"; then
		fail "row $1 was expanded"
	fi
}

check_window()
{
	target=$($TMUX display -p -t "$1" \
	    '#{session_id}:#{window_index}.')
	new_pane=$($TMUX display -p -t "$1" '#{pane_id}') || exit 1
	check_selected "$target"
	check_collapsed "W$1" "P$new_pane"
}

$TMUX new -d -s host -n host-window -x 100 -y 60 cat || exit 1
$TMUX set -g default-command cat || exit 1
host=$($TMUX display -p -t host:0 '#{pane_id}')
hsid=$($TMUX display -p -t "$host" '#{session_id}')
hwid=$($TMUX display -p -t "$host" '#{window_id}')
$TMUX split-window -d -t "$host" cat || exit 1
$TMUX new -d -s target -n target-window cat || exit 1
sid=$($TMUX display -p -t target:0 '#{session_id}')
wid=$($TMUX display -p -t target:0 '#{window_id}')
pane=$($TMUX display -p -t target:0 '#{pane_id}')
$TMUX2 new -d -s out -x 100 -y 60 "$TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
format='ROW #{?pane_format,P#{pane_id},'
format=$format'#{?window_format,W#{window_id},S#{session_id}}} END'
$TMUX choose-tree -t "$host" -sNZ -O name -K '' -F "$format" || exit 1
wait_for_text 'ROW ' capture || fail "tree did not open"

# A collapsed session is expanded, and unrelated tags are retained.
select_row "S$hsid"
keys t
select_row "S$sid"
keys w
wait_for_output 2 $TMUX display -p -t "$sid:" '#{session_windows}' ||
    fail "window was not created in the highlighted session"
created=$($TMUX display -p -t "$sid:1" '#{window_id}')
wait_for_text "ROW W$created END" capture || fail "session stayed collapsed"
keys :
wait_for_text '(1 tagged)' capture || fail "creation lost a tag"
keys Escape T
check_window "$created"

# Insert a window after the selected pane's window.
select_row "W$wid"
keys +
select_row "P$pane"
keys w
wait_for_output 3 $TMUX display -p -t "$sid:" '#{session_windows}' ||
    fail "creation from a pane row failed"
created=$($TMUX display -p -t "$sid:1" '#{window_id}')
check_window "$created"

# Insert after the highlighted window while the first window is active.
keys w
wait_for_output 4 $TMUX display -p -t "$sid:" '#{session_windows}' ||
    fail "creation from a window row failed"
created=$($TMUX display -p -t "$sid:2" '#{window_id}')
check_window "$created"

# Creating beside the chooser preserves its active window and zoom.
select_row "S$hsid"
keys w
wait_for_output 2 $TMUX display -p -t "$hsid:" '#{session_windows}' ||
    fail "creation in the chooser's session failed"
created=$($TMUX display -p -t "$hsid:1" '#{window_id}')
check_window "$created"
wait_for_output "$hwid" $TMUX display -p -t "$hsid:" '#{window_id}' ||
    fail "creation changed the active window"
wait_for_output 1 $TMUX display -p -t "$host" '#{window_zoomed_flag}' ||
    fail "creation changed the chooser's zoom"

# New sessions get numbered names and are selected without prompting.
keys s
wait_for_output 3 $TMUX display -p '#{server_sessions}' ||
    fail "session was not created"
created=$($TMUX list-sessions -F '#{session_id} #{session_name}' |
    awk '$2 ~ /^[0-9]+$/ {print $1}')
name=$($TMUX display -p -t "$created:" '#{session_name}')
case "$name" in
''|*[!0-9]*) fail "session did not get a numbered name" ;;
esac
check_selected "$created:"
new_window=$($TMUX display -p -t "$created:" '#{window_id}') || exit 1
check_collapsed "S$created" "W$new_window"
wait_for_output "$hsid" $TMUX list-clients -F '#{session_id}' ||
    fail "creation switched the client to the new session"

# The choose-window alias has the same creation behavior.
keys q
$TMUX choose-window -t "$host" -N -O name -K '' -F "$format" || exit 1
select_row "S$sid"
keys w
wait_for_output 5 $TMUX display -p -t "$sid:" '#{session_windows}' ||
    fail "choose-window creation failed"
created=$($TMUX display -p -t "$sid:1" '#{window_id}')
check_window "$created"

# Hooks can create another window without stealing the new item's selection.
$TMUX set-hook -g after-new-window \
    "set -gF @created '#{window_id}'; rename-window hooked; new-window -d" ||
    exit 1
select_row "S$sid"
keys w
wait_for_output 7 $TMUX display -p -t "$sid:" '#{session_windows}' ||
    fail "window hook did not finish"
created=$($TMUX show -gqv @created)
wait_for_output hooked $TMUX display -p -t "$created" '#{window_name}' ||
    fail "window hook did not rename its target"
check_window "$created"
$TMUX set-hook -gu after-new-window || exit 1

# Hooks can remove the result; selection falls back to its session.
$TMUX set-hook -g after-new-window kill-window || exit 1
select_row "S$sid"
keys w
check_selected "$sid:"
wait_for_output 7 $TMUX display -p -t "$sid:" '#{session_windows}' ||
    fail "window removal hook left a window behind"
$TMUX set-hook -gu after-new-window || exit 1

# Session hooks can also create other sessions without changing the result.
$TMUX set-hook -g after-new-session \
    "set -gF @created_session '#{session_id}'; new-session -d -s extra" ||
    exit 1
keys s
wait_for_output 5 $TMUX display -p '#{server_sessions}' ||
    fail "session hook did not finish"
created=$($TMUX show -gqv @created_session)
check_selected "$created:"
$TMUX set-hook -gu after-new-session || exit 1

# Removing a new session leaves the previous selection and chooser intact.
$TMUX set-hook -g after-new-session kill-session || exit 1
keys s
check_selected "$created:"
wait_for_output 5 $TMUX display -p '#{server_sessions}' ||
    fail "session removal hook left a session behind"
$TMUX set-hook -gu after-new-session || exit 1

# Closing the chooser from a creation hook releases its state safely.
$TMUX set-hook -g after-new-window "kill-pane -t '$host'" || exit 1
select_row "S$sid"
keys w
wait_for_output 1 $TMUX display -p -t "$hwid" '#{window_panes}' ||
    fail "creation hook did not close the chooser"
$TMUX has -t "$sid:" || fail "server exited after closing the chooser"

exit 0
