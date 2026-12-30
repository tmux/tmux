#!/bin/sh

. ./regress-common.inc

# Creation and selection must finish before the next key in tree mode.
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

check_order()
{
	sequence="$*"
	$TMUX select-window -t "$wid" || exit 1
	$TMUX switch-client -c "$client" -t "$sid" || exit 1
	$TMUX set -g @created_session '' || exit 1
	$TMUX set -g @created_window '' || exit 1
	$TMUX choose-tree -t "$host" -sN || exit 1
	wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "tree mode did not open"

	# Feed the whole batch through the attached client's terminal.
	$TMUX2 send-keys -t out:0 "$@" || exit 1
	case "$sequence" in
	s*)
		wait_for_text '$' $TMUX show -gqv @created_session ||
		    fail "$sequence: session was not created"
		expected=$($TMUX show -gqv @created_session)
		;;
	*)
		expected=$sid
		;;
	esac
	wait_for_output "$expected" $TMUX list-clients -F '#{session_id}' ||
	    fail "$sequence: Enter chose the wrong session"
	case "$sequence" in
	*w*)
		wait_for_text '@' $TMUX show -gqv @created_window ||
		    fail "$sequence: window was not created"
		expected=$($TMUX show -gqv @created_window)
		wait_for_output "$expected" $TMUX list-clients \
		    -F '#{window_id}' ||
		    fail "$sequence: Enter chose the wrong window"
		;;
	esac
	wait_for_output '' $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "$sequence: Enter did not exit tree mode"

	wait_for_output "$TMP/session" $TMUX display -p -t "$expected" \
	    '#{pane_start_path}' || fail "$sequence: wrong working directory"
	wait_for_output "$client" $TMUX show -gqv @created_client ||
	    fail "$sequence: hook used the wrong client"

	# The pane records its environment before Enter can update the session.
	wait_for_text ENV=client $TMUX capture-pane -p -t "$expected" ||
	    fail "$sequence: pane started with the wrong environment"
}

mkdir "$TMP/session" || exit 1
CHOOSE_TREE_ENV=server
export CHOOSE_TREE_ENV
$TMUX new -d -s host -n original -c "$TMP/session" -x 80 -y 24 cat ||
    exit 1
$TMUX set -g default-command \
    'printf "ENV=%s\n" "$CHOOSE_TREE_ENV"; exec cat' || exit 1
$TMUX set -g update-environment CHOOSE_TREE_ENV || exit 1
host=$($TMUX display -p '#{pane_id}')
sid=$($TMUX display -p '#{session_id}')
wid=$($TMUX display -p '#{window_id}')
hook='set -gF @created_client "#{client_name}"; '
$TMUX set-hook -g after-new-session \
    "$hook"'set -gF @created_session "#{session_id}"' || exit 1
$TMUX set-hook -g after-new-window \
    "$hook"'set -gF @created_window "#{window_id}"' || exit 1
$TMUX2 new -d -s out -x 80 -y 24 \
    "env CHOOSE_TREE_ENV=client $TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
client=$($TMUX list-clients -F '#{client_name}')

check_order s Enter
check_order w Enter
check_order s w Enter

# A hook may remove the pane in tree mode before the next key.
$TMUX select-window -t "$wid" || exit 1
$TMUX switch-client -c "$client" -t "$sid" || exit 1
$TMUX split-window -d -t "$host" cat || exit 1
$TMUX choose-tree -t "$host" -sN || exit 1
$TMUX set-hook -g after-new-session "kill-pane -t '$host'" || exit 1
$TMUX2 send-keys -t out:0 s Enter || exit 1
wait_for_output 1 $TMUX display -p -t "$wid" '#{window_panes}' ||
    fail "hook did not remove the target pane"
$TMUX has -t "$sid" || fail "server exited after the target pane was removed"

exit 0
