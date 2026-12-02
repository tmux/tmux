#!/bin/sh

. ./regress-common.inc

# Literal renaming preserves format characters in commands and default bindings.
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
	$TMUX2 send-keys -t out:0 "$@" || fail "send-keys failed"
}

# Wait for the accepted prompt to disappear before checking an unchanged name.
prompt_closed()
{
	prompt_capture=$(capture) || return 1
	! printf '%s\n' "$prompt_capture" | grep -Fq "$1"
}

$TMUX new -d -s original -n original -x 100 -y 30 cat || exit 1
sid=$($TMUX display -p '#{session_id}')
wid=$($TMUX display -p '#{window_id}')
pane=$($TMUX display -p '#{pane_id}')

# Commands without -n retain their existing format expansion.
$TMUX rename-session -t "$sid" 'expanded-#{session_name}' || exit 1
wait_for_output expanded-original $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "session name format was not expanded"
$TMUX rename-window -t "$wid" 'expanded-#{window_name}' || exit 1
wait_for_output expanded-original $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "window name format was not expanded"
$TMUX select-pane -t "$pane" -T original || exit 1
$TMUX select-pane -t "$pane" -T 'expanded-#{pane_title}' || exit 1
wait_for_output expanded-original $TMUX display -p -t "$pane" \
    '#{pane_title}' || fail "pane title format was not expanded"

# Literal arguments preserve both long and short formats and escaped hashes.
session_name='session #{session_name} #S ## %1'
window_name='window #{window_name} #W ## %1'
pane_title='pane #{pane_title} #T ## %1'
$TMUX rename-session -nt "$sid" -- "$session_name" || exit 1
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "literal session name was expanded"
$TMUX rename-window -nt "$wid" -- "$window_name" || exit 1
wait_for_output "$window_name" $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "literal window name was expanded"
$TMUX select-pane -nt "$pane" -T "$pane_title" || exit 1
wait_for_output "$pane_title" $TMUX display -p -t "$pane" \
    '#{pane_title}' || fail "literal pane title was expanded"

# The existing -l flag continues to select the previous pane.
other=$($TMUX split-window -d -P -F '#{pane_id}' -t "$pane" cat) || exit 1
$TMUX select-pane -t "$other" || exit 1
$TMUX select-pane -lt "$pane" || exit 1
wait_for_output "$pane" $TMUX display -p -t "$wid" '#{pane_id}' ||
    fail "select-pane -l did not select the previous pane"

$TMUX2 new -d -s out -x 100 -y 30 "$TMUX attach" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"

# Accepting each default rename prompt must preserve its prefilled name.
keys C-b '$'
wait_for_text "(rename-session) $session_name" capture ||
    fail "session rename prompt was not prefilled"
keys Enter
wait_until prompt_closed '(rename-session)' ||
    fail "session rename prompt did not close"
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "default session binding expanded formats"

keys C-b ,
wait_for_text "(rename-window) $window_name" capture ||
    fail "window rename prompt was not prefilled"
keys Enter
wait_until prompt_closed '(rename-window)' ||
    fail "window rename prompt did not close"
wait_for_output "$window_name" $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "default window binding expanded formats"

keys C-b T
wait_for_text "(select-pane) $pane_title" capture ||
    fail "pane title prompt was not prefilled"
keys Enter
wait_until prompt_closed '(select-pane)' ||
    fail "pane title prompt did not close"
wait_for_output "$pane_title" $TMUX display -p -t "$pane" \
    '#{pane_title}' || fail "default pane title binding expanded formats"

# The window menu uses the same literal rename behavior.
keys C-b '<'
wait_for_text Rename capture || fail "window menu did not open"
keys n
wait_for_text "(rename-window) $window_name" capture ||
    fail "window menu rename prompt was not prefilled"
keys Enter
wait_until prompt_closed '(rename-window)' ||
    fail "window menu rename prompt did not close"
wait_for_output "$window_name" $TMUX display -p -t "$wid" \
    '#{window_name}' || fail "window menu rename expanded formats"

# Open the session menu with a right click on the status-left area.
$TMUX set -g mouse on || exit 1
$TMUX set -g status-left SESSION || exit 1
wait_for_text SESSION capture || fail "status-left did not update"
row=$($TMUX list-clients -F '#{client_height}')
seq=$(printf '\033[<2;1;%sM' "$row")
keys -l "$seq"
wait_for_text Rename capture || fail "session menu did not open"
keys r
seq=$(printf '\033[<2;1;%sm' "$row")
keys -l "$seq"
wait_for_text "(rename-session) $session_name" capture ||
    fail "session menu rename prompt was not prefilled"
keys Enter
wait_until prompt_closed '(rename-session)' ||
    fail "session menu rename prompt did not close"
wait_for_output "$session_name" $TMUX display -p -t "$sid:" \
    '#{session_name}' || fail "session menu rename expanded formats"

exit 0
